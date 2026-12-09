// EUM Emulator - unit tests. Dependency-free harness so the suite builds with
// any C++20 compiler and no network access (reproducible CI).
// SPDX-License-Identifier: Apache-2.0
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "eum/config.hpp"
#include "eum/diagnostics.hpp"
#include "eum/input.hpp"
#include "eum/json.hpp"
#include "eum/keymap.hpp"
#include "eum/ring.hpp"
#include "eum/vmm.hpp"

namespace {

int g_failures = 0;
int g_checks = 0;
const char* g_section = "";

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            ++g_failures;                                                                \
            std::printf("  FAIL [%s] %s:%d  %s\n", g_section, __FILE__, __LINE__, #cond); \
        }                                                                                \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) <= (eps))

#define CHECK_EQ(a, b) CHECK((a) == (b))

void section(const char* name) {
    g_section = name;
    std::printf("- %s\n", name);
}

// Portable temp path: the suite must pass on Windows too, where "/tmp" does
// not exist (this exact bug made the MSVC test job fail).
std::string temp_path(const char* name) {
    return (std::filesystem::temp_directory_path() / name).string();
}

bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

using namespace eum;

// ---------------------------------------------------------------------------
void test_json() {
    section("json");
    const std::string text = R"({"a":1,"b":[true,null,"x\u00e9"],"c":{"d":-2.5e2}})";
    const auto r = json::parse(text);
    CHECK(r.ok);
    CHECK(r.value.at("a").as_int() == 1);
    CHECK(r.value.at("b").items().size() == 3);
    CHECK(r.value.at("b").items()[0].as_bool());
    CHECK(r.value.at("c").at("d").as_number() == -250.0);
    const std::string again = json::dump(r.value, false);
    const auto r2 = json::parse(again);
    CHECK(r2.ok);
    CHECK(r2.value.at("a").as_int() == 1);

    const auto bad = json::parse("{\"a\": }");
    CHECK(!bad.ok);
    CHECK(bad.offset > 0);

    const auto trailing = json::parse("{} x");
    CHECK(!trailing.ok);

    json::Value v = json::Value::object();
    v["quote\"key"] = json::Value("line\nbreak");
    const auto rt = json::parse(json::dump(v, false));
    CHECK(rt.ok);
    CHECK(rt.value.contains("quote\"key"));

    const auto arr = json::parse("[1,2,3]");
    CHECK(arr.ok && arr.value.size() == 3);
    CHECK(!arr.value.at("missing").is_string());
}

// ---------------------------------------------------------------------------
void test_keymap() {
    section("keymap/default-profile");
    const Profile p = default_shooter_profile();
    const auto issues = validate(p);
    CHECK(!has_blocking(issues));
    CHECK(p.bindings.size() >= 15);
    CHECK(p.sensitivity_for(ScopeState::Hip) == 1.0);
    CHECK(p.sensitivity_for(ScopeState::Scope8x) < p.sensitivity_for(ScopeState::Ads));

    section("keymap/json-roundtrip");
    const json::Value doc = to_json(p);
    std::vector<Issue> load_issues;
    const auto reloaded = from_json(doc, load_issues);
    CHECK(reloaded.has_value());
    CHECK(load_issues.empty());
    if (reloaded) {
        CHECK_EQ(reloaded->bindings.size(), p.bindings.size());
        CHECK_EQ(reloaded->macros.size(), p.macros.size());
        CHECK(reloaded->bindings[0].id == p.bindings[0].id);
        CHECK_NEAR(reloaded->bindings[0].rect.x, p.bindings[0].rect.x, 1e-9);
        CHECK_NEAR(reloaded->look_scale, p.look_scale, 1e-9);
        CHECK(reloaded->sensitivity_for(ScopeState::Scope4x) == p.sensitivity_for(ScopeState::Scope4x));
    }

    section("keymap/rect-clamp");
    Rect r{0.95, 0.95, 0.4, 0.4};
    const Rect c = r.clamped();
    CHECK(c.x + c.w <= 1.0 + 1e-9);
    CHECK(c.y + c.h <= 1.0 + 1e-9);

    section("keymap/validation-rules");
    {
        Profile bad = p;
        bad.bindings.erase(bad.bindings.begin());  // remove the Move binding
        const auto v = validate(bad);
        bool found = false;
        for (const auto& i : v) found = found || i.code == "mapping.missing_move";
        CHECK(found);
    }
    {
        Profile dup = p;
        dup.bindings[1].key = dup.bindings[2].key;  // two bindings on one key
        const auto v = validate(dup);
        bool found = false;
        for (const auto& i : v) found = found || i.code == "mapping.key_dup";
        CHECK(found);
    }
    {
        Profile oob = p;
        oob.bindings[3].rect = Rect{0.9, 0.9, 0.5, 0.5};
        const auto v = validate(oob);
        bool found = false;
        for (const auto& i : v) found = found || i.code == "mapping.rect_bounds";
        CHECK(found);
    }
    {
        Profile sens = p;
        sens.sensitivity[ScopeState::Ads] = 0.0;
        const auto v = validate(sens);
        bool found = false;
        for (const auto& i : v) found = found || i.code == "sensitivity.range";
        CHECK(found && has_blocking(v));
    }

    section("keymap/macro-policy");
    {
        // Anti-recoil macro must be rejected by name pattern *and* by content.
        Profile cheat = p;
        Macro m;
        m.id = "no_recoil_spray";
        m.name_en = "Anti-recoil spray control";
        m.hotkey = "F7";
        m.steps = {MacroStep{"fire", "hold", 120}};
        cheat.macros.push_back(m);
        const auto v = audit_macros(cheat);
        bool forbidden = false, combat = false;
        for (const auto& i : v) {
            forbidden = forbidden || i.code == "macro.forbidden_pattern";
            combat = combat || i.code == "macro.combat_binding";
        }
        CHECK(forbidden);
        CHECK(combat);
        CHECK(has_blocking(v));

        std::string error;
        CHECK(!save_profile(temp_path("eum-should-not-exist.json"), cheat, error));
        CHECK(!error.empty());
    }
    {
        // Legal menu macro is accepted.
        Profile ok = p;
        Macro m;
        m.id = "open_map";
        m.name_en = "Open map";
        m.hotkey = "F6";
        m.steps = {MacroStep{"map", "tap", 0}, MacroStep{"inventory", "tap", 250}};
        ok.macros.push_back(m);
        CHECK(!has_blocking(audit_macros(ok)));
    }
    {
        // Macro reusing the ADS mouse button is rejected.
        Profile clash = p;
        Macro m;
        m.id = "ads_toggle";
        m.name_en = "Toggle ads";
        m.hotkey = "Mouse2";
        m.steps = {MacroStep{"inventory", "tap", 0}};
        clash.macros.push_back(m);
        const auto v = audit_macros(clash);
        bool found = false;
        for (const auto& i : v) found = found || i.code == "macro.hotkey_conflict";
        CHECK(found);
    }
}

// ---------------------------------------------------------------------------
void test_input() {
    section("input/no-acceleration");
    Profile p = default_shooter_profile();
    SensitivityModel model(p);
    model.set_state(ScopeState::Hip);
    const LookDelta a = model.on_mouse(100.0, 0.0);
    const LookDelta b = model.on_mouse(200.0, 0.0);
    CHECK_NEAR(b.yaw_deg, a.yaw_deg * 2.0, 1e-12);  // strictly linear
    const LookDelta c = model.on_mouse(100.0, 50.0);
    CHECK_NEAR(c.yaw_deg, a.yaw_deg, 1e-12);
    CHECK_NEAR(c.pitch_deg, a.yaw_deg * 0.5, 1e-12);

    section("input/per-state-sensitivity");
    const double hip = model.degrees_per_count(ScopeState::Hip);
    const double x4 = model.degrees_per_count(ScopeState::Scope4x);
    const double x8 = model.degrees_per_count(ScopeState::Scope8x);
    CHECK(x4 < hip && x8 < x4);
    model.set_state(ScopeState::Scope4x);
    const LookDelta scoped = model.on_mouse(100.0, 0.0);
    CHECK_NEAR(scoped.yaw_deg, 100.0 * x4, 1e-12);

    section("input/dpi-and-cm360");
    Profile hi = p;
    hi.dpi = 1600.0;
    SensitivityModel hi_model(hi);
    CHECK_NEAR(hi_model.degrees_per_count(ScopeState::Hip), model.degrees_per_count(ScopeState::Hip) * 0.5,
               1e-12);
    const double cm800 = model.cm_per_360(ScopeState::Hip);
    const double cm1600 = hi_model.cm_per_360(ScopeState::Hip);
    CHECK_NEAR(cm800, cm1600, 1e-9);  // cm/360 is DPI-independent by construction
    CHECK(cm800 > 1.0 && cm800 < 200.0);

    section("input/invert-y");
    Profile inv = p;
    inv.invert_y = true;
    SensitivityModel inv_model(inv);
    CHECK(inv_model.on_mouse(0.0, 10.0).pitch_deg < 0.0);

    section("input/stick-normalisation");
    MoveResolver move;
    const Vec2 fwd = move.resolve(true, false, false, false);
    CHECK_NEAR(fwd.length(), 1.0, 1e-9);
    CHECK(fwd.y < 0.0);  // forward is up
    const Vec2 diag = move.resolve(true, false, false, true);
    CHECK_NEAR(diag.length(), 1.0, 1e-9);  // diagonal is not faster
    const Vec2 none = move.resolve(false, false, false, false);
    CHECK_NEAR(none.length(), 0.0, 1e-12);
    const Vec2 opp = move.resolve(true, true, false, false);
    CHECK_NEAR(opp.length(), 0.0, 1e-12);

    section("input/touch-scheduler");
    TouchScheduler sched(10);
    const Binding& fire = p.bindings[2];
    sched.tap("fire", fire.rect, 45, 1000);
    auto down = sched.drain(1000);
    CHECK_EQ(down.size(), 1u);
    CHECK(down[0].phase == TouchEvent::Phase::Down);
    CHECK_NEAR(down[0].x, fire.rect.cx(), 1e-6);
    auto up = sched.drain(1000 + 45 * 1000);
    CHECK_EQ(up.size(), 1u);
    CHECK(up[0].phase == TouchEvent::Phase::Up);
    CHECK(!sched.is_down("fire"));

    sched.press("ads", p.bindings[3].rect, 5000);
    CHECK(sched.is_down("ads"));
    const int slot_ads = sched.slot_of("ads");
    sched.press("jump", p.bindings[5].rect, 5000);
    CHECK(sched.slot_of("jump") != slot_ads);  // distinct multitouch slots
    (void)sched.drain(6000);
    sched.release("ads", 6000);
    sched.release("jump", 6000);
    (void)sched.drain(7000);
    CHECK(!sched.is_down("ads"));

    section("input/stick-move");
    TouchScheduler s2(10);
    s2.press("move", p.bindings[0].rect, 0);
    (void)s2.drain(0);
    const Rect& stick = p.bindings[0].rect;
    s2.move_stick("move", stick, Vec2{1.0, 0.0}, 1000);
    s2.move_stick("move", stick, Vec2{1.0, 0.0}, 2000);
    s2.move_stick("move", stick, Vec2{1.0, 0.0}, 3000);
    const auto moves = s2.drain(3000);
    CHECK_EQ(moves.size(), 1u);  // coalesced
    CHECK(moves[0].phase == TouchEvent::Phase::Move);
    CHECK(moves[0].x > stick.cx());

    section("input/swipe");
    TouchScheduler s3(10);
    s3.swipe("turn", Rect{0.5, 0.5, 0.01, 0.01}, Rect{0.9, 0.5, 0.01, 0.01}, 100, 8, 0);
    const auto swipe = s3.drain(200000);
    CHECK(swipe.size() >= 9);  // steps + 1
    CHECK(swipe.front().phase == TouchEvent::Phase::Down);
    CHECK(swipe.back().phase == TouchEvent::Phase::Up);
    CHECK(swipe.back().x > swipe.front().x);

    section("input/frame-pacer");
    FramePacer pacer(60.0, false);
    std::int64_t now = 0;
    for (int i = 0; i < 600; ++i) {
        // 16.6667 ms per frame with +-0.3 ms of scheduling noise
        now += 16'666'667 + ((i % 3) - 1) * 300'000;
        pacer.tick(now);
    }
    CHECK(pacer.stats().frames >= 590);
    CHECK(pacer.stats().p99_jitter_ms < 2.0);
    pacer.set_target_fps(144.0);
    CHECK_NEAR(pacer.target_fps(), 144.0, 1e-9);

    section("input/latency-budget");
    const LatencyBudget budget;
    CHECK(budget.input_to_guest_us() < 10'000);
    CHECK(budget.meets());
    CHECK(budget.glass_to_photon_us() > budget.input_to_guest_us());
}

// ---------------------------------------------------------------------------
void test_ring() {
    section("ring/single-thread");
    InputRing ring;
    CHECK(ring.empty());
    InputPacket pkt{};
    pkt.qpc_us = 42;
    pkt.x = 0.25f;
    CHECK(ring.push(pkt));
    CHECK_EQ(ring.size(), 1u);
    InputPacket out{};
    CHECK(ring.pop(out));
    CHECK_EQ(out.qpc_us, 42);
    CHECK_NEAR(out.x, 0.25, 1e-6);
    CHECK(!ring.pop(out));

    section("ring/full-behaviour");
    InputRing small;
    std::size_t accepted = 0;
    for (std::size_t i = 0; i < InputRing::capacity() + 100; ++i) {
        InputPacket p{};
        p.qpc_us = static_cast<std::int64_t>(i);
        if (small.push(p)) ++accepted;
    }
    CHECK_EQ(accepted, InputRing::capacity());
    CHECK(small.dropped() > 0);
    CHECK_EQ(small.size(), InputRing::capacity());

    section("ring/cross-thread-ordering");
    static InputRing shared;
    shared.reset();
    std::atomic<bool> done{false};
    std::atomic<long long> received{0};
    long long last = -1;
    bool ordered = true;
    std::thread consumer([&] {
        InputPacket p{};
        while (!done.load(std::memory_order_acquire) || !shared.empty()) {
            if (shared.pop(p)) {
                if (p.qpc_us <= last) ordered = false;
                last = p.qpc_us;
                received.fetch_add(1, std::memory_order_relaxed);
            }
        }
    });
    const long long total = 1'000'000;
    for (long long i = 0; i < total; ++i) {
        InputPacket p{};
        p.qpc_us = i;
        while (!shared.push(p)) {
            std::this_thread::yield();  // producer waits; consumer drains
        }
    }
    done.store(true, std::memory_order_release);
    consumer.join();
    CHECK_EQ(received.load(), total);
    CHECK(ordered);
}

// ---------------------------------------------------------------------------
void test_config_and_plan() {
    section("config/preset-clamping");
    HostFacts weak;
    weak.physical_cores = 4;
    weak.logical_cores = 4;
    weak.ram_total_mb = 4 * 1024;
    weak.ram_available_mb = 3 * 1024;
    weak.gpu = GpuVendor::Intel;
    weak.virtualization_firmware = true;
    weak.whpx_feature_installed = true;
    weak.whpx_usable = true;

    const VmConfig high_on_weak = make_config(weak, Preset::High);
    CHECK(high_on_weak.cores <= 3);                       // one core left for the host
    CHECK(high_on_weak.ram_mb <= (3 * 1024 * 60) / 100);  // <= 60% of free RAM
    CHECK(high_on_weak.gfx_api == GfxApi::D3D11);         // Intel -> D3D11/ANGLE

    HostFacts strong = weak;
    strong.physical_cores = 8;
    strong.ram_total_mb = 16 * 1024;
    strong.ram_available_mb = 12 * 1024;
    strong.gpu = GpuVendor::Nvidia;
    const VmConfig high = make_config(strong, Preset::High);
    CHECK_EQ(high.cores, 6);
    CHECK_EQ(high.fps_cap, 90);
    CHECK(high.gfx_api == GfxApi::Vulkan);

    section("config/validation");
    {
        auto v = validate_config(make_config(weak, Preset::Balanced), weak);
        CHECK(!has_blocking(v));  // tight but legal on 4 GB / 4 cores
    }
    {
        HostFacts novirt = weak;
        novirt.virtualization_firmware = false;
        novirt.whpx_usable = false;
        const auto v = validate_config(make_config(novirt, Preset::Low), novirt);
        CHECK(has_blocking(v));
    }

    section("vmm/accelerator-selection");
    {
        std::vector<Issue> notes;
        CHECK(choose_accel(weak, &notes) == Accel::Whpx);
        HostFacts aehd = weak;
        aehd.whpx_usable = false;
        aehd.whpx_feature_installed = false;
        aehd.aeHD_installed = true;
        aehd.hyperv_running = false;
        CHECK(choose_accel(aehd, nullptr) == Accel::AeHD);
        HostFacts none = weak;
        none.whpx_usable = false;
        none.aeHD_installed = false;
        std::vector<Issue> n2;
        CHECK(choose_accel(none, &n2) == Accel::Tcg);
        bool critical = false;
        for (const auto& i : n2) critical = critical || i.severity == Severity::Critical;
        CHECK(critical);
    }

    section("vmm/plan-contents");
    VmConfig cfg = make_config(weak, Preset::Balanced);
    cfg.image_base = "C:/EUM/images/system.qcow2";
    cfg.overlay_dir = "C:/EUM/instances";
    cfg.instance_name = "main";
    cfg.snapshot_available = true;  // launcher sets this from the snapshot metadata
    const QemuPlan plan = build_plan(cfg, weak);
    const std::string cli = plan.command_line();
    CHECK(contains(cli, "-accel whpx"));
    CHECK(contains(cli, "-machine q35"));
    CHECK(!contains(cli, " hax"));           // never advertise a dead accelerator
    CHECK(contains(cli, "virtio-multitouch-pci"));
    CHECK(contains(cli, "wasapi"));
    CHECK(contains(cli, "backing=C:/EUM/images/system.qcow2"));
    CHECK(contains(cli, "main.0.qcow2"));
    CHECK(contains(cli, "-loadvm quickboot"));
    CHECK(plan.requires_patched_input);
    CHECK(plan.requires_emulator_fork);  // gfxstream
    CHECK(contains(cli, "-smp 3,"));     // 4 physical cores -> 3 vCPU, one left for the host
    CHECK(contains(cli, "hostfwd=tcp:127.0.0.1:5585-:5555"));

    section("vmm/virgl-plan");
    VmConfig virgl = cfg;
    virgl.display = DisplayBackend::Virgl;
    virgl.quickboot = false;
    const QemuPlan vplan = build_plan(virgl, weak);
    CHECK(!vplan.requires_emulator_fork);
    CHECK(contains(vplan.command_line(), "virtio-vga-gl"));
    CHECK(!contains(vplan.command_line(), "-loadvm"));

    section("vmm/instance-isolation");
    VmConfig inst2 = cfg;
    inst2.instance_index = 2;
    inst2.instance_name = "alt";
    CHECK(overlay_path(inst2) != overlay_path(cfg));
    CHECK(pipe_name(inst2, "input") != pipe_name(cfg, "input"));

    section("vmm/json-summary");
    const auto json_text = plan.summary_json();
    const auto parsed = json::parse(json_text);
    CHECK(parsed.ok);
    CHECK(parsed.value.at("accel").as_string() == "whpx");
    CHECK(parsed.value.at("args").items().size() > 10);
}

// ---------------------------------------------------------------------------
void test_decision_c_gates() {
    section("abi/x86_64-image-accepted");
    {
        const auto r = check_guest_abi("x86_64,x86", "");
        CHECK(r.x86_64);
        CHECK(!has_blocking(r.issues));
        CHECK(r.usable());
    }
    section("abi/arm-only-image-rejected");
    {
        const auto r = check_guest_abi("arm64-v8a,armeabi-v7a", "");
        CHECK(!r.x86_64);
        CHECK(r.has_arm_abis);
        CHECK(has_blocking(r.issues));
        CHECK(!r.usable());
        bool explanatory = false;
        for (const auto& i : r.issues) {
            if (i.code == "abi.arm_only" && i.message_ar.find("ترجمة") != std::string::npos) {
                explanatory = true;
            }
        }
        CHECK(explanatory);
    }
    section("abi/native-bridge-is-flagged-not-hidden");
    {
        const auto r = check_guest_abi("x86_64,x86,arm64-v8a", "libndk_translation.so");
        CHECK(r.usable());               // x86_64 works, so not blocking
        bool flagged = false;
        for (const auto& i : r.issues) {
            if (i.code == "abi.bridge_present") flagged = true;
        }
        CHECK(flagged);                  // we tell the user, we never ship it
    }

    section("snapshot/roundtrip");
    {
        HostFacts h;
        h.physical_cores = 8;
        h.ram_available_mb = 12 * 1024;
        VmConfig c = make_config(h, Preset::Balanced);
        c.overlay_dir = std::filesystem::temp_directory_path().string();
        c.instance_name = "snaptest";
        c.instance_index = 7;
        std::remove(snapshot_meta_path(c).c_str());
        CHECK(!snapshot_usable(c));
        CHECK(write_snapshot_meta(c));
        CHECK(snapshot_usable(c));

        // Any change that affects guest/GPU state must invalidate it.
        VmConfig changed = c;
        changed.ram_mb += 512;
        CHECK(!snapshot_usable(changed));
        VmConfig gfx = c;
        gfx.gfx_api = GfxApi::OpenGL;
        CHECK(!snapshot_usable(gfx));

        VmConfig refreshed = changed;
        refresh_snapshot_state(refreshed);
        CHECK(!refreshed.snapshot_available);
        std::remove(snapshot_meta_path(c).c_str());
    }

    section("gpu/fallback-chain");
    {
        HostFacts h;
        h.gpu = GpuVendor::Intel;
        const auto chain = gpu_fallback_chain(h);
        CHECK(chain.size() >= 2);
        CHECK(chain.front().api == GfxApi::D3D11);
        CHECK(chain.front().backend == DisplayBackend::Gfxstream);
        CHECK(chain.back().backend == DisplayBackend::Virgl);  // last resort is always virgl

        HostFacts nv;
        nv.gpu = GpuVendor::Nvidia;
        const auto nvchain = gpu_fallback_chain(nv);
        CHECK(nvchain.front().api == GfxApi::Vulkan);
    }

    section("memory/low-preset-under-3gb");
    {
        HostFacts weak;
        weak.physical_cores = 4;
        weak.ram_total_mb = 4 * 1024;
        weak.ram_available_mb = 3 * 1024;
        const VmConfig low = make_config(weak, Preset::Low);
        CHECK(low.ram_mb <= 1792);
        CHECK(estimate_total_mb(low) < 3 * 1024);
    }

    section("fps/native-model");
    {
        HostFacts weak;
        weak.physical_cores = 4;
        weak.ram_total_mb = 8 * 1024;
        weak.gpu = GpuVendor::Intel;
        const VmConfig low = make_config(weak, Preset::Low);
        const int low_fps = estimate_fps_ceiling(low, weak);
        CHECK(low_fps >= 30);
        CHECK(low_fps < 120);

        HostFacts strong;
        strong.physical_cores = 8;
        strong.ram_total_mb = 32 * 1024;
        strong.gpu = GpuVendor::Nvidia;
        const VmConfig high = make_config(strong, Preset::High);
        CHECK(estimate_fps_ceiling(high, strong) > low_fps);
    }
}

// ---------------------------------------------------------------------------
void test_diagnostics() {
    section("diagnostics/healthy-host");
    HostFacts good;
    good.os_build = "22631";
    good.physical_cores = 8;
    good.logical_cores = 16;
    good.ram_total_mb = 16 * 1024;
    good.ram_available_mb = 10 * 1024;
    good.gpu = GpuVendor::Nvidia;
    good.gpu_driver_version = "560.94";
    good.virtualization_firmware = true;
    good.whpx_feature_installed = true;
    good.whpx_usable = true;
    good.hyperv_running = true;
    good.high_performance_power_plan = true;
    good.free_disk_mb = 60 * 1024;
    const VmConfig cfg = make_config(good, Preset::Balanced);
    const Report report = run_diagnostics(good, cfg);
    CHECK(report.ready);
    CHECK(report.score >= 90);
    CHECK(report.checks.size() >= 8);
    CHECK(report.estimated_total_mb > static_cast<std::uint64_t>(cfg.ram_mb));

    section("diagnostics/broken-host");
    HostFacts bad = good;
    bad.virtualization_firmware = false;
    bad.whpx_feature_installed = false;
    bad.whpx_usable = false;
    bad.gpu = GpuVendor::Unknown;
    bad.high_performance_power_plan = false;
    bad.ram_total_mb = 4 * 1024;
    bad.ram_available_mb = 2 * 1024;
    const Report bad_report = run_diagnostics(bad, make_config(bad, Preset::Balanced));
    CHECK(!bad_report.ready);
    CHECK(bad_report.score < 70);
    bool whpx_fix = false;
    for (const auto& c : bad_report.checks) {
        if (c.id == "virt.whpx" && contains(c.detail.fix_ar, "HypervisorPlatform")) whpx_fix = true;
    }
    CHECK(whpx_fix);  // the Arabic instructions must name the actual feature/command
    CHECK(!report_text(bad_report, true).empty());
    CHECK(json::parse(report_json(bad_report)).ok);

    section("diagnostics/power-plan-is-not-blocking");
    HostFacts power = good;
    power.high_performance_power_plan = false;
    const Report r2 = run_diagnostics(power, make_config(power, Preset::Balanced));
    CHECK(r2.ready);
    CHECK(r2.score < 100);
}

// The 24 byte on-wire packet is a contract between three implementations:
// this header, qemu-patch/0001 (chardev/char-eum-input.c, QEMU_BUILD_BUG_ON)
// and scripts/eum-input-send.py (struct.Struct("<qHBBHHff")). The offsets are
// spelled out in docs/12-qemu-input-protocol.md; if somebody reorders the
// struct, one of the three breaks silently at runtime, so pin it here.
void test_input_packet_abi() {
    section("input-packet/abi-size");
    CHECK_EQ(sizeof(InputPacket), 24u);
    CHECK_EQ(alignof(InputPacket), 8u);

    section("input-packet/abi-offsets");
    CHECK_EQ(offsetof(InputPacket, qpc_us), 0u);
    CHECK_EQ(offsetof(InputPacket, type), 8u);
    CHECK_EQ(offsetof(InputPacket, slot), 10u);
    CHECK_EQ(offsetof(InputPacket, phase), 11u);
    CHECK_EQ(offsetof(InputPacket, pressure), 12u);
    CHECK_EQ(offsetof(InputPacket, flags), 14u);
    CHECK_EQ(offsetof(InputPacket, x), 16u);
    CHECK_EQ(offsetof(InputPacket, y), 20u);
    CHECK_EQ(sizeof(InputPacket::type), 2u);
    CHECK_EQ(sizeof(InputPacket::slot), 1u);
    CHECK_EQ(sizeof(InputPacket::flags), 2u);

    section("input-packet/trivial-copy");
    CHECK(std::is_trivially_copyable_v<InputPacket>);
    CHECK(std::is_standard_layout_v<InputPacket>);
}

}  // namespace

int main() {
    std::printf("EUM core test suite\n");
    test_json();
    test_keymap();
    test_input();
    test_ring();
    test_input_packet_abi();
    test_config_and_plan();
    test_decision_c_gates();
    test_diagnostics();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
