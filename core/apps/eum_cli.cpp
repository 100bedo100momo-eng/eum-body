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
#include "eum/ring.hpp"
#include "eum/vmm.hpp"

#include <cstdlib>

namespace {

using namespace eum;

constexpr const char* kVersion = "0.3.0";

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
        "  apk    install <file.apk> [--port N] [--adb PATH] [--dry-run] [--json]\n"
        "                                   push an APK into the running VM over adb\n"
        "  apk    list [--port N] [--adb PATH]   list installed 3rd-party packages\n"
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
int cmd_apk(int argc, char** argv) {
    const char* sub = argc >= 3 ? argv[2] : nullptr;
    if (sub == nullptr) {
        std::puts("usage:\n"
                  "  eum apk install <file.apk> [--port N] [--serial S] [--adb PATH] [--no-grant]\n"
                  "                             [--dry-run] [--json]\n"
                  "  eum apk list [--port N] [--serial S] [--adb PATH]\n"
                  "  eum apk connect [--port N] [--adb PATH]");
        return 2;
    }

    std::string apk;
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
        else if (!a.empty() && a[0] == '-') {
            std::printf("[error] unknown option %s\n", a.c_str());
            return 2;
        } else {
            apk = a;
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
        if (apk.empty()) {
            std::puts("[error] apk install needs a file: eum apk install game.apk");
            return 2;
        }
        if (!adb::is_apk_path(apk)) {
            std::printf("[error] %s does not look like an APK (.apk expected)\n", apk.c_str());
            return 2;
        }
        if (!require_adb()) return 3;

        if (dry_run) {
            const auto c = adb::connect_args(port);
            const auto i2 = adb::install_args(target, apk, grant);
            std::printf("adb = %s\n", adb_bin.c_str());
            std::printf("%s", adb_bin.c_str());
            for (const auto& a : c) std::printf(" %s", a.c_str());
            std::printf("\n%s", adb_bin.c_str());
            for (const auto& a : i2) std::printf(" %s", a.c_str());
            std::printf("\n");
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

        std::puts("[2/3] installing");
        const ProcessResult inst = run_capture(adb_bin, adb::install_args(target, apk, grant), 180000);
        if (!inst.started) {
            std::printf("[error] could not run adb: %s\n", inst.error.c_str());
            return 3;
        }
        const adb::Outcome io = adb::parse_install(inst.exit_code, inst.output);
        if (!io.ok) {
            std::printf("[error] %s\n        %s\n        code=%s\n", io.message_en.c_str(),
                        io.detail.c_str(), io.code.c_str());
            return 5;
        }

        std::puts("[3/3] installed");
        if (as_json) {
            json::Value root = json::Value::object();
            root["ok"] = json::Value(true);
            root["apk"] = json::Value(apk);
            root["serial"] = json::Value(target);
            root["adb"] = json::Value(adb_bin);
            root["detail"] = json::Value(io.detail);
            std::printf("%s\n", json::dump(root, true).c_str());
        } else {
            std::printf("ok: %s -> %s\n", adb::file_name(apk).c_str(), target.c_str());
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
    if (cmd == "version") {
        std::printf("eum %s\n", kVersion);
        return 0;
    }
    return usage();
}
