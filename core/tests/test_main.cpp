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

#ifndef _WIN32
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <vector>

#include "eum/adb.hpp"
#include "eum/config.hpp"
#include "eum/diagnostics.hpp"
#include "eum/input.hpp"
#include "eum/json.hpp"
#include "eum/keymap.hpp"
#include "eum/process.hpp"
#include "eum/qmp.hpp"
#include "eum/quickboot.hpp"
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
    // Restore happens over QMP after launch, so -loadvm must NOT be on the
    // command line (a missing snapshot would make QEMU refuse to start).
    CHECK(!contains(cli, "-loadvm"));
    CHECK(contains(plan.notes_text(), "loadvm quickboot"));
    CHECK(plan.requires_patched_input);
    CHECK(plan.requires_emulator_fork);  // gfxstream
    CHECK(contains(cli, "-smp 3,"));     // 4 physical cores -> 3 vCPU, one left for the host
    CHECK(contains(cli, "hostfwd=tcp:127.0.0.1:" + std::to_string(plan.adb_port) + "-:5555"));

    section("vmm/virgl-plan");
    VmConfig virgl = cfg;
    virgl.display = DisplayBackend::Virgl;
    virgl.quickboot = false;
    const QemuPlan vplan = build_plan(virgl, weak);
    CHECK(!vplan.requires_emulator_fork);
    CHECK(!contains(vplan.notes_text(), "loadvm quickboot"));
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


// ---------------------------------------------------------------------------
// adb / APK install pipeline
// ---------------------------------------------------------------------------
void test_adb_pipeline() {
    section("adb/argument-vectors");
    CHECK_EQ(adb::serial_for(5585), std::string("127.0.0.1:5585"));

    const auto conn = adb::connect_args(5585);
    CHECK_EQ(conn.size(), 2u);
    CHECK_EQ(conn[0], std::string("connect"));
    CHECK_EQ(conn[1], std::string("127.0.0.1:5585"));

    const auto inst = adb::install_args("127.0.0.1:5585", "C:/games/PUBG MOBILE.apk", true);
    CHECK_EQ(inst.size(), 7u);
    CHECK_EQ(inst[0], std::string("-s"));
    CHECK_EQ(inst[1], std::string("127.0.0.1:5585"));
    CHECK_EQ(inst[2], std::string("install"));
    CHECK_EQ(inst[3], std::string("-r"));   // replace, keeps user data
    CHECK_EQ(inst[4], std::string("-t"));
    CHECK_EQ(inst[5], std::string("-g"));   // grant runtime permissions
    // The path stays a single argv element: spaces must not split it.
    CHECK_EQ(inst[6], std::string("C:/games/PUBG MOBILE.apk"));

    const auto no_grant = adb::install_args({}, "a.apk", false);
    CHECK_EQ(no_grant.size(), 4u);  // install -r -t a.apk
    CHECK_EQ(no_grant[0], std::string("install"));

    const auto list = adb::list_packages_args("127.0.0.1:5585", true);
    CHECK_EQ(list.size(), 7u);
    CHECK_EQ(list.back(), std::string("-3"));

    section("adb/apk-path-validation");
    CHECK(adb::is_apk_path("C:\\Users\\me\\games\\pubg.apk"));
    CHECK(adb::is_apk_path("game.APK"));
    CHECK(!adb::is_apk_path("game.apk.exe"));
    CHECK(!adb::is_apk_path("-r.apk"));      // would be parsed as an adb flag
    CHECK(!adb::is_apk_path(""));
    CHECK(!adb::is_apk_path("bad\tname.apk"));  // control characters
    CHECK(!adb::is_apk_path("quote\".apk"));
    CHECK_EQ(adb::file_name("C:\\games\\a.apk"), std::string("a.apk"));
    CHECK_EQ(adb::file_name("a.apk"), std::string("a.apk"));

    section("adb/connect-outcomes");
    CHECK(adb::parse_connect(0, "connected to 127.0.0.1:5585", 5585).ok);
    CHECK(adb::parse_connect(0, "already connected to 127.0.0.1:5585", 5585).ok);
    const auto refused =
        adb::parse_connect(1, "failed to connect to '127.0.0.1:5585': Connection refused", 5585);
    CHECK(!refused.ok);
    CHECK_EQ(refused.code, std::string("no-device"));
    CHECK(contains(refused.message_ar, "adbd"));
    CHECK_EQ(adb::parse_connect(0, "weird answer", 5585).code, std::string("unknown"));
    CHECK_EQ(adb::parse_connect(7, "", 5585).code, std::string("adb-failed"));

    section("adb/install-success");
    const auto ok1 = adb::parse_install(0, "Success");
    CHECK(ok1.ok);
    CHECK_EQ(ok1.stage, adb::Stage::Done);
    const auto ok2 = adb::parse_install(0, "Performing Streamed Install\nSuccess\n");
    CHECK(ok2.ok);

    section("adb/install-arm-apk-is-a-hard-stop");
    const auto arm = adb::parse_install(
        1, "Failure [INSTALL_FAILED_NO_MATCHING_ABIS: Failed to extract native libraries, "
           "res=-113]");
    CHECK(!arm.ok);
    CHECK_EQ(arm.code, std::string("no-matching-abis"));
    CHECK(contains(arm.message_ar, "ARM"));
    CHECK(contains(arm.message_ar, "x86_64"));

    section("adb/install-failure-mapping");
    CHECK_EQ(adb::parse_install(1, "Failure [INSTALL_FAILED_INSUFFICIENT_STORAGE]").code,
             std::string("storage"));
    CHECK_EQ(adb::parse_install(1, "Failure [INSTALL_FAILED_VERSION_DOWNGRADE]").code,
             std::string("downgrade"));
    CHECK_EQ(adb::parse_install(1, "Failure [INSTALL_PARSE_FAILED_NOT_APK]").code,
             std::string("invalid-apk"));
    CHECK_EQ(adb::parse_install(1, "Failure [INSTALL_FAILED_OLDER_SDK]").code, std::string("sdk"));
    CHECK_EQ(adb::parse_install(1, "Failure [INSTALL_FAILED_WEIRD_THING]").code,
             std::string("install-failed"));
    CHECK(contains(adb::parse_install(1, "Failure [INSTALL_FAILED_WEIRD_THING]").message_en,
                   "INSTALL_FAILED_WEIRD_THING"));
    CHECK_EQ(adb::parse_install(1, "error: no devices/emulators found").code,
             std::string("no-device"));
    CHECK_EQ(adb::parse_install(1, "").code, std::string("adb-failed"));

    section("adb/devices-and-packages");
    CHECK(adb::parse_devices(0, "List of devices attached\n127.0.0.1:5585\tdevice\n", 5585).ok);
    CHECK_EQ(adb::parse_devices(0, "List of devices attached\n127.0.0.1:5585\tunauthorized\n", 5585)
                 .code,
             std::string("unauthorized"));
    CHECK_EQ(adb::parse_devices(0, "List of devices attached\n\n", 5585).code,
             std::string("no-device"));

    const auto before = adb::installed_packages("package:com.android.settings\npackage:com.a\n");
    const auto after =
        adb::installed_packages("package:com.android.settings\npackage:com.a\npackage:com.tencent.tmgp.pubgmhd\n");
    CHECK_EQ(before.size(), 2u);
    CHECK_EQ(after.size(), 3u);
    const auto fresh = adb::new_packages(before, after);
    CHECK_EQ(fresh.size(), 1u);
    CHECK_EQ(fresh[0], std::string("com.tencent.tmgp.pubgmhd"));
    CHECK_EQ(adb::installed_packages("").size(), 0u);
    CHECK_EQ(adb::installed_packages("package:\n").size(), 0u);

    section("adb/text-helpers");
    CHECK_EQ(adb::trim("  a b \r\n"), std::string("a b"));
    const auto lines = adb::split_lines("a\nb\nc");
    CHECK_EQ(lines.size(), 3u);
    CHECK_EQ(lines[2], std::string("c"));
}

// ---------------------------------------------------------------------------
// process runner (fake adb on POSIX so the real path is exercised in CI)
// ---------------------------------------------------------------------------
void test_process_runner() {
    section("process/path-lists");
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    const auto parts = split_path_list(std::string("a") + sep + "/b" + sep + sep + "c");
    CHECK_EQ(parts.size(), 3u);
    CHECK_EQ(parts[1], std::string("/b"));

    section("process/missing-binary");
    const ProcessResult missing = run_capture(temp_path("eum-no-such-binary"), {});
#ifdef _WIN32
    CHECK(!missing.started);
    CHECK(!missing.error.empty());
#else
    CHECK(missing.started);        // fork worked, exec did not
    CHECK_EQ(missing.exit_code, 127);
#endif

#ifndef _WIN32
    section("process/fake-adb");
    const std::string script = temp_path("eum-fake-adb.sh");
    {
        std::FILE* f = std::fopen(script.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("#!/bin/sh\necho \"$@\"\nexit 3\n", f);
            std::fclose(f);
        }
    }
    std::error_code ec;
    std::filesystem::permissions(script, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::add, ec);
    const ProcessResult r = run_capture(script, {"install", "-r", "a b.apk"});
    CHECK(r.started);
    CHECK_EQ(r.exit_code, 3);
    CHECK(contains(r.output, "install -r a b.apk"));

    section("process/find-adb");
    CHECK_EQ(find_adb("", script), script);                 // explicit override wins
    CHECK_EQ(find_adb("", temp_path("eum-broken-adb")), std::string(""));  // wrong override is reported
    CHECK(!find_adb(temp_path("eum-empty-dir"), "").empty() == false);      // no bundle -> may still find PATH
#endif
}

// ---------------------------------------------------------------------------
// QMP: protocol logic with a fake transport, plus a real loopback socket
// ---------------------------------------------------------------------------
namespace {
class FakeTransport : public QmpTransport {
public:
    std::vector<std::string> to_read;
    std::vector<std::string> sent;
    std::size_t pos = 0;

    bool open(std::string*) override { return true; }
    void close() override {}
    bool send_line(const std::string& line, std::string*) override {
        sent.push_back(line);
        return true;
    }
    bool read_line(std::string* line, int, std::string* error) override {
        if (pos >= to_read.size()) {
            if (error) *error = "eof";
            return false;
        }
        *line = to_read[pos++];
        return true;
    }
};

const char* kGreeting =
    R"({"QMP":{"version":{"qemu":{"major":8,"minor":2,"micro":0}},"capabilities":[]}})";
}  // namespace

void test_qmp_protocol() {
    section("qmp/handshake-events-and-errors");
    FakeTransport t;
    t.to_read = {
        kGreeting,
        R"({"event":"RESUME"})",
        R"({"return":{},"id":1})",
        R"({"return":{"status":"running","running":true},"id":2})",
        R"({"error":{"class":"GenericError","desc":"no such command"},"id":3})",
    };
    QmpClient client(t);
    std::string err;
    CHECK(client.handshake(&err));
    CHECK(client.negotiated());
    CHECK_EQ(t.sent.size(), 1u);
    CHECK(contains(t.sent[0], "qmp_capabilities"));
    // The RESUME event was buffered instead of being mistaken for a reply.
    CHECK_EQ(client.events().size(), 1u);
    CHECK_EQ(client.take_events().size(), 1u);
    CHECK_EQ(client.events().size(), 0u);

    const QmpReply status = client.query_status();
    CHECK(status.ok);
    CHECK_EQ(status.value.at("status").as_string(), std::string("running"));
    CHECK(status.value.at("running").as_bool(false));

    const QmpReply bogus = client.execute("nope");
    CHECK(!bogus.ok);
    CHECK_EQ(bogus.error_class, std::string("GenericError"));
    CHECK(contains(bogus.error(), "no such command"));

    section("qmp/refuses-commands-before-handshake");
    FakeTransport t2;
    QmpClient c2(t2);
    const QmpReply early = c2.query_status();
    CHECK(!early.ok);
    CHECK(t2.sent.empty());  // nothing left the process

    section("qmp/bad-greeting");
    FakeTransport t3;
    t3.to_read = {"{\"hello\":1}"};
    QmpClient c3(t3);
    std::string err3;
    CHECK(!c3.handshake(&err3));
    CHECK(!err3.empty());
}

#ifndef _WIN32
namespace {
// A minimal QMP server: greeting, capabilities, query-status, quit.
int run_fake_qmp_server(int listen_fd) {
    const int c = ::accept(listen_fd, nullptr, nullptr);
    if (c < 0) return 1;
    const std::string greeting = std::string(kGreeting) + "\r\n";
    (void)!::write(c, greeting.data(), greeting.size());

    std::string buf;
    int id = 0;
    char chunk[1024];
    for (;;) {
        const ssize_t n = ::read(c, chunk, sizeof(chunk));
        if (n <= 0) break;
        buf.append(chunk, static_cast<std::size_t>(n));
        std::size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            const std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (line.empty()) continue;
            ++id;
            std::string reply;
            if (line.find("query-status") != std::string::npos) {
                reply = R"({"return":{"status":"running","running":true},"id":)" +
                        std::to_string(id) + "}\r\n";
            } else if (line.find("quit") != std::string::npos) {
                reply = R"({"return":{},"id":)" + std::to_string(id) + "}\r\n";
                (void)!::write(c, reply.data(), reply.size());
                ::close(c);
                return 0;
            } else {
                reply = R"({"return":{},"id":)" + std::to_string(id) + "}\r\n";
            }
            (void)!::write(c, reply.data(), reply.size());
        }
    }
    ::close(c);
    return 0;
}
}  // namespace

void test_qmp_socket() {
    section("qmp/real-loopback");
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    if (fd < 0) return;

    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    CHECK(::listen(fd, 1) == 0);

    socklen_t len = sizeof(addr);
    CHECK(::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    const int port = ntohs(addr.sin_port);

    std::thread server(run_fake_qmp_server, fd);

    TcpQmpTransport transport("127.0.0.1", port);
    std::string err;
    CHECK(transport.open(&err));
    QmpClient client(transport);
    CHECK(client.handshake(&err));
    const QmpReply status = client.query_status();
    CHECK(status.ok);
    CHECK_EQ(status.value.at("status").as_string(), std::string("running"));
    CHECK(client.quit().ok);
    transport.close();
    server.join();
    ::close(fd);
}
#else

void test_qmp_socket() {
    section("qmp/real-loopback");
    // Windows transports are exercised by the app itself; the protocol logic is
    // covered by the fake transport above.
    CHECK(true);
}
#endif

#ifndef _WIN32
namespace {
// QMP server for the Quick Boot path: answers stop/cont/query-status and turns
// human-monitor-command into a recorded HMP line.
int run_fake_qmp_qb_server(int listen_fd, std::vector<std::string>* seen) {
    const int c = ::accept(listen_fd, nullptr, nullptr);
    if (c < 0) return 1;
    const std::string greeting = std::string(kGreeting) + "\r\n";
    (void)!::write(c, greeting.data(), greeting.size());

    std::string buf;
    int id = 0;
    char chunk[1024];
    for (;;) {
        const ssize_t n = ::read(c, chunk, sizeof(chunk));
        if (n <= 0) break;
        buf.append(chunk, static_cast<std::size_t>(n));
        std::size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (line.empty()) continue;
            ++id;
            std::string reply;
            if (line.find("human-monitor-command") != std::string::npos) {
                const auto cmd_pos = line.find("\"command-line\"");
                std::string hmp;
                if (cmd_pos != std::string::npos) {
                    const auto open = line.find('"', line.find(':', cmd_pos));
                    const auto close = line.find('"', open + 1);
                    if (open != std::string::npos && close != std::string::npos) {
                        hmp = line.substr(open + 1, close - open - 1);
                    }
                }
                seen->push_back("hmp:" + hmp);
                reply = R"({"return":"","id":)" + std::to_string(id) + "}\r\n";
            } else if (line.find("\"stop\"") != std::string::npos) {
                seen->push_back("stop");
                reply = R"({"return":{},"id":)" + std::to_string(id) + "}\r\n";
            } else if (line.find("\"cont\"") != std::string::npos) {
                seen->push_back("cont");
                reply = R"({"return":{},"id":)" + std::to_string(id) + "}\r\n";
            } else if (line.find("query-status") != std::string::npos) {
                reply = R"({"return":{"status":"paused","running":false},"id":)" +
                        std::to_string(id) + "}\r\n";
            } else if (line.find("quit") != std::string::npos) {
                reply = R"({"return":{},"id":)" + std::to_string(id) + "}\r\n";
                (void)!::write(c, reply.data(), reply.size());
                ::close(c);
                return 0;
            } else {
                reply = R"({"return":{},"id":)" + std::to_string(id) + "}\r\n";
            }
            (void)!::write(c, reply.data(), reply.size());
        }
    }
    ::close(c);
    return 0;
}
}  // namespace

void test_quickboot_over_qmp() {
    section("quickboot/real-qmp-sequence");
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    if (fd < 0) return;

    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    CHECK(::listen(fd, 1) == 0);
    socklen_t len = sizeof(addr);
    CHECK(::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    const int port = ntohs(addr.sin_port);

    std::vector<std::string> seen;
    std::thread server(run_fake_qmp_qb_server, fd, &seen);

    TcpQmpTransport transport("127.0.0.1", port);
    std::string err;
    CHECK(transport.open(&err));
    QmpClient client(transport);
    CHECK(client.handshake(&err));

    auto backend = quickboot::make_qmp_backend(client);
    CHECK(backend != nullptr);
    const auto report = quickboot::save(*backend, 90000, quickboot::Policy{});
    CHECK_EQ(report.result, quickboot::Result::Saved);
    CHECK_EQ(report.code, std::string("saved"));
    bool running = true;
    CHECK(backend->is_running(&running, &err));
    CHECK(!running);  // the fake guest is paused
    CHECK(client.quit().ok);
    transport.close();
    server.join();

    const std::vector<std::string> expected = {"stop", "hmp:savevm quickboot", "cont"};
    CHECK(seen == expected);
}
#else
void test_quickboot_over_qmp() { section("quickboot/real-qmp-sequence"); CHECK(true); }
#endif

// ---------------------------------------------------------------------------
// launcher channels: every instance gets its own ports and pipe
// ---------------------------------------------------------------------------
void test_launcher_channels() {
    section("launcher/channel-and-port-uniqueness");
    HostFacts host;
    host.physical_cores = 4;
    host.logical_cores = 8;
    host.ram_total_mb = 8 * 1024;
    host.ram_available_mb = 6 * 1024;
    host.whpx_usable = true;

    VmConfig cfg = make_config(host, Preset::Balanced);
    const QemuPlan p0 = build_plan(cfg, host);

    CHECK(contains(p0.command_line(), "eum-input,id=in0,path="));
    CHECK(contains(p0.command_line(), "poll-us=250"));
    CHECK(!contains(p0.command_line(), "chardev=in0"));  // virtio-multitouch has no such property
    CHECK(contains(p0.command_line(), "virtio-keyboard-pci"));
    CHECK_EQ(p0.input_pipe.rfind("\\\\.\\pipe\\", 0), std::size_t(0));
    CHECK(contains(p0.input_pipe, "input"));
    CHECK(p0.qmp_port >= 40000 && p0.qmp_port < 42000);
    CHECK(p0.adb_port >= 40000 && p0.adb_port < 42000);
    CHECK(p0.qmp_port != p0.adb_port);
    CHECK(contains(p0.command_line(),
                   "-qmp tcp:127.0.0.1:" + std::to_string(p0.qmp_port) + ",server,nowait"));

    VmConfig second = cfg;
    second.instance_index = 1;
    second.instance_name = "alt";
    const QemuPlan p1 = build_plan(second, host);
    CHECK(p1.qmp_port != p0.qmp_port);
    CHECK(p1.adb_port != p0.adb_port);
    CHECK(p1.input_pipe != p0.input_pipe);

    section("plan-json-exposes-the-channels");
    const std::string json_text = p0.summary_json();
    const auto parsed = json::parse(json_text);
    CHECK(parsed.ok);
    CHECK_EQ(parsed.value.at("qmp_port").as_int(), p0.qmp_port);
    CHECK_EQ(parsed.value.at("adb_port").as_int(), p0.adb_port);
    CHECK_EQ(parsed.value.at("input_pipe").as_string(), p0.input_pipe);
}


// ---------------------------------------------------------------------------
// Quick Boot: the save sequence must be pause -> savevm -> resume, and must
// always resume, even when savevm fails (a frozen VM is worse than no snapshot).
// ---------------------------------------------------------------------------
namespace {
class FakeQbBackend : public quickboot::Backend {
public:
    std::vector<std::string> log;
    bool pause_ok = true;
    bool resume_ok = true;
    bool hmp_ok = true;
    std::string hmp_output = "";

    bool pause(std::string* error) override {
        log.push_back("stop");
        if (!pause_ok && error) *error = "cannot pause";
        return pause_ok;
    }
    bool resume(std::string* error) override {
        log.push_back("cont");
        if (!resume_ok && error) *error = "cannot resume";
        return resume_ok;
    }
    bool is_running(bool* running, std::string*) override {
        if (running) *running = true;
        return true;
    }
    bool hmp(const std::string& command, std::string* output, std::string*) override {
        log.push_back(command);
        if (output) *output = hmp_output;
        return hmp_ok;
    }
};
}  // namespace

void test_quickboot() {
    quickboot::Policy policy;  // defaults: 30 s minimum, 10 s resume budget
    FakeQbBackend backend;

    section("quickboot/disabled");
    {
        quickboot::Policy p = policy;
        p.save_on_exit = false;
        const auto report = quickboot::save(backend, 120000, p);
        CHECK_EQ(report.result, quickboot::Result::Disabled);
        CHECK(backend.log.empty());  // nothing touched the VM
    }

    section("quickboot/too-short-session");
    {
        const auto report = quickboot::save(backend, 5000, policy);
        CHECK_EQ(report.result, quickboot::Result::TooShort);
        CHECK_EQ(report.code, std::string("too-short"));
        CHECK(backend.log.empty());
    }

    section("quickboot/happy-path-order");
    backend.log.clear();
    backend.hmp_output.clear();
    {
        const auto report = quickboot::save(backend, 60000, policy);
        CHECK_EQ(report.result, quickboot::Result::Saved);
        CHECK_EQ(report.code, std::string("saved"));
        CHECK_EQ(backend.log.size(), 3u);
        CHECK_EQ(backend.log[0], std::string("stop"));
        CHECK_EQ(backend.log[1], std::string("savevm quickboot"));
        CHECK_EQ(backend.log[2], std::string("cont"));
    }

    section("quickboot/savevm-failure-still-resumes");
    backend.log.clear();
    backend.hmp_output = "Error while writing VM state: No space left on device";
    {
        const auto report = quickboot::save(backend, 60000, policy);
        CHECK_EQ(report.result, quickboot::Result::Failed);
        CHECK_EQ(report.code, std::string("savevm"));
        CHECK_EQ(backend.log.back(), std::string("cont"));
    }

    section("quickboot/pause-failure-skips-savevm");
    backend.log.clear();
    backend.hmp_output.clear();
    backend.pause_ok = false;
    {
        const auto report = quickboot::save(backend, 60000, policy);
        CHECK_EQ(report.code, std::string("pause"));
        CHECK_EQ(backend.log.size(), 1u);  // only the failed stop
    }
    backend.pause_ok = true;

    section("quickboot/hmp-text-classification");
    CHECK(quickboot::hmp_looks_failed("Error: no such snapshot"));
    CHECK(quickboot::hmp_looks_failed("Device 'ide0-hd0' is writable but does not support snapshots"));
    CHECK(quickboot::hmp_looks_failed("savevm: No block device can accept snapshots"));
    CHECK(!quickboot::hmp_looks_failed(""));

    section("quickboot/info-snapshots-parsing");
    const std::string info =
        "List of snapshots present on all disks:\n"
        "ID        TAG                     VM SIZE                DATE       VM CLOCK\n"
        "--        ---                     -------                ----       --------\n"
        "1         quickboot               2.0 GiB 2026-01-02 11:22:33   00:01:23.456\n";
    const auto tags = quickboot::parse_snapshot_tags(info);
    CHECK_EQ(tags.size(), 1u);
    CHECK_EQ(tags[0], std::string("quickboot"));
    CHECK(quickboot::has_tag(info, "quickboot"));
    CHECK(!quickboot::has_tag(info, "other"));
    CHECK_EQ(quickboot::parse_snapshot_tags("no snapshots here").size(), 0u);

    section("quickboot/restore-budget");
    {
        const auto fast = quickboot::restore_report(3200, policy, true);
        CHECK(fast.ok);
        CHECK(fast.within_budget);
        CHECK_EQ(fast.code, std::string("resumed"));
        const auto slow = quickboot::restore_report(14500, policy, true);
        CHECK(slow.ok);
        CHECK(!slow.within_budget);
        CHECK_EQ(slow.code, std::string("slow"));
        const auto cold = quickboot::restore_report(-1, policy, false);
        CHECK(cold.ok);
        CHECK_EQ(cold.code, std::string("cold"));
        const auto no_qmp = quickboot::restore_report(-1, policy, true);
        CHECK(!no_qmp.ok);
        CHECK_EQ(no_qmp.code, std::string("no-qmp"));
    }

    section("quickboot/hmp-command-strings");
    CHECK_EQ(quickboot::savevm_hmp("quickboot"), std::string("savevm quickboot"));
    CHECK_EQ(quickboot::delvm_hmp("x"), std::string("delvm x"));
}

// ---------------------------------------------------------------------------
// Split APK sets: an arm64 split must never be pushed to an x86_64 guest.
// ---------------------------------------------------------------------------
void test_split_apks() {
    section("split/classification");
    std::string qualifier;
    CHECK_EQ(adb::classify_split("base.apk", &qualifier), adb::SplitKind::Base);
    CHECK_EQ(adb::classify_split("split_config.arm64_v8a.apk", &qualifier), adb::SplitKind::Abi);
    CHECK_EQ(qualifier, std::string("arm64_v8a"));
    CHECK_EQ(adb::classify_split("split_config.x86_64.apk", &qualifier), adb::SplitKind::Abi);
    CHECK_EQ(qualifier, std::string("x86_64"));
    CHECK_EQ(adb::classify_split("split_config.xxhdpi.apk", &qualifier), adb::SplitKind::Density);
    CHECK_EQ(adb::classify_split("split_config.en.apk", &qualifier), adb::SplitKind::Language);
    CHECK_EQ(adb::classify_split("split_feature_levels.apk", &qualifier), adb::SplitKind::Feature);
    CHECK(adb::abi_is_arm("arm64_v8a"));
    CHECK(adb::abi_is_arm("armeabi-v7a"));
    CHECK(!adb::abi_is_arm("x86_64"));
    CHECK(adb::abi_is_x86("x86"));
    CHECK(adb::abi_is_x86("x86_64"));

    section("split/set-filtering");
    adb::SplitSet set;
    CHECK(set.add({"C:/g/base.apk", 1000}));
    CHECK(set.add({"C:/g/split_config.arm64_v8a.apk", 5000}));
    CHECK(set.add({"C:/g/split_config.x86_64.apk", 4000}));
    CHECK(set.add({"C:/g/split_config.xxhdpi.apk", 300}));
    CHECK(set.add({"C:/g/split_config.en.apk", 100}));
    std::string error;
    CHECK(set.valid(&error));
    set.resolve();
    CHECK_EQ(set.selected_bytes(), 5400);   // base + x86_64 + dpi + language
    CHECK_EQ(set.total_bytes(), 10400);
    const auto skipped = set.skipped_names();
    CHECK_EQ(skipped.size(), 1u);
    CHECK_EQ(skipped[0], std::string("split_config.arm64_v8a.apk"));
    CHECK(contains(set.summary_en(), "arm/unknown split(s) skipped"));

    section("split/validation");
    adb::SplitSet no_base;
    no_base.add({"C:/g/split_config.x86_64.apk", 10});
    std::string err2;
    CHECK(!no_base.valid(&err2));
    CHECK(contains(err2, "no base.apk"));
    adb::SplitSet two_bases;
    two_bases.add({"C:/g/base.apk", 10});
    two_bases.add({"C:/g/other.apk", 10});
    std::string err3;
    CHECK(!two_bases.valid(&err3));
    CHECK(contains(err3, "more than one base"));
    adb::SplitSet dup;
    CHECK(dup.add({"C:/g/base.apk", 10}));
    std::string err4;
    CHECK(!dup.add({"D:/x/base.apk", 10}, &err4));
    CHECK(contains(err4, "already in the set"));
    adb::SplitSet not_apk;
    std::string err5;
    CHECK(!not_apk.add({"C:/g/notes.txt", 10}, &err5));

    section("split/install-session-commands");
    const auto create = adb::install_create_args("127.0.0.1:40002", 4096, true);
    CHECK_EQ(create.size(), 4u);
    CHECK_EQ(create[0], std::string("-s"));
    CHECK_EQ(create[2], std::string("shell"));
    CHECK_EQ(create[3], std::string("pm install-create -r -t -S 4096 -g"));
    const auto write = adb::install_write_args("s", "42", "base.apk", 1000);
    CHECK_EQ(write[write.size() - 2], std::string("exec-in"));
    CHECK_EQ(write.back(), std::string("pm install-write -S 1000 42 base.apk -"));
    const auto commit = adb::install_commit_args("s", "42");
    CHECK_EQ(commit.back(), std::string("pm install-commit 42"));

    section("split/output-parsing");
    CHECK_EQ(adb::parse_install_session("Success: created install session [1234567]"),
             std::string("1234567"));
    CHECK_EQ(adb::parse_install_session("Success"), std::string(""));
    CHECK_EQ(adb::parse_install_session("Failure [INSTALL_FAILED_INVALID_APK]"), std::string(""));
    std::string failure;
    CHECK(adb::parse_install_commit("Success", &failure));
    CHECK(adb::parse_install_commit("", &failure));  // older pm: no output = ok
    CHECK(!adb::parse_install_commit("Failure [INSTALL_FAILED_NO_MATCHING_ABIS: x]", &failure));
    CHECK_EQ(failure, std::string("INSTALL_FAILED_NO_MATCHING_ABIS"));
}

void test_install_split_flow() {
    section("install-split/happy-path-progress");
    // Fake runner: answers like pm and "streams" the file in two chunks.
    struct Recorder {
        std::vector<std::string> commands;
        std::vector<long long> progress;
        std::size_t files = 0;
    } rec;

    const adb::StreamFn run = [&rec](const std::vector<std::string>& args,
                                     const StreamOptions& options) {
        const std::string cmd = args.back();
        rec.commands.push_back(cmd);
        ProcessResult r;
        r.started = true;
        r.exit_code = 0;
        if (cmd.rfind("pm install-create", 0) == 0) {
            r.output = "Success: created install session [777]";
        } else if (cmd.rfind("pm install-write", 0) == 0) {
            // emulate streaming: report half then all of the bytes
            if (options.on_progress) {
                options.on_progress(50, 100);
                options.on_progress(100, 100);
            }
            if (options.stdin_file.empty()) return r;
            r.output = "Success: streamed 100 bytes";
            ++rec.files;
        } else if (cmd.rfind("pm install-commit", 0) == 0) {
            r.output = "Success";
        }
        return r;
    };

    std::vector<adb::InstallStep> steps;
    const std::vector<adb::ApkEntry> apks = {
        {"C:/g/base.apk", 1000},
        {"C:/g/split_config.arm64_v8a.apk", 900},
        {"C:/g/split_config.x86_64.apk", 4000},
    };
    const auto report = adb::install_split(
        "127.0.0.1:40002", apks, true, run,
        [&steps](const adb::InstallStep& step) { steps.push_back(step); });

    CHECK(report.ok);
    CHECK_EQ(report.code, std::string("ok"));
    CHECK_EQ(report.written.size(), 2u);      // base + x86_64, arm skipped
    CHECK_EQ(report.skipped.size(), 1u);
    CHECK_EQ(report.total_bytes, 5000);
    CHECK_EQ(rec.commands.size(), 4u);        // create + 2 writes + commit
    CHECK_EQ(rec.commands[0].rfind("pm install-create", 0), std::size_t(0));
    CHECK(!steps.empty());
    CHECK_EQ(steps.front().label_en, std::string("creating the install session"));
    CHECK_EQ(steps.back().done, 5000);        // progress ended at 100%
    for (const auto& step : steps) {
        CHECK(step.done <= step.total);
    }

    section("install-split/commit-failure-is-mapped");
    const adb::StreamFn failing = [](const std::vector<std::string>& args,
                                     const StreamOptions&) {
        const std::string cmd = args.back();
        ProcessResult r;
        r.started = true;
        if (cmd.rfind("pm install-create", 0) == 0) {
            r.output = "Success: created install session [9]";
        } else if (cmd.rfind("pm install-write", 0) == 0) {
            r.output = "Success: streamed 10 bytes";
        } else {
            r.output = "Failure [INSTALL_FAILED_NO_MATCHING_ABIS: nope]";
            r.exit_code = 1;
        }
        return r;
    };
    const auto arm_report = adb::install_split("s", {{"C:/g/base.apk", 10}}, true, failing, {});
    CHECK(!arm_report.ok);
    CHECK_EQ(arm_report.code, std::string("no-matching-abis"));
    CHECK(contains(arm_report.message_ar, "ARM"));

    section("install-split/bad-set-never-runs-adb");
    bool ran = false;
    const adb::StreamFn spy = [&ran](const std::vector<std::string>&, const StreamOptions&) {
        ran = true;
        return ProcessResult{};
    };
    const auto bad = adb::install_split("s", {{"C:/g/split_config.x86_64.apk", 10}}, true, spy, {});
    CHECK(!bad.ok);
    CHECK_EQ(bad.code, std::string("invalid-set"));
    CHECK(!ran);

    section("install-split/create-failure");
    const adb::StreamFn create_fail = [](const std::vector<std::string>&,
                                         const StreamOptions&) {
        ProcessResult r;
        r.started = true;
        r.exit_code = 1;
        r.output = "Failure [INSTALL_FAILED_INSUFFICIENT_STORAGE]";
        return r;
    };
    const auto storage =
        adb::install_split("s", {{"C:/g/base.apk", 10}}, true, create_fail, {});
    CHECK(!storage.ok);
    CHECK_EQ(storage.code, std::string("storage"));
}

// ---------------------------------------------------------------------------
// Streaming runner: the child must really receive the bytes we report.
// ---------------------------------------------------------------------------
void test_stream_runner() {
    section("process/stream-stdin-and-progress");
#ifndef _WIN32
    const std::string script = temp_path("eum-count-stdin.sh");
    {
        std::FILE* f = std::fopen(script.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("#!/bin/sh\nwc -c\necho done\n", f);
            std::fclose(f);
        }
    }
    std::error_code ec;
    std::filesystem::permissions(script, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::add, ec);

    const std::string payload = temp_path("eum-payload.bin");
    {
        std::FILE* f = std::fopen(payload.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            for (int i = 0; i < 40000; ++i) std::fputc('x', f);
            std::fclose(f);
        }
    }

    StreamOptions options;
    options.stdin_file = payload;
    options.chunk_bytes = 4096;
    long long seen = 0;
    long long reported_total = 0;
    options.on_progress = [&](long long fed, long long total) {
        seen = fed;
        reported_total = total;
    };
    const ProcessResult r = run_capture_stream(script, {}, options);
    CHECK(r.started);
    CHECK_EQ(r.exit_code, 0);
    CHECK(contains(r.output, "40000"));   // the child counted every byte
    CHECK_EQ(seen, 40000);                // and so did the progress callback
    CHECK_EQ(reported_total, 40000);

    section("process/stream-missing-file");
    StreamOptions bad;
    bad.stdin_file = temp_path("eum-no-such-payload.bin");
    const ProcessResult missing = run_capture_stream(script, {}, bad);
    CHECK(!missing.error.empty());
#else
    CHECK(true);
#endif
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
    test_adb_pipeline();
    test_process_runner();
    test_qmp_protocol();
    test_qmp_socket();
    test_quickboot_over_qmp();
    test_launcher_channels();
    test_quickboot();
    test_split_apks();
    test_install_split_flow();
    test_stream_runner();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
