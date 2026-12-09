// EUM Emulator - prototype CLI. This is the headless shell of the product:
// diagnostics, VM plan generation, profile validation and input-pipeline
// micro-benchmarks. The Qt/QML UI calls the same library.
// SPDX-License-Identifier: Apache-2.0
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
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

#include <cstdlib>
#include <filesystem>
#include <cinttypes>

#ifdef _WIN32
#include <io.h>
#define EUM_ISATTY(fd) _isatty(fd)
#else
#include <unistd.h>
#define EUM_ISATTY(fd) isatty(fd)
#endif

namespace {

using namespace eum;

constexpr const char* kVersion = "0.4.0";

int usage() {
    std::puts(
        "EUM - low-latency Android VM for Windows (prototype CLI)\n"
        "\n"
        "usage: eum <command> [options]\n"
        "\n"
        "  doctor [--json] [--ar]          check virtualization/WHPX/GPU/power and print fixes\n"
        "  plan   [--preset low|balanced|high] [--image F] [--dir D] [--json]\n"
        "                                   print the QEMU command line EUM would run\n"
        "  keymap validate <file.json>      validate a mapping profile (Arabic + English)\n"
        "  keymap export-default <file>     write the built-in PUBG Mobile profile\n"
        "  keymap show <file>               summarise bindings and sensitivities\n"
        "  bench  [--events N]              measure input-pipeline cost per event\n"
        "  abi    <abilist> [bridge]        check a guest image ABI list (decision C gate)\n"
        "  lat    [--ar]                    print the latency budget model\n"
        "  apk    install <apk...> [--dir D] [--port N] [--adb PATH] [--dry-run] [--json]\n"
        "                                   install base.apk + splits in one pm session\n"
        "  apk    list [--port N] [--adb PATH]   list installed 3rd-party packages\n"
        "  quickboot save|status|drop [--port N] [--tag T] [--min-session-ms N] [--json]\n"
        "                                   snapshot / inspect / delete the Quick Boot state\n"
        "  version\n");
    return 0;
}

void print_issues(const std::vector<Issue>& issues, bool arabic) {
    for (const auto& i : issues) {
        std::printf("%-8s %-28s %s\n", severity_key(i.severity), i.code.c_str(),
                    (arabic ? i.message_ar : i.message_en).c_str());
        const std::string& fix = arabic ? i.fix_ar : i.fix_en;
        if (!fix.empty()) std::printf("         -> %s\n", fix.c_str());
    }
}

int cmd_doctor(int argc, char** argv) {
    bool as_json = false;
    bool arabic = false;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--json") == 0) as_json = true;
        else if (std::strcmp(argv[i], "--ar") == 0) arabic = true;
    }
    const HostFacts facts = probe_host();
    const VmConfig cfg = make_config(facts, Preset::Balanced);
    const Report report = run_diagnostics(facts, cfg);
    if (as_json) {
        std::printf("%s\n", report_json(report).c_str());
    } else {
        std::printf("%s", report_text(report, arabic).c_str());
        if (!running_on_windows()) {
            std::puts("[note] host probe is synthetic on this platform; run on Windows for real data.");
        }
        const auto issues = validate_config(cfg, facts);
        if (!issues.empty()) {
            std::puts(arabic ? "ملاحظات على الإعداد المقترح:" : "Config notes:");
            print_issues(issues, arabic);
        }
    }
    return report.ready ? 0 : 2;
}

int cmd_plan(int argc, char** argv) {
    Preset preset = Preset::Balanced;
    std::string image = "system.img";
    std::string dir = ".";
    bool as_json = false;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--preset") == 0 && i + 1 < argc) preset = preset_from_key(argv[++i]);
        else if (std::strcmp(argv[i], "--image") == 0 && i + 1 < argc) image = argv[++i];
        else if (std::strcmp(argv[i], "--dir") == 0 && i + 1 < argc) dir = argv[++i];
        else if (std::strcmp(argv[i], "--json") == 0) as_json = true;
    }
    const HostFacts facts = probe_host();
    VmConfig cfg = make_config(facts, preset);
    cfg.image_base = image;
    cfg.overlay_dir = dir;
    const QemuPlan plan = build_plan(cfg, facts);

    if (as_json) {
        std::printf("%s\n", plan.summary_json().c_str());
        return 0;
    }
    std::printf("# preset=%s cores=%d ram=%dMB %dx%d@%d fps=%d accel=%s gfx=%s\n", preset_key(preset),
                cfg.cores, cfg.ram_mb, cfg.width, cfg.height, cfg.dpi, cfg.fps_cap,
                accel_key(plan.accel), gfx_api_key(cfg.gfx_api));
    std::printf("%s\n\n", plan.command_line().c_str());
    std::puts("# notes:");
    for (const auto& n : plan.notes) std::printf("#  [%s] %s\n", severity_key(n.severity), n.message_en.c_str());
    const auto issues = validate_config(cfg, facts);
    if (!issues.empty()) {
        std::puts("\n# warnings:");
        for (const auto& i : issues) std::printf("#  [%s] %s\n", severity_key(i.severity), i.message_en.c_str());
    }
    return 0;
}

int cmd_keymap(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string sub = argv[2];

    if (sub == "export-default") {
        if (argc < 4) return usage();
        std::string error;
        const Profile p = default_shooter_profile();
        if (!save_profile(argv[3], p, error)) {
            std::fprintf(stderr, "error: %s\n", error.c_str());
            return 1;
        }
        std::printf("wrote %s (%zu bindings, %zu macros)\n", argv[3], p.bindings.size(),
                    p.macros.size());
        return 0;
    }
    if (sub == "validate" || sub == "show") {
        if (argc < 4) return usage();
        std::vector<Issue> issues;
        auto p = load_profile(argv[3], issues);
        if (!p) {
            print_issues(issues, false);
            return 1;
        }
        const auto all = validate(*p);
        if (sub == "show") {
            std::printf("profile: %s  game: %s  bindings: %zu  macros: %zu\n", p->name.c_str(),
                        p->game.c_str(), p->bindings.size(), p->macros.size());
            for (const auto& b : p->bindings) {
                std::printf("  %-10s %-12s %-13s rect=(%.3f,%.3f,%.3f,%.3f) hold=%dms%s\n",
                            b.id.c_str(), b.key.c_str(), action_key(b.kind), b.rect.x, b.rect.y,
                            b.rect.w, b.rect.h, b.hold_ms, b.combat ? " [combat]" : "");
            }
            SensitivityModel model(*p);
            std::printf("  sensitivity: ");
            for (int i = 0; i < static_cast<int>(ScopeState::Count); ++i) {
                const auto s = static_cast<ScopeState>(i);
                std::printf("%s=%.2f (%.1f cm/360)  ", scope_key(s), p->sensitivity_for(s),
                            model.cm_per_360(s));
            }
            std::printf("\n");
        }
        print_issues(issues, false);
        print_issues(all, false);
        const bool blocking = has_blocking(all) || has_blocking(issues);
        std::printf("%s: %s (%zu issues, %zu blocking)\n", argv[3],
                    blocking ? "INVALID" : "OK", issues.size() + all.size(),
                    count_at_least(all, Severity::Error) + count_at_least(issues, Severity::Error));
        return blocking ? 1 : 0;
    }
    return usage();
}

int cmd_bench(int argc, char** argv) {
    long events = 5'000'000;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--events") == 0 && i + 1 < argc) events = std::strtol(argv[++i], nullptr, 10);
    }
    const Profile profile = default_shooter_profile();
    SensitivityModel model(profile);
    MoveResolver move;
    move.set_deadzone(profile.stick_deadzone);

    // 1) Raw mouse -> camera degrees (the true hot path, per WM_INPUT sample).
    volatile double sink = 0.0;
    const auto t0 = std::chrono::steady_clock::now();
    for (long i = 0; i < events; ++i) {
        const double dx = static_cast<double>((i % 7) - 3);
        const double dy = static_cast<double>((i % 5) - 2);
        const LookDelta d = model.on_mouse(dx, dy);
        sink = sink + d.yaw_deg + d.pitch_deg;
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double ns_per_mouse =
        static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()) /
        static_cast<double>(events);

    // 2) Full synthetic touch generation through the scheduler.
    TouchScheduler sched(10);
    const Binding* fire = nullptr;
    const Binding* inventory = nullptr;
    for (const auto& b : profile.bindings) {
        if (b.id == "fire") fire = &b;
        if (b.id == "inventory") inventory = &b;
    }
    const Rect fire_rect = fire ? fire->rect : Rect{0.8, 0.6, 0.1, 0.1};
    const Rect inv_rect = inventory ? inventory->rect : Rect{0.1, 0.02, 0.06, 0.08};
    std::int64_t clock_us = 0;
    const long taps = events / 10;
    const auto t2 = std::chrono::steady_clock::now();
    for (long i = 0; i < taps; ++i) {
        sched.tap("fire", fire_rect, 45, clock_us);
        clock_us += 1000;
        (void)sched.drain(clock_us);
        sched.tap("inventory", inv_rect, 55, clock_us);
        clock_us += 1000;
        (void)sched.drain(clock_us);
    }
    const auto t3 = std::chrono::steady_clock::now();
    const double ns_per_tap =
        static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t3 - t2).count()) /
        static_cast<double>(taps * 2);

    // 3) Frame pacer: simulate 10 s of callbacks with 0.4 ms clock granularity.
    FramePacer pacer(60.0, false);
    std::int64_t now_ns = 0;
    const std::int64_t end_ns = 10'000'000'000LL;
    while (now_ns < end_ns) {
        pacer.tick(now_ns);
        now_ns += 400'000;  // 2.5 kHz poll
    }

    // 4) SPSC ring throughput (the shared-memory hop to QEMU).
    InputRing ring;
    const long ring_events = events < 2'000'000 ? events : 2'000'000;
    const auto t4 = std::chrono::steady_clock::now();
    std::uint64_t popped = 0;
    for (long i = 0; i < ring_events; ++i) {
        InputPacket p{};
        p.qpc_us = i;
        p.type = 0;
        p.x = 0.5f;
        ring.push(p);
        InputPacket out{};
        if (ring.pop(out)) ++popped;
    }
    const auto t5 = std::chrono::steady_clock::now();
    const double ns_per_ring =
        static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(t5 - t4).count()) /
        static_cast<double>(ring_events);

    std::printf("input pipeline micro-benchmark (%ld events)\n", events);
    std::printf("  mouse->camera            : %8.1f ns/event  (%.1f M events/s)\n", ns_per_mouse,
                1000.0 / (ns_per_mouse > 0 ? ns_per_mouse : 1));
    std::printf("  tap->touch events        : %8.1f ns/tap    (2 events per tap)\n", ns_per_tap);
    std::printf("  spsc ring push+pop       : %8.1f ns/packet\n", ns_per_ring);
    std::printf("  frame pacer (60 Hz, 10 s): frames=%llu missed=%llu mean_jitter=%.3f ms p99=%.3f ms\n",
                static_cast<unsigned long long>(pacer.stats().frames),
                static_cast<unsigned long long>(pacer.stats().missed_deadlines),
                pacer.stats().mean_jitter_ms, pacer.stats().p99_jitter_ms);
    std::printf("  scheduler lag            : max=%lld us p99=%lld us\n",
                static_cast<long long>(sched.stats().max_schedule_lag_us),
                static_cast<long long>(sched.stats().p99_schedule_lag_us));
    std::printf("  (these are host CPU costs; glass-to-photon needs Windows + a latency probe)\n");
    std::printf("  checksum=%.3f popped=%llu\n", sink, static_cast<unsigned long long>(popped));
    return 0;
}

int cmd_abi(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string abilist = argv[2];
    const std::string bridge = argc > 3 ? argv[3] : "";
    const AbiReport r = check_guest_abi(abilist, bridge);
    std::printf("abilist: %s\nbridge : %s\n", abilist.c_str(), bridge.empty() ? "(none)" : bridge.c_str());
    std::printf("x86_64 : %s   arm abis: %s   usable: %s\n", r.x86_64 ? "yes" : "no",
                r.has_arm_abis ? "yes" : "no", r.usable() ? "yes" : "no");
    for (const auto& i : r.issues) {
        std::printf("[%s] %s\n        %s\n", severity_key(i.severity), i.message_en.c_str(),
                    i.message_ar.c_str());
        if (!i.fix_en.empty()) std::printf("   ->   %s\n", i.fix_en.c_str());
    }
    return r.usable() ? 0 : 2;
}

int cmd_lat(int argc, char** argv) {
    bool arabic = false;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--ar") == 0) arabic = true;
    }
    const LatencyBudget b;
    if (arabic) {
        std::printf("ميزانية زمن الاستجابة (ميكروثانية):\n");
        std::printf("  Raw Input            %6lld\n", static_cast<long long>(b.raw_input_us));
        std::printf("  طابور الـ ring        %6lld\n", static_cast<long long>(b.ring_queue_us));
        std::printf("  تحويل الإجراء        %6lld\n", static_cast<long long>(b.mapping_us));
        std::printf("  ذاكرة مشتركة IPC     %6lld\n", static_cast<long long>(b.shared_mem_ipc_us));
        std::printf("  QEMU kick            %6lld\n", static_cast<long long>(b.qemu_kick_us));
        std::printf("  توزيع داخل الأندرويد %6lld\n", static_cast<long long>(b.guest_dispatch_us));
        std::printf("  --- إدخال إلى الـ guest: %lld ميكروثانية (الهدف < 10000)\n",
                    static_cast<long long>(b.input_to_guest_us()));
        std::printf("  + رسم وعرض على الشاشة: %lld ميكروثانية إجمالي glass-to-photon\n",
                    static_cast<long long>(b.glass_to_photon_us()));
    } else {
        std::printf("latency budget (microseconds):\n");
        std::printf("  raw input            %6lld\n", static_cast<long long>(b.raw_input_us));
        std::printf("  ring queue           %6lld\n", static_cast<long long>(b.ring_queue_us));
        std::printf("  action mapping       %6lld\n", static_cast<long long>(b.mapping_us));
        std::printf("  shared-mem IPC       %6lld\n", static_cast<long long>(b.shared_mem_ipc_us));
        std::printf("  qemu kick            %6lld\n", static_cast<long long>(b.qemu_kick_us));
        std::printf("  guest dispatch       %6lld\n", static_cast<long long>(b.guest_dispatch_us));
        std::printf("  --- input->guest: %lld us (target < 10000)\n",
                    static_cast<long long>(b.input_to_guest_us()));
        std::printf("  + compose/scanout: %lld us glass-to-photon\n",
                    static_cast<long long>(b.glass_to_photon_us()));
    }
    std::printf("  meets 10 ms target: %s\n", b.meets() ? "yes" : "no");
    return 0;
}


// ---------------------------------------------------------------------------
// apk: install an APK into the running guest.
// Exit codes: 0 ok, 2 usage, 3 adb missing, 4 device/connection, 5 install.
// ---------------------------------------------------------------------------
std::string human_bytes(long long bytes) {
    char buf[64];
    if (bytes >= (1024LL * 1024 * 1024)) {
        std::snprintf(buf, sizeof(buf), "%.2f GiB", static_cast<double>(bytes) / (1024.0 * 1024 * 1024));
    } else if (bytes >= (1024LL * 1024)) {
        std::snprintf(buf, sizeof(buf), "%.1f MiB", static_cast<double>(bytes) / (1024.0 * 1024));
    } else if (bytes >= 1024) {
        std::snprintf(buf, sizeof(buf), "%.0f KiB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%lld B", bytes);
    }
    return buf;
}

// Real progress: the numbers come from bytes we already handed to adb.
class ProgressBar {
public:
    void update(const adb::InstallStep& step) {
        const bool tty = EUM_ISATTY(1) != 0;
        const int pct = step.total > 0 ? static_cast<int>((step.done * 100) / step.total) : 0;
        const auto now = std::chrono::steady_clock::now();
        const auto since = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_).count();
        if (pct == last_pct_ && since < 120 && step.index == last_index_) return;
        // Non-tty output must not be a carriage-return soup: print every 10 %.
        if (!tty && pct / 10 == last_pct_ / 10 && pct != 100) {
            last_pct_ = pct;
            last_index_ = step.index;
            last_ = now;
            return;
        }
        last_pct_ = pct;
        last_index_ = step.index;
        last_ = now;

        constexpr int kWidth = 24;
        const int filled = (pct * kWidth) / 100;
        std::string bar;
        for (int i = 0; i < kWidth; ++i) bar += (i < filled ? '#' : '.');
        std::printf("%s[%s] %3d%%  %s / %s  %s", tty ? "\r" : "", bar.c_str(), pct,
                    human_bytes(step.done).c_str(), human_bytes(step.total).c_str(),
                    step.label_en.c_str());
        std::fflush(stdout);
        if (!tty || pct == 100) std::printf("\n");
    }
    void finish() {
        if (EUM_ISATTY(1) != 0) std::printf("\n");
    }

private:
    std::chrono::steady_clock::time_point last_{};
    int last_pct_ = -1;
    int last_index_ = -1;
};

int cmd_apk(int argc, char** argv) {
    const char* sub = argc >= 3 ? argv[2] : nullptr;
    if (sub == nullptr) {
        std::puts("usage:\n"
                  "  eum apk install <base.apk> [split.apk ...] [--dir D] [--port N] [--serial S]\n"
                  "                  [--adb PATH] [--no-grant] [--dry-run] [--json]\n"
                  "  eum apk list [--port N] [--serial S] [--adb PATH]\n"
                  "  eum apk connect [--port N] [--adb PATH]\n"
                  "\n"
                  "  A bundle install = base.apk + split_config.*.apk in one session;\n"
                  "  arm64/armeabi splits are refused before anything is pushed.");
        return 2;
    }

    std::vector<std::string> apk_inputs;
    std::string apk_dir;
    std::string adb_override;
    std::string serial;
    int port = 40002;  // instance 0 default: 40000 + 0*4 + 2
    bool grant = true;
    bool dry_run = false;
    bool as_json = false;

    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--port" && i + 1 < argc) port = std::atoi(argv[++i]);
        else if (a == "--serial" && i + 1 < argc) serial = argv[++i];
        else if (a == "--adb" && i + 1 < argc) adb_override = argv[++i];
        else if (a == "--no-grant") grant = false;
        else if (a == "--dry-run") dry_run = true;
        else if (a == "--json") as_json = true;
        else if (a == "--dir" && i + 1 < argc) apk_dir = argv[++i];
        else if (!a.empty() && a[0] == '-') {
            std::printf("[error] unknown option %s\n", a.c_str());
            return 2;
        } else {
            apk_inputs.push_back(a);
        }
    }

    const std::string target = serial.empty() ? adb::serial_for(port) : serial;

    if (const char* env = std::getenv("EUM_ADB"); env != nullptr && adb_override.empty()) {
        adb_override = env;
    }
    const std::string adb_bin = find_adb(exe_dir(), adb_override);

    auto require_adb = [&]() {
        if (!adb_bin.empty()) return true;
        std::printf(
            "[error] adb not found.\n"
            "        looked for: %s\n"
            "        fix: put platform-tools\\adb.exe next to eum.exe, or set EUM_ADB=<path>\n",
            adb_override.empty() ? "platform-tools\\adb.exe, then PATH" : adb_override.c_str());
        return false;
    };

    const std::string sub_s = sub;
    if (sub_s == "install") {
        // Gather the set: positional APKs plus everything in --dir.
        std::vector<std::string> paths = apk_inputs;
        if (!apk_dir.empty()) {
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(apk_dir, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                const std::string p = entry.path().string();
                if (adb::is_apk_path(p)) paths.push_back(p);
            }
            if (ec) {
                std::printf("[error] cannot read --dir %s: %s\n", apk_dir.c_str(),
                            ec.message().c_str());
                return 2;
            }
        }
        if (paths.empty()) {
            std::puts("[error] apk install needs a file: eum apk install game.apk "
                      "(or --dir <folder-of-splits>)");
            return 2;
        }

        std::vector<adb::ApkEntry> entries;
        for (const auto& path : paths) {
            if (!adb::is_apk_path(path)) {
                std::printf("[error] %s does not look like an APK (.apk expected)\n", path.c_str());
                return 2;
            }
            std::error_code ec;
            const auto size = std::filesystem::file_size(path, ec);
            if (ec) {
                std::printf("[error] cannot read %s: %s\n", path.c_str(), ec.message().c_str());
                return 2;
            }
            entries.push_back({path, static_cast<long long>(size)});
        }

        adb::SplitSet set;
        std::string set_error;
        for (const auto& entry : entries) {
            if (!set.add(entry, &set_error)) {
                std::printf("[error] %s\n", set_error.c_str());
                return 2;
            }
        }
        if (!set.valid(&set_error)) {
            std::printf("[error] invalid APK set: %s\n", set_error.c_str());
            return 2;
        }
        set.resolve();

        if (!require_adb()) return 3;

        const long long total = set.selected_bytes();
        const auto skipped = set.skipped_names();
        for (const auto& name : skipped) {
            std::printf("[skip] %s (ARM split: decision C runs x86_64 guests only)\n", name.c_str());
        }

        if (dry_run) {
            std::printf("adb = %s\n", adb_bin.c_str());
            const auto c = adb::connect_args(port);
            std::printf("%s", adb_bin.c_str());
            for (const auto& a : c) std::printf(" %s", a.c_str());
            std::printf("\n");
            const auto create = adb::install_create_args(target, total, grant);
            std::printf("%s", adb_bin.c_str());
            for (const auto& a : create) std::printf(" %s", a.c_str());
            std::printf("\n");
            for (const auto& f : set.files) {
                if (!f.selected) continue;
                std::printf("%s", adb_bin.c_str());
                for (const auto& a : adb::install_write_args(target, "<session>", f.name, f.entry.size)) {
                    std::printf(" %s", a.c_str());
                }
                std::printf("   # streams %s from stdin\n", human_bytes(f.entry.size).c_str());
            }
            std::printf("%s", adb_bin.c_str());
            for (const auto& a : adb::install_commit_args(target, "<session>")) std::printf(" %s", a.c_str());
            std::printf("\n%s\n", set.summary_en().c_str());
            return 0;
        }

        std::puts("[1/3] connecting");
        const ProcessResult conn = run_capture(adb_bin, adb::connect_args(port), 8000);
        if (!conn.started) {
            std::printf("[error] could not run adb: %s\n", conn.error.c_str());
            return 3;
        }
        const adb::Outcome co = adb::parse_connect(conn.exit_code, conn.output, port);
        if (!co.ok) {
            std::printf("[error] %s\n        (%s)\n", co.message_en.c_str(), co.detail.c_str());
            return 4;
        }

        std::printf("[2/3] pushing %s\n", set.summary_en().c_str());
        ProgressBar bar;
        const adb::StreamFn runner = [&adb_bin](const std::vector<std::string>& args,
                                                const StreamOptions& options) {
            return run_capture_stream(adb_bin, args, options);
        };
        const auto report = adb::install_split(
            target, entries, grant, runner,
            [&bar](const adb::InstallStep& step) { bar.update(step); });
        bar.finish();

        if (!report.ok) {
            std::printf("[error] %s\n        %s\n        code=%s\n", report.message_en.c_str(),
                        adb::trim(report.detail).c_str(), report.code.c_str());
            if (as_json) {
                json::Value root = json::Value::object();
                root["ok"] = json::Value(false);
                root["code"] = json::Value(report.code);
                root["message"] = json::Value(report.message_en);
                root["detail"] = json::Value(adb::trim(report.detail));
                root["serial"] = json::Value(target);
                std::printf("%s\n", json::dump(root, true).c_str());
            }
            return report.code == "invalid-set" ? 2 : (report.code == "no-adb" ? 3 : 5);
        }

        std::puts("[3/3] installed");
        if (as_json) {
            json::Value root = json::Value::object();
            root["ok"] = json::Value(true);
            root["code"] = json::Value(report.code);
            root["serial"] = json::Value(target);
            root["adb"] = json::Value(adb_bin);
            root["bytes"] = json::Value(static_cast<double>(report.total_bytes));
            json::Value written = json::Value::array();
            for (const auto& name : report.written) written.push(json::Value(name));
            json::Value left = json::Value::array();
            for (const auto& name : report.skipped) left.push(json::Value(name));
            root["written"] = written;
            root["skipped"] = left;
            root["detail"] = json::Value(adb::trim(report.detail));
            std::printf("%s\n", json::dump(root, true).c_str());
        } else {
            std::printf("ok: %zu APK(s), %s -> %s\n", report.written.size(),
                        human_bytes(report.total_bytes).c_str(), target.c_str());
            std::printf("(start the app inside Android; EUM does not launch it for you)\n");
        }
        return 0;
    }

    if (sub_s == "list") {
        if (!require_adb()) return 3;
        if (dry_run) {
            std::printf("%s", adb_bin.c_str());
            for (const auto& a : adb::list_packages_args(target, true)) std::printf(" %s", a.c_str());
            std::printf("\n");
            return 0;
        }
        const ProcessResult conn = run_capture(adb_bin, adb::connect_args(port), 8000);
        if (!conn.started) {
            std::printf("[error] could not run adb: %s\n", conn.error.c_str());
            return 3;
        }
        const ProcessResult listed = run_capture(adb_bin, adb::list_packages_args(target, true), 20000);
        if (!listed.started) {
            std::printf("[error] could not run adb: %s\n", listed.error.c_str());
            return 3;
        }
        const auto packages = adb::installed_packages(listed.output);
        if (packages.empty()) {
            std::printf("[warn] no third-party packages (%s)\n", adb::trim(listed.output).c_str());
        }
        for (const auto& p : packages) std::printf("%s\n", p.c_str());
        return packages.empty() ? 4 : 0;
    }

    if (sub_s == "connect") {
        if (!require_adb()) return 3;
        const ProcessResult conn = run_capture(adb_bin, adb::connect_args(port), 8000);
        if (!conn.started) {
            std::printf("[error] could not run adb: %s\n", conn.error.c_str());
            return 3;
        }
        const adb::Outcome co = adb::parse_connect(conn.exit_code, conn.output, port);
        std::printf("%s\n", co.ok ? "connected" : co.message_en.c_str());
        return co.ok ? 0 : 4;
    }

    std::printf("[error] unknown apk subcommand: %s\n", sub_s.c_str());
    return 2;
}

// ---------------------------------------------------------------------------
// Quick Boot over QMP: pause -> savevm -> cont on exit, loadvm on start.
// The CLI talks to the same QMP socket the UI does, so `eum quickboot save`
// works on a VM the UI left running.
// ---------------------------------------------------------------------------
int cmd_quickboot(int argc, char** argv) {
    const std::string sub = argc >= 3 ? argv[2] : "";
    if (sub != "save" && sub != "status" && sub != "drop") {
        std::puts("usage:\n"
                  "  eum quickboot save   [--port N] [--tag T] [--session-ms N] [--min-session-ms N]"
                  " [--json]\n"
                  "  eum quickboot status [--port N] [--tag T] [--json]\n"
                  "  eum quickboot drop   [--port N] [--tag T] [--json]");
        return 2;
    }

    int port = 40000;  // instance 0: qmp_port = base
    std::string tag = "quickboot";
    long long session_ms = -1;
    long long min_session_ms = 30000;
    bool as_json = false;

    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--port" && i + 1 < argc) port = std::atoi(argv[++i]);
        else if (a == "--tag" && i + 1 < argc) tag = argv[++i];
        else if (a == "--session-ms" && i + 1 < argc) session_ms = std::atoll(argv[++i]);
        else if (a == "--min-session-ms" && i + 1 < argc) min_session_ms = std::atoll(argv[++i]);
        else if (a == "--json") as_json = true;
        else {
            std::printf("[error] unknown option %s\n", a.c_str());
            return 2;
        }
    }
    if (sub == "save" && session_ms < 0) {
        std::puts("[error] --session-ms is required for `quickboot save`: it is how long the guest\n"
                  "        has been running, and a too-short session is not worth a snapshot.");
        return 2;
    }

    TcpQmpTransport transport("127.0.0.1", port);
    std::string err;
    if (!transport.open(&err)) {
        std::printf("[error] cannot reach QMP on 127.0.0.1:%d: %s\n", port, err.c_str());
        std::printf("        is the VM running, and is %d its qmp_port?\n", port);
        return 4;
    }
    QmpClient client(transport);
    if (!client.handshake(&err)) {
        std::printf("[error] QMP handshake failed: %s\n", err.c_str());
        transport.close();
        return 4;
    }

    quickboot::Policy policy;
    policy.tag = tag;
    policy.min_session_ms = min_session_ms;
    auto backend = quickboot::make_qmp_backend(client);

    if (sub == "save") {
        const auto report = quickboot::save(*backend, session_ms, policy);
        if (as_json) {
            json::Value root = json::Value::object();
            root["ok"] = json::Value(report.result == quickboot::Result::Saved);
            root["code"] = json::Value(report.code);
            root["tag"] = json::Value(tag);
            root["duration_ms"] = json::Value(static_cast<double>(report.duration_ms));
            root["detail"] = json::Value(adb::trim(report.detail));
            std::printf("%s\n", json::dump(root, true).c_str());
        } else if (report.result == quickboot::Result::Saved) {
            std::printf("ok: snapshot '%s' saved in %lld ms\n", tag.c_str(), report.duration_ms);
        } else {
            std::printf("[skip] %s\n        (%s)\n", report.message_en.c_str(),
                        adb::trim(report.detail).c_str());
        }
        client.quit();
        transport.close();
        return report.result == quickboot::Result::Failed ? 5 : 0;
    }

    if (sub == "drop") {
        const auto report = quickboot::drop(*backend, policy);
        std::printf("%s\n", report.result == quickboot::Result::Saved ? "ok: snapshot deleted"
                                                                      : report.message_en.c_str());
        client.quit();
        transport.close();
        return report.result == quickboot::Result::Saved ? 0 : 5;
    }

    // status
    std::string output;
    if (!backend->hmp(quickboot::info_snapshots_hmp(), &output, &err)) {
        std::printf("[error] info snapshots failed: %s\n", err.c_str());
        client.quit();
        transport.close();
        return 5;
    }
    const auto tags = quickboot::parse_snapshot_tags(output);
    const bool present = quickboot::has_tag(output, tag);
    if (as_json) {
        json::Value root = json::Value::object();
        root["port"] = json::Value(static_cast<double>(port));
        root["tag"] = json::Value(tag);
        root["present"] = json::Value(present);
        json::Value list = json::Value::array();
        for (const auto& t : tags) list.push(json::Value(t));
        root["snapshots"] = list;
        std::printf("%s\n", json::dump(root, true).c_str());
    } else {
        std::printf("snapshots on the VM: %zu\n", tags.size());
        for (const auto& t : tags) std::printf("  %s%s\n", t.c_str(), t == tag ? "  <- quickboot" : "");
        std::printf("quickboot: %s\n", present ? "ready" : "not saved yet");
    }
    client.quit();
    transport.close();
    return present ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    if (cmd == "doctor") return cmd_doctor(argc, argv);
    if (cmd == "plan") return cmd_plan(argc, argv);
    if (cmd == "keymap") return cmd_keymap(argc, argv);
    if (cmd == "bench") return cmd_bench(argc, argv);
    if (cmd == "abi") return cmd_abi(argc, argv);
    if (cmd == "lat") return cmd_lat(argc, argv);
    if (cmd == "apk") return cmd_apk(argc, argv);
    if (cmd == "quickboot") return cmd_quickboot(argc, argv);
    if (cmd == "version") {
        std::printf("eum %s\n", kVersion);
        return 0;
    }
    return usage();
}
