// EUM Emulator - native Win32 front-end.
//
// Why not Qt here: the shipped .exe must start in milliseconds, run on a clean
// Windows install with no runtime deployment, and stay small. This UI is GDI +
// the same eum-core the CLI and the tests use, so there is exactly one source
// of truth for diagnostics, presets, profiles and the QEMU plan.
//
// SPDX-License-Identifier: Apache-2.0
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "eum/adb.hpp"
#include "eum/config.hpp"
#include "eum/diagnostics.hpp"
#include "eum/input.hpp"
#include "eum/inputpipe.hpp"
#include "eum/keymap.hpp"
#include "eum/process.hpp"
#include "eum/qmp.hpp"
#include "eum/quickboot.hpp"
#include "eum/vmm.hpp"
#include "eum/win.hpp"

using namespace eum;

namespace {

// ---------------------------------------------------------------- palette
constexpr COLORREF kBg = RGB(1, 4, 9);
constexpr COLORREF kPanel = RGB(13, 17, 23);
constexpr COLORREF kPanelAlt = RGB(22, 27, 34);
constexpr COLORREF kBorder = RGB(48, 54, 61);
constexpr COLORREF kText = RGB(240, 246, 252);
constexpr COLORREF kMuted = RGB(139, 148, 158);
constexpr COLORREF kGreen = RGB(63, 185, 80);
constexpr COLORREF kRed = RGB(248, 81, 73);
constexpr COLORREF kAmber = RGB(240, 180, 41);
constexpr COLORREF kBlue = RGB(59, 130, 246);
constexpr COLORREF kCombat = RGB(127, 29, 29);

constexpr int kVersionMajor = 0, kVersionMinor = 4, kVersionPatch = 0;

enum Page { kPlay = 0, kApps, kKeymap, kSettings, kDiagnostics, kAbout, kPageCount };

// Posted by the APK installer worker thread when it is done.
constexpr UINT kMsgApkDone = WM_APP + 7;
// Posted by the Quick Boot worker when the snapshot restore finished.
constexpr UINT kMsgQuickBoot = WM_APP + 8;

// Hit ids. Binding/sensitivity/check ids are offset ranges so one integer is
// enough to route any click.
enum HitId {
    kNone = 0,
    kNav = 100,          // + page
    kLang = 200,
    kPresetLow = 300, kPresetBalanced = 301, kPresetHigh = 302,
    kStart = 310, kStop = 311,
    kSaveProfile = 320, kResetProfile = 321, kOpenProfiles = 322,
    kAdvanced = 330, kCoresDown = 331, kCoresUp = 332, kRamDown = 333, kRamUp = 334,
    kGfxCycle = 335, kFpsCycle = 336, kVsync = 337, kQuickBoot = 338, kOpenImages = 339,
    kApkPick = 360, kApkInstall = 361, kApkRefresh = 362,
    kRerun = 350,
    kCopyFix = 400,      // + index
    kBinding = 500,      // + index
    kSensDown = 600,     // + index
    kSensUp = 700,       // + index
    kQuit = 900
};

struct Hit {
    RECT r{};
    int id = kNone;
};

struct Ui {
    HWND hwnd = nullptr;
    UINT dpi = 96;

    HostFacts facts{};
    VmConfig cfg{};
    Profile profile{};
    Report report{};
    QemuPlan plan{};
    win::LaunchResult vm{};

    InputRing ring;
    std::unique_ptr<win::RawInputSource> rawin;
    TouchScheduler scheduler{10};
    SensitivityModel look{};

    int page = kPlay;
    bool arabic = true;
    bool advanced = false;
    bool firstRunNotice = false;

    int dragBinding = -1;
    POINT dragGrab{0, 0};
    bool dragging = false;
    RECT canvas{};
    int scroll = 0;
    DWORD vmStartTick = 0;

    HFONT fTitle{}, fHead{}, fUi{}, fSmall{}, fMono{};
    std::wstring toast;
    DWORD toastUntil = 0;

    std::vector<Hit> hits;

    // ---- APK installer ----------------------------------------------------
    // The selected file, the live stage and the log are shared with a worker
    // thread (adb can take a minute on a big APK), hence the mutex.
    // A bundle is base.apk + split_config.*.apk: keep the whole set, not one path.
    std::vector<std::wstring> apkFiles;
    std::wstring apkPath;   // first file, for the drop-zone label
    std::wstring apkStage;
    std::wstring apkResult;
    std::wstring apkDetail;
    std::vector<std::wstring> apkLog;
    std::string adbPath;
    std::atomic<bool> apkBusy{false};
    // Real progress: bytes handed to adb / total bytes of the selected set.
    std::atomic<int> apkPercent{0};
    std::wstring apkBar;                              // "1.2 MiB / 2.6 MiB - pushing base.apk"
    std::vector<std::wstring> apkSkipped;             // ARM splits refused before pushing
    std::mutex apkMx;
    std::thread installThread;

    // ---- Quick Boot -------------------------------------------------------
    std::wstring quickbootLine;      // last save/restore outcome, shown on Play
    std::atomic<bool> quickbootBusy{false};
    bool quickbootDone = false;
    std::thread quickbootThread;

    // ---- eum-input pump ---------------------------------------------------
    // Drains the input ring into the QEMU chardev pipe. Stops with pumpStop.
    std::atomic<bool> pumpStop{false};
    std::thread pumpThread;
    bool pumpConnected = false;

    int S(int v) const { return MulDiv(v, static_cast<int>(dpi == 0 ? 96 : dpi), 96); }
    const wchar_t* t(const wchar_t* en, const wchar_t* ar) const { return arabic ? ar : en; }

    void addHit(const RECT& r, int id) { hits.push_back(Hit{r, id}); }
    void notify(const std::wstring& msg) {
        toast = msg;
        toastUntil = GetTickCount() + 4000;
    }
};

// ---------------------------------------------------------------- utilities
std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(static_cast<std::size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    return out;
}

std::string narrow(const std::wstring& s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0,
                                      nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n, nullptr,
                        nullptr);
    return out;
}

void fillRect(HDC dc, const RECT& r, COLORREF color) {
    HBRUSH b = CreateSolidBrush(color);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

void strokeRect(HDC dc, const RECT& r, COLORREF color) {
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, r.left, r.top, r.right, r.bottom);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

void roundPanel(HDC dc, const RECT& r, COLORREF fill, COLORREF border) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, b);
    HGDIOBJ op = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, 10, 10);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(pen);
}

void drawText(HDC dc, RECT r, const std::wstring& s, COLORREF color, HFONT font, UINT flags) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    HGDIOBJ old = SelectObject(dc, font);
    DrawTextW(dc, s.c_str(), static_cast<int>(s.size()), &r, flags);
    SelectObject(dc, old);
}

RECT inset(const RECT& r, int d) { return RECT{r.left + d, r.top + d, r.right - d, r.bottom - d}; }
int width(const RECT& r) { return r.right - r.left; }
int height(const RECT& r) { return r.bottom - r.top; }
bool inside(const RECT& r, POINT p) { return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom; }

void button(Ui& ui, HDC dc, RECT r, const std::wstring& label, bool primary, bool enabled = true,
            int id = kNone) {
    const COLORREF bg = !enabled ? RGB(22, 27, 34) : (primary ? RGB(35, 134, 54) : kPanelAlt);
    const COLORREF fg = !enabled ? kMuted : kText;
    roundPanel(dc, r, bg, primary ? RGB(46, 160, 67) : kBorder);
    drawText(dc, r, label, fg, ui.fUi, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (id != kNone) ui.addHit(r, id);
}

// ---------------------------------------------------------------- state
// Defined with the APK page further down; start_vm uses it to remember where
// adb lives while a VM is up.
std::string resolve_adb(Ui& ui);

void refresh_derived(Ui& ui) {
    ui.report = run_diagnostics(ui.facts, ui.cfg);
    refresh_snapshot_state(ui.cfg);
    ui.plan = build_plan(ui.cfg, ui.facts);
    ui.look.apply(ui.profile);
}

void apply_preset(Ui& ui, Preset p) {
    ui.cfg = make_config(ui.facts, p);
    ui.cfg.overlay_dir = win::local_app_data() + "\\instances";
    ui.cfg.shared_dir = win::local_app_data() + "\\shared";
    ui.cfg.image_base = win::local_app_data() + "\\images\\system.qcow2";
    refresh_derived(ui);
    ui.notify(ui.t(L"Preset applied", L"تم تطبيق الإعداد"));
}

std::wstring joined(const std::vector<std::string>& items, const wchar_t* sep) {
    std::wstring out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i != 0) out += sep;
        out += wide(items[i]);
    }
    return out;
}

std::wstring joined_wide(const std::vector<std::wstring>& items, const wchar_t* sep) {
    std::wstring out;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i != 0) out += sep;
        out += items[i];
    }
    return out;
}

std::wstring human_bytes_w(long long bytes) {
    wchar_t buf[64];
    if (bytes >= (1024LL * 1024 * 1024)) {
        swprintf(buf, 64, L"%.2f GiB", static_cast<double>(bytes) / (1024.0 * 1024 * 1024));
    } else if (bytes >= (1024LL * 1024)) {
        swprintf(buf, 64, L"%.1f MiB", static_cast<double>(bytes) / (1024.0 * 1024));
    } else if (bytes >= 1024) {
        swprintf(buf, 64, L"%.0f KiB", static_cast<double>(bytes) / 1024.0);
    } else {
        swprintf(buf, 64, L"%lld B", bytes);
    }
    return buf;
}

// Opens the QMP socket of the running VM. QEMU publishes it as soon as it
// starts (server,nowait), so a short retry loop is enough and never hangs.
bool open_qmp(int port, TcpQmpTransport& transport, std::unique_ptr<QmpClient>& client,
              std::string* error) {
    if (port <= 0) {
        if (error) *error = "no qmp port in the plan";
        return false;
    }
    std::string err;
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (transport.open(&err)) break;
        if (attempt == 49) {
            if (error) *error = err;
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    client = std::make_unique<QmpClient>(transport);
    client->set_timeout_ms(60000);  // savevm writes the whole guest RAM first
    if (!client->handshake(&err)) {
        if (error) *error = err;
        transport.close();
        client.reset();
        return false;
    }
    return true;
}

// Quick Boot, exit half: pause -> savevm quickboot -> cont, then record the
// configuration hash so the next start knows the snapshot belongs to this VM.
// Runs on the UI thread while the VM is still alive; a 2 GiB guest saves in a
// couple of seconds on an SSD and the wait cursor covers it.
quickboot::SaveReport quickboot_save_on_exit(Ui& ui, long long session_ms) {
    quickboot::SaveReport report;
    TcpQmpTransport transport("127.0.0.1", ui.plan.qmp_port);
    std::unique_ptr<QmpClient> client;
    std::string err;
    if (!open_qmp(ui.plan.qmp_port, transport, client, &err)) {
        report.result = quickboot::Result::Failed;
        report.code = "no-qmp";
        report.message_en = "QMP was unreachable: no snapshot was written.";
        report.message_ar = "QMP مش متاح: مفيش snapshot اتكتب.";
        report.detail = err;
        return report;
    }
    quickboot::Policy policy;
    policy.tag = "quickboot";
    auto backend = quickboot::make_qmp_backend(*client);
    report = quickboot::save(*backend, session_ms, policy);
    if (report.result == quickboot::Result::Saved) {
        write_snapshot_meta(ui.cfg);  // only after savevm really succeeded
    }
    client->quit();
    transport.close();
    return report;
}

// Quick Boot, start half: verify the tag over QMP, then stop -> loadvm -> cont
// and measure how long the restore took. If anything is off the guest simply
// keeps its cold boot; it never fails to start because of a stale snapshot.
void quickboot_restore_on_start(Ui& ui) {
    if (!ui.cfg.quickboot) return;
    const int port = ui.plan.qmp_port;
    const bool expected = ui.cfg.snapshot_available;
    if (port <= 0) return;

    if (ui.quickbootThread.joinable()) ui.quickbootThread.join();
    ui.quickbootBusy.store(true);
    ui.quickbootThread = std::thread([&ui, port, expected]() {
        TcpQmpTransport transport("127.0.0.1", port);
        std::unique_ptr<QmpClient> client;
        std::string err;
        std::wstring line;
        bool ok = false;

        if (!open_qmp(port, transport, client, &err)) {
            line = ui.t(L"Quick Boot: QMP did not answer, this is a cold boot.",
                        L"الإقلاع السريع: QMP مردّش، ده إقلاع بارد.");
        } else {
            quickboot::Policy policy;
            policy.tag = "quickboot";
            auto backend = quickboot::make_qmp_backend(*client);

            std::string info;
            const bool have_info = backend->hmp(quickboot::info_snapshots_hmp(), &info, &err);
            const bool present = have_info && quickboot::has_tag(info, policy.tag);
            const bool restore = expected && present;

            if (restore) {
                const long long t0 = quickboot::now_ms();
                std::string pause_err, load_out, cont_err;
                bool loaded = backend->pause(&pause_err);
                if (loaded) loaded = backend->hmp("loadvm " + policy.tag, &load_out, &err);
                const bool bad = loaded && quickboot::hmp_looks_failed(load_out);
                if (bad) loaded = false;
                std::string ignored;
                backend->resume(&ignored);  // resumed either way: never a frozen guest
                const long long ms = quickboot::now_ms() - t0;

                if (loaded) {
                    const auto report = quickboot::restore_report(ms, policy, true);
                    line = wide(ui.arabic ? report.message_ar : report.message_en);
                    ok = true;
                } else {
                    line = ui.t(L"Quick Boot: the snapshot could not be loaded, the guest kept "
                                L"booting from scratch.",
                                L"الإقلاع السريع: الـ snapshot ماتحمّلش، الضيف كمّل إقلاع عادي.");
                    line += L"  (";
                    line += wide(adb::trim(load_out.empty() ? err : load_out));
                    line += L")";
                }
            } else {
                const auto report = quickboot::restore_report(-1, policy, false);
                line = wide(ui.arabic ? report.message_ar : report.message_en);
                ok = true;
            }
            client->quit();
            transport.close();
        }

        {
            std::lock_guard<std::mutex> lock(ui.apkMx);
            ui.quickbootLine = line;
        }
        ui.quickbootBusy.store(false);
        if (ok) PostMessageW(ui.hwnd, kMsgQuickBoot, 0, 0);
        ui.quickbootDone = true;
    });
}

void start_vm(Ui& ui) {
    if (win::process_alive(ui.vm)) return;
    if (!ui.report.ready) {
        MessageBoxW(ui.hwnd, ui.t(L"Fix the blocking issues in Diagnostics first.",
                                  L"صلّح المشاكل المانعة في صفحة التشخيص الأول."),
                    L"EUM", MB_OK | MB_ICONWARNING);
        ui.page = kDiagnostics;
        return;
    }
    std::string qemu;
    if (!win::qemu_available(&qemu)) {
        MessageBoxW(ui.hwnd,
                    ui.t(L"qemu-system-x86_64.exe was not found next to EUM.\n\n"
                         "The full package ships it in the qemu\\ folder. Without it the UI can "
                         "still configure and validate everything, but it cannot boot a VM.",
                         L"ملف qemu-system-x86_64.exe مش موجود جنب البرنامج.\n\n"
                         "الحزمة الكاملة بتحطه في مجلد qemu\\. من غيره الواجهة تشتغل وتظبط "
                         "كل حاجة، لكن مش هتقدر تقلع VM."),
                    L"EUM", MB_OK | MB_ICONINFORMATION);
        return;
    }
    refresh_snapshot_state(ui.cfg);
    ui.plan = build_plan(ui.cfg, ui.facts);
    ui.vm = win::launch_vm(ui.plan, win::app_dir());
    if (!ui.vm.ok) {
        MessageBoxW(ui.hwnd, wide(ui.vm.error).c_str(), L"EUM", MB_OK | MB_ICONERROR);
        return;
    }
    if (ui.rawin != nullptr && !ui.rawin->running()) ui.rawin->start();
    resolve_adb(ui);

    // Feed the eum-input chardev. The QEMU side creates the pipe during its own
    // init, so the first connect attempts may legitimately fail for a few ms.
    if (!ui.plan.input_pipe.empty()) {
        ui.pumpStop.store(false);
        if (ui.pumpThread.joinable()) ui.pumpThread.join();
        ui.pumpThread = std::thread([&ui]() {
            win::InputPipe pipe;
            if (!pipe.connect(ui.plan.input_pipe, 5000)) {
                ui.pumpConnected = false;
                return;
            }
            ui.pumpConnected = true;
            while (!ui.pumpStop.load()) {
                InputPacket packet{};
                if (!ui.ring.pop(packet)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    ui.pumpConnected = pipe.connected();
                    continue;
                }
                if (!pipe.write(packet)) break;  // VM went away
            }
            ui.pumpConnected = false;
            pipe.close();
        });
    }

    ui.vmStartTick = GetTickCount();
    ui.quickbootDone = false;
    SetTimer(ui.hwnd, 1, 250, nullptr);
    quickboot_restore_on_start(ui);  // measures the resume when a snapshot exists
    ui.notify(ui.t(L"VM started", L"تم تشغيل الـ VM"));
}

void stop_vm(Ui& ui) {
    if (!win::process_alive(ui.vm)) {
        ui.notify(ui.t(L"No VM running", L"مفيش VM شغال"));
        return;
    }

    // Wait for the restore probe first: it owns the QMP socket briefly.
    if (ui.quickbootThread.joinable()) ui.quickbootThread.join();

    const long long session_ms =
        ui.vmStartTick != 0 ? static_cast<long long>(GetTickCount() - ui.vmStartTick) : 0;

    quickboot::SaveReport report;
    bool saved = false;
    if (ui.cfg.quickboot) {
        HCURSOR old_cursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        report = quickboot_save_on_exit(ui, session_ms);
        saved = report.result == quickboot::Result::Saved;
        SetCursor(old_cursor == nullptr ? LoadCursorW(nullptr, IDC_ARROW) : old_cursor);
    } else {
        report.result = quickboot::Result::Disabled;
        report.message_en = "Quick Boot is off: shutting down without a snapshot.";
        report.message_ar = "الإقلاع السريع مقفول: بنقفل من غير snapshot.";
    }

    win::stop_vm(ui.vm);
    ui.pumpStop.store(true);
    if (ui.pumpThread.joinable()) ui.pumpThread.join();
    ui.pumpConnected = false;
    ui.vmStartTick = 0;
    KillTimer(ui.hwnd, 1);
    if (ui.rawin != nullptr) ui.rawin->set_look_enabled(false);

    {
        std::lock_guard<std::mutex> lock(ui.apkMx);
        ui.quickbootLine = wide(ui.arabic ? report.message_ar : report.message_en);
    }
    refresh_derived(ui);

    if (saved) {
        ui.notify(ui.t(L"VM stopped, snapshot saved (next start resumes in seconds)",
                       L"تم إيقاف الـ VM وحفظ الـ snapshot (التشغيل الجاي بيكمل في ثواني)"));
    } else if (report.result == quickboot::Result::TooShort) {
        ui.notify(ui.t(L"VM stopped (no snapshot: the session was too short)",
                       L"تم إيقاف الـ VM (بدون snapshot: الجلسة كانت قصيرة)"));
    } else if (report.result == quickboot::Result::Disabled) {
        ui.notify(ui.t(L"VM stopped", L"تم إيقاف الـ VM"));
    } else {
        ui.notify(ui.t(L"VM stopped, but the snapshot failed - see the line on this page",
                      L"تم إيقاف الـ VM، لكن حفظ الـ snapshot فشل - شوف السطر في الصفحة دي"));
    }
}

// ---------------------------------------------------------------- painting
void drawHeader(Ui& ui, HDC dc, const RECT& client) {
    RECT head{0, 0, client.right, ui.S(56)};
    fillRect(dc, head, kPanel);
    RECT line{0, head.bottom - 1, client.right, head.bottom};
    fillRect(dc, line, kBorder);

    const int pad = ui.S(14);
    RECT title{pad, head.top, pad + ui.S(120), head.bottom};
    drawText(dc, title, L"EUM", kText, ui.fTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    RECT status{pad + ui.S(74), head.top, client.right - ui.S(210), head.bottom};
    drawText(dc, status, wide(ui.report.ready ? "Ready" : "Action required"),
             ui.report.ready ? kGreen : kRed, ui.fSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    RECT score{client.right - ui.S(200), head.top, client.right - ui.S(120), head.bottom};
    wchar_t buf[32];
    swprintf(buf, 32, L"%d/100", ui.report.score);
    drawText(dc, score, buf, kMuted, ui.fSmall, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    RECT lang{client.right - ui.S(108), ui.S(12), client.right - ui.S(14), ui.S(44)};
    button(ui, dc, lang, ui.arabic ? L"EN" : L"ع", false, true, kLang);
}

void drawSidebar(Ui& ui, HDC dc, const RECT& client) {
    const int w = ui.S(210);
    RECT side = ui.arabic ? RECT{client.right - w, ui.S(56), client.right, client.bottom}
                          : RECT{0, ui.S(56), w, client.bottom};
    fillRect(dc, side, kPanel);

    const wchar_t* labels[kPageCount] = {
        ui.t(L"Play", L"تشغيل"),
        ui.t(L"Apps / APK", L"التطبيقات و APK"),
        ui.t(L"Key mapping", L"تخصيص الأزرار"),
        ui.t(L"Settings", L"الإعدادات"),
        ui.t(L"Diagnostics", L"التشخيص"),
        ui.t(L"About", L"حول"),
    };

    RECT item = side;
    item.top += ui.S(12);
    for (int i = 0; i < kPageCount; ++i) {
        item.bottom = item.top + ui.S(38);
        RECT r = inset(item, ui.S(8));
        if (i == ui.page) roundPanel(dc, r, RGB(23, 46, 34), RGB(35, 90, 55));
        drawText(dc, r, labels[i], i == ui.page ? kText : kMuted, ui.fUi,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | (ui.arabic ? DT_RTLREADING : 0u));
        ui.addHit(r, kNav + i);
        item.top = item.bottom + ui.S(4);
    }

    // Bottom status block.
    RECT foot{side.left + ui.S(14), client.bottom - ui.S(96), side.right - ui.S(14), client.bottom - ui.S(14)};
    wchar_t mem[96];
    swprintf(mem, 96, L"%llu MB",
             static_cast<unsigned long long>(estimate_total_mb(ui.cfg)));
    drawText(dc, foot, ui.t(L"Planned footprint", L"الذاكرة المتوقعة"), kMuted, ui.fSmall,
             DT_LEFT | DT_TOP | DT_SINGLELINE);
    RECT foot2 = foot;
    foot2.top += ui.S(16);
    drawText(dc, foot2, mem, kText, ui.fUi, DT_LEFT | DT_TOP | DT_SINGLELINE);
    RECT foot3 = foot;
    foot3.top += ui.S(38);
    drawText(dc, foot3, ui.t(L"No ads. No telemetry.", L"مفيش إعلانات. مفيش تليميتري."), kGreen,
             ui.fSmall, DT_LEFT | DT_TOP | DT_WORDBREAK);
}

RECT contentRect(Ui& ui, const RECT& client) {
    const int w = ui.S(210);
    RECT c = ui.arabic ? RECT{0, ui.S(56), client.right - w, client.bottom}
                       : RECT{w, ui.S(56), client.right, client.bottom};
    return inset(c, ui.S(18));
}

void drawPlay(Ui& ui, HDC dc, const RECT& area) {
    RECT r = area;
    RECT title{r.left, r.top, r.right, r.top + ui.S(34)};
    drawText(dc, title, ui.t(L"Ready to play", L"جاهز للعب"), kText, ui.fTitle,
             DT_LEFT | DT_TOP | DT_SINGLELINE);

    r.top += ui.S(44);
    const int bw = (width(r) - ui.S(24)) / 3;
    RECT b1{r.left, r.top, r.left + bw, r.top + ui.S(38)};
    RECT b2{b1.right + ui.S(12), r.top, b1.right + ui.S(12) + bw, r.top + ui.S(38)};
    RECT b3{b2.right + ui.S(12), r.top, b2.right + ui.S(12) + bw, r.top + ui.S(38)};
    button(ui, dc, b1, L"Low", ui.cfg.preset == Preset::Low, true, kPresetLow);
    button(ui, dc, b2, L"Balanced", ui.cfg.preset == Preset::Balanced, true, kPresetBalanced);
    button(ui, dc, b3, L"High", ui.cfg.preset == Preset::High, true, kPresetHigh);

    r.top = b1.bottom + ui.S(16);
    RECT summary{r.left, r.top, r.right, r.top + ui.S(150)};
    roundPanel(dc, summary, kPanel, kBorder);

    const int line_h = ui.S(20);
    int y = summary.top + ui.S(12);
    const int x = summary.left + ui.S(14);
    wchar_t buf[256];
    auto line = [&](const wchar_t* text) {
        RECT lr{x, y, summary.right - ui.S(14), y + line_h};
        drawText(dc, lr, text, RGB(201, 209, 217), ui.fMono, DT_LEFT | DT_TOP | DT_SINGLELINE);
        y += line_h;
    };
    swprintf(buf, 256, L"vCPU %d   RAM %d MB   %dx%d @ %d DPI", ui.cfg.cores, ui.cfg.ram_mb,
             ui.cfg.width, ui.cfg.height, ui.cfg.dpi);
    line(buf);
    swprintf(buf, 256, L"accel %s   gfx %s + %s   fps cap %d",
             wide(accel_key(ui.plan.accel)).c_str(),
             ui.cfg.display == DisplayBackend::Gfxstream ? L"gfxstream" : L"virgl",
             wide(gfx_api_key(ui.cfg.gfx_api)).c_str(), ui.cfg.fps_cap);
    line(buf);
    swprintf(buf, 256, L"boot %s   input path %lld us",
             ui.cfg.snapshot_available ? L"quickboot" : L"cold",
             static_cast<long long>(LatencyBudget{}.input_to_guest_us()));
    line(buf);
    swprintf(buf, 256, L"estimated %d FPS   footprint %llu MB", estimate_fps_ceiling(ui.cfg, ui.facts),
             static_cast<unsigned long long>(estimate_total_mb(ui.cfg)));
    line(buf);
    swprintf(buf, 256, L"rss %llu MB   input drops %llu",
             static_cast<unsigned long long>(win::process_rss_mb()),
             static_cast<unsigned long long>(ui.rawin ? ui.rawin->dropped() : 0));
    line(buf);

    r.top = summary.bottom + ui.S(16);
    RECT start{ r.left, r.top, r.left + (width(r) - ui.S(12)) / 2, r.top + ui.S(46) };
    RECT stop{ start.right + ui.S(12), r.top, r.right, r.top + ui.S(46) };
    const bool running = win::process_alive(ui.vm);
    button(ui, dc, start, ui.t(L"Quick start", L"تشغيل سريع"), true, !running && ui.report.ready, kStart);
    button(ui, dc, stop, ui.t(L"Stop", L"إيقاف"), false, running, kStop);

    // Legal / scope statement: decision C means no ARM translation and no
    // per-title endorsement. It is shown, not buried in a dialog.
    r.top = start.bottom + ui.S(18);
    RECT warn{r.left, r.top, r.right, r.bottom};
    roundPanel(dc, warn, RGB(26, 22, 12), RGB(120, 80, 20));
    RECT wt = inset(warn, ui.S(12));
    drawText(dc, wt,
             ui.t(L"Scope: native x86_64 Android games only. EUM ships no ARM translation, does not "
                  L"modify games, and offers no aim/recoil automation. Emulator detection policies of "
                  L"individual games still apply - bans are the publisher's decision, not ours.",
                  L"النطاق: ألعاب أندرويد x86_64 فقط. EUM مش بيوزّع ترجمة ARM، ومش بيعدّل أي لعبة، "
                  L"ومفيش أي أتمتة للتصويب أو الارتداد. سياسات كشف المحاكيات في كل لعبة لسه بتنطبق - "
                  L"قرار الحظر بيرجع لناشر اللعبة مش لينا."),
             kAmber, ui.fSmall,
             DT_LEFT | DT_TOP | DT_WORDBREAK | (ui.arabic ? DT_RTLREADING : 0u));
}

std::wstring validation_summary(Ui& ui, std::size_t total, std::size_t blocking);

void drawKeymap(Ui& ui, HDC dc, const RECT& area) {
    RECT left = area;
    const int panel_w = ui.S(300);
    const int gap = ui.S(16);
    left.right -= panel_w + gap;

    RECT canvas = left;
    canvas.bottom = std::min(left.bottom, left.top + ui.S(380));
    roundPanel(dc, canvas, RGB(17, 24, 32), kBorder);
    RECT inner = inset(canvas, ui.S(6));
    // Keep 16:9 inside the panel.
    const int max_h = height(inner);
    const int max_w = width(inner);
    int cw = max_w;
    int ch = cw * 9 / 16;
    if (ch > max_h) {
        ch = max_h;
        cw = ch * 16 / 9;
    }
    ui.canvas = RECT{inner.left + (max_w - cw) / 2, inner.top + (max_h - ch) / 2,
                     inner.left + (max_w - cw) / 2 + cw, inner.top + (max_h - ch) / 2 + ch};
    strokeRect(dc, ui.canvas, RGB(33, 38, 45));

    for (std::size_t i = 0; i < ui.profile.bindings.size(); ++i) {
        const Binding& b = ui.profile.bindings[i];
        RECT br{ui.canvas.left + static_cast<int>(b.rect.x * cw),
                ui.canvas.top + static_cast<int>(b.rect.y * ch),
                ui.canvas.left + static_cast<int>((b.rect.x + b.rect.w) * cw),
                ui.canvas.top + static_cast<int>((b.rect.y + b.rect.h) * ch)};
        if (width(br) < ui.S(18)) br.right = br.left + ui.S(18);
        if (height(br) < ui.S(18)) br.bottom = br.top + ui.S(18);
        const bool selected = static_cast<int>(i) == ui.dragBinding;
        roundPanel(dc, br, b.combat ? kCombat : RGB(30, 58, 95),
                   selected ? kAmber : (b.combat ? kRed : kBlue));
        drawText(dc, br, wide(b.label_en), kText, ui.fSmall,
                 DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_END_ELLIPSIS);
        ui.addHit(br, kBinding + static_cast<int>(i));
    }

    RECT hint{ui.canvas.left, ui.canvas.bottom + ui.S(8), ui.canvas.right, ui.canvas.bottom + ui.S(28)};
    drawText(dc, hint,
             ui.t(L"Drag a control to move it. Changes are validated on release.",
                  L"اسحب الزر لتغيير مكانه. التغيير بيتحقق منه عند الإفلات."),
             kMuted, ui.fSmall, DT_LEFT | DT_TOP | DT_SINGLELINE);

    // Validation summary
    const auto issues = validate(ui.profile);
    const std::size_t blocking = count_at_least(issues, Severity::Error);
    RECT v{ui.canvas.left, hint.bottom + ui.S(4), ui.canvas.right, hint.bottom + ui.S(24)};
    drawText(dc, v, validation_summary(ui, issues.size(), blocking), blocking ? kRed : kGreen,
             ui.fSmall, DT_LEFT | DT_TOP | DT_SINGLELINE);

    // Right panel: sensitivities per optic + profile actions
    RECT panel{area.right - panel_w, area.top, area.right, area.bottom};
    roundPanel(dc, panel, kPanel, kBorder);
    RECT pr = inset(panel, ui.S(12));

    RECT h{pr.left, pr.top, pr.right, pr.top + ui.S(22)};
    drawText(dc, h, ui.t(L"Sensitivity per optic", L"الحساسية لكل سكوب"), kText, ui.fHead,
             DT_LEFT | DT_TOP | DT_SINGLELINE);

    int y = h.bottom + ui.S(8);
    for (int i = 0; i < static_cast<int>(ScopeState::Count); ++i) {
        const auto s = static_cast<ScopeState>(i);
        RECT row{pr.left, y, pr.right, y + ui.S(30)};
        RECT name{row.left, row.top, row.left + ui.S(46), row.bottom};
        drawText(dc, name, wide(scope_key(s)), kMuted, ui.fSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

        RECT minus{row.right - ui.S(96), row.top + ui.S(3), row.right - ui.S(66), row.bottom - ui.S(3)};
        RECT plus{row.right - ui.S(30), row.top + ui.S(3), row.right, row.bottom - ui.S(3)};
        RECT value{minus.right, row.top, plus.left, row.bottom};
        button(ui, dc, minus, L"-", false, true, kSensDown + i);
        button(ui, dc, plus, L"+", false, true, kSensUp + i);
        wchar_t sb[64];
        swprintf(sb, 64, L"%.2f", ui.profile.sensitivity_for(s));
        drawText(dc, value, sb, kText, ui.fSmall, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        y += ui.S(34);
    }

    y += ui.S(8);
    RECT cm{pr.left, y, pr.right, y + ui.S(34)};
    wchar_t cmb[96];
    swprintf(cmb, 96, L"%.1f cm/360 @ hip", ui.look.cm_per_360(ScopeState::Hip));
    drawText(dc, cm, cmb, kMuted, ui.fSmall, DT_LEFT | DT_TOP | DT_SINGLELINE);

    RECT b1{pr.left, pr.bottom - ui.S(84), pr.right, pr.bottom - ui.S(46)};
    RECT b2{pr.left, pr.bottom - ui.S(40), pr.right, pr.bottom - ui.S(2)};
    button(ui, dc, b1, ui.t(L"Save profile", L"حفظ البروفايل"), true, true, kSaveProfile);
    button(ui, dc, b2, ui.t(L"Reset to default", L"رجوع للافتراضي"), false, true, kResetProfile);
}

std::wstring validation_summary(Ui& ui, std::size_t total, std::size_t blocking) {
    wchar_t buf[128];
    if (ui.arabic) {
        swprintf(buf, 128, L"%zu ملاحظة، %zu مانعة", total, blocking);
    } else {
        swprintf(buf, 128, L"%zu issue(s), %zu blocking", total, blocking);
    }
    return buf;
}

void drawSettings(Ui& ui, HDC dc, const RECT& area) {
    RECT title{area.left, area.top, area.right, area.top + ui.S(30)};
    drawText(dc, title, ui.t(L"Settings", L"الإعدادات"), kText, ui.fTitle,
             DT_LEFT | DT_TOP | DT_SINGLELINE);

    RECT r = area;
    r.top += ui.S(40);
    const int row_h = ui.S(34);

    auto row = [&](const wchar_t* label, const wchar_t* value, int id_prev, int id_next) {
        RECT rr{r.left, r.top, r.right, r.top + row_h};
        roundPanel(dc, rr, kPanel, kBorder);
        RECT lab = inset(rr, ui.S(8));
        lab.right = lab.left + ui.S(220);
        drawText(dc, lab, label, kMuted, ui.fUi, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT val = lab;
        val.left = lab.right;
        val.right = rr.right - ui.S(96);
        drawText(dc, val, value, kText, ui.fMono, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (id_prev != kNone) {
            RECT minus{rr.right - ui.S(92), rr.top + ui.S(4), rr.right - ui.S(50), rr.bottom - ui.S(4)};
            RECT plus{rr.right - ui.S(46), rr.top + ui.S(4), rr.right - ui.S(4), rr.bottom - ui.S(4)};
            button(ui, dc, minus, L"-", false, true, id_prev);
            button(ui, dc, plus, L"+", false, true, id_next);
        }
        r.top = rr.bottom + ui.S(8);
    };

    wchar_t buf[128];
    swprintf(buf, 128, L"%d", ui.cfg.cores);
    row(ui.t(L"vCPU cores", L"عدد الأنوية"), buf, kCoresDown, kCoresUp);
    swprintf(buf, 128, L"%d MB", ui.cfg.ram_mb);
    row(ui.t(L"Guest RAM", L"ذاكرة الـ guest"), buf, kRamDown, kRamUp);
    row(ui.t(L"Graphics API", L"واجهة الرسوم"), wide(gfx_api_key(ui.cfg.gfx_api)).c_str(), kGfxCycle, kNone);
    swprintf(buf, 128, L"%d", ui.cfg.fps_cap);
    row(ui.t(L"FPS cap", L"سقف الإطارات"), buf, kFpsCycle, kNone);
    {
        // The label is the truth on disk + what the last save/restore reported.
        wchar_t qb[128];
        if (!ui.cfg.quickboot) {
            swprintf(qb, 128, L"%s", ui.t(L"off", L"مقفول"));
        } else if (ui.quickbootBusy.load()) {
            swprintf(qb, 128, L"%s", ui.t(L"restoring...", L"بيرجّع الحالة..."));
        } else if (ui.cfg.snapshot_available) {
            swprintf(qb, 128, L"%s", ui.t(L"snapshot ready", L"snapshot جاهز"));
        } else {
            swprintf(qb, 128, L"%s", ui.t(L"cold boot", L"إقلاع بارد"));
        }
        row(ui.t(L"Quick Boot", L"الإقلاع السريع"), qb, kQuickBoot, kNone);
    }

    // Advanced-only rows
    if (ui.advanced) {
        row(ui.t(L"VSync", L"مزامنة عمودية"), ui.cfg.vsync ? L"on" : L"off", kVsync, kNone);
    }

    RECT adv{r.left, r.top + ui.S(4), r.left + ui.S(260), r.top + ui.S(40)};
    button(ui, dc, adv, ui.t(L"Advanced mode", L"الوضع المتقدم"), ui.advanced, true, kAdvanced);

    RECT open{adv.right + ui.S(12), adv.top, adv.right + ui.S(12) + ui.S(240), adv.bottom};
    button(ui, dc, open, ui.t(L"Open data folder", L"فتح مجلد البيانات"), false, true, kOpenImages);

    RECT note{r.left, open.bottom + ui.S(14), r.right, area.bottom};
    drawText(dc, note,
             ui.t(L"Changing vCPU, RAM or GPU invalidates the Quick Boot snapshot: EUM will cold "
                  L"boot once and re-create it on a clean exit.",
                  L"تغيير الأنوية أو الذاكرة أو واجهة الرسوم بيلغي الـ Quick Boot snapshot: "
                  L"EUM هيعمل إقلاع بارد مرة وبعدها يعيد إنشاءه عند الخروج النظيف."),
             kMuted, ui.fSmall,
             DT_LEFT | DT_TOP | DT_WORDBREAK | (ui.arabic ? DT_RTLREADING : 0u));

    std::wstring qb_line;
    {
        std::lock_guard<std::mutex> lock(ui.apkMx);
        qb_line = ui.quickbootLine;
    }
    if (!qb_line.empty()) {
        RECT qb_rect{r.left, note.top + ui.S(46), r.right, note.top + ui.S(72)};
        drawText(dc, qb_rect, qb_line, kAmber, ui.fSmall,
                 DT_LEFT | DT_TOP | DT_WORDBREAK | (ui.arabic ? DT_RTLREADING : 0u));
    }
}

void drawDiagnostics(Ui& ui, HDC dc, const RECT& area) {
    RECT title{area.left, area.top, area.right, area.top + ui.S(30)};
    drawText(dc, title, ui.t(L"Diagnostics", L"التشخيص"), kText, ui.fTitle,
             DT_LEFT | DT_TOP | DT_SINGLELINE);

    RECT rerun{area.right - ui.S(140), area.top, area.right, area.top + ui.S(32)};
    button(ui, dc, rerun, ui.t(L"Re-run", L"إعادة الفحص"), false, true, kRerun);

    RECT list{area.left, area.top + ui.S(42), area.right, area.bottom};
    int y = list.top - ui.scroll;
    for (std::size_t i = 0; i < ui.report.checks.size(); ++i) {
        const Check& c = ui.report.checks[i];
        const bool ok = c.ok;
        const int box_h = ui.S(c.detail.fix_en.empty() || ok ? 56 : 78);
        RECT row{list.left, y, list.right, y + box_h};
        if (row.bottom > list.top && row.top < list.bottom) {
            roundPanel(dc, row, kPanel, ok ? RGB(35, 134, 54) : RGB(139, 44, 44));
            RECT mark{row.left + ui.S(8), row.top + ui.S(8), row.left + ui.S(30), row.top + ui.S(30)};
            drawText(dc, mark, ok ? L"OK" : L"!!", ok ? kGreen : kRed, ui.fSmall,
                     DT_CENTER | DT_TOP | DT_SINGLELINE);
            RECT tt{row.left + ui.S(36), row.top + ui.S(6), row.right - ui.S(100), row.top + ui.S(26)};
            drawText(dc, tt, wide(ui.arabic ? c.title_ar : c.title_en), kText, ui.fUi,
                     DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
            RECT msg{tt.left, tt.bottom, row.right - ui.S(10), tt.bottom + ui.S(20)};
            drawText(dc, msg, wide(ui.arabic ? c.detail.message_ar : c.detail.message_en), kMuted,
                     ui.fSmall, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
            if (!ok && !c.detail.fix_en.empty()) {
                RECT fix{tt.left, msg.bottom, row.right - ui.S(96), msg.bottom + ui.S(22)};
                drawText(dc, fix, wide(ui.arabic ? c.detail.fix_ar : c.detail.fix_en), kAmber,
                         ui.fSmall, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
                RECT copy{row.right - ui.S(92), row.top + ui.S(8), row.right - ui.S(8), row.top + ui.S(34)};
                button(ui, dc, copy, ui.t(L"Copy", L"نسخ"), false, true,
                       kCopyFix + static_cast<int>(i));
            }
        }
        y = row.bottom + ui.S(8);
    }
    (void)list;
}

void drawAbout(Ui& ui, HDC dc, const RECT& area) {
    RECT title{area.left, area.top, area.right, area.top + ui.S(30)};
    wchar_t ver[96];
    swprintf(ver, 96, L"EUM %d.%d.%d", kVersionMajor, kVersionMinor, kVersionPatch);
    drawText(dc, title, ver, kText, ui.fTitle, DT_LEFT | DT_TOP | DT_SINGLELINE);

    RECT body{area.left, area.top + ui.S(44), area.right, area.bottom};
    drawText(dc, body,
             ui.t(L"Native Win32 front-end built on eum-core.\n\n"
                  L"QEMU is GPLv2 (source shipped with the installer). AOSP is Apache-2.0. "
                  L"gfxstream is Apache-2.0, ANGLE is BSD-3. See THIRD_PARTY_LICENSES.md.\n\n"
                  L"No cheating features exist in this program: no aimbot, no anti-recoil, no aim "
                  L"automation, no game file modification, no emulator-detection bypass.\n\n"
                  L"Decision C: EUM targets native x86_64 Android games and ships no ARM "
                  L"translation layer.",
                  L"واجهة Win32 أصلية فوق eum-core.\n\n"
                  L"QEMU برخصة GPLv2 (المصدر بيتوزّع مع الـ installer). AOSP برخصة Apache-2.0، "
                  L"gfxstream برخصة Apache-2.0، وANGLE برخصة BSD-3. التفاصيل في "
                  L"THIRD_PARTY_LICENSES.md.\n\n"
                  L"مفيش في البرنامج أي ميزة غش: مفيش Aimbot، مفيش Anti-recoil، مفيش أتمتة تصويب، "
                  L"مفيش تعديل ملفات ألعاب، ومفيش تحايل على كشف المحاكي.\n\n"
                  L"قرار (ج): EUM بيستهدف ألعاب أندرويد x86_64 الأصلية ومش بيوزّع طبقة ترجمة ARM."),
             RGB(201, 209, 217), ui.fUi,
             DT_LEFT | DT_TOP | DT_WORDBREAK | (ui.arabic ? DT_RTLREADING : 0u));
}

// ---------------------------------------------------------------- apps / APK
// Installing an APK is deliberately *not* magic: we run the same adb commands
// a user would, show the raw answer, and map the pm failure codes to a message
// that says what to do. No silent "failed", no fake progress bar.
void apk_set_status(Ui& ui, const std::wstring& stage, const std::wstring& message,
                    const std::wstring& detail) {
    std::lock_guard<std::mutex> lock(ui.apkMx);
    if (!stage.empty()) ui.apkStage = stage;
    if (!message.empty()) {
        ui.apkResult = message;
        ui.apkLog.push_back(message);
        if (ui.apkLog.size() > 60) ui.apkLog.erase(ui.apkLog.begin());
    }
    ui.apkDetail = detail;
}

std::string resolve_adb(Ui& ui) {
    std::string override_path;
    if (const char* env = std::getenv("EUM_ADB"); env != nullptr) override_path = env;
    const std::string found = find_adb(win::app_dir(), override_path);
    ui.adbPath = found;
    return found;
}

// Picking APKs: one file or a whole bundle (base.apk + split_config.*.apk).
// The picker returns "dir\0name1\0name2\0" for multi-selection.
void apk_pick_file(Ui& ui) {
    std::vector<wchar_t> buffer(64 * 1024, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = ui.hwnd;
    ofn.lpstrFilter = L"Android apps (*.apk)\0*.apk\0All files\0*.*\0";
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size() - 1);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    ofn.lpstrTitle = ui.t(L"Pick the APK, or base.apk plus its splits",
                          L"اختار ملف APK، أو base.apk مع ملفات الأجزاء");
    if (GetOpenFileNameW(&ofn) != TRUE) return;

    const wchar_t* cursor = buffer.data();
    const std::wstring first = cursor;
    cursor += first.size() + 1;

    std::vector<std::wstring> picked;
    if (*cursor == L'\0') {
        picked.push_back(first);
    } else {
        while (*cursor != L'\0') {
            std::wstring name = cursor;
            cursor += name.size() + 1;
            picked.push_back(first + L"\\" + name);
        }
    }

    ui.apkFiles = picked;
    ui.apkPath = picked.empty() ? std::wstring() : picked.front();
    {
        std::lock_guard<std::mutex> lock(ui.apkMx);
        ui.apkResult.clear();
        ui.apkDetail.clear();
        ui.apkStage.clear();
        ui.apkLog.clear();
        ui.apkBar.clear();
        ui.apkSkipped.clear();
    }
    ui.apkPercent.store(0);
}

void apk_start_install(Ui& ui) {
    if (ui.apkBusy.load()) return;

    if (ui.apkFiles.empty()) {
        apk_pick_file(ui);
        if (ui.apkFiles.empty()) return;
    }

    // Build the set from what is on disk, then filter it (ARM splits are never
    // pushed to an x86_64 guest: they would only make pm fail).
    std::vector<adb::ApkEntry> entries;
    for (const auto& wide_path : ui.apkFiles) {
        const std::string path = narrow(wide_path);
        if (!adb::is_apk_path(path)) {
            apk_set_status(ui, L"failed",
                           ui.t(L"That file is not an APK.", L"الملف ده مش APK."), wide(path));
            return;
        }
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(wide_path.c_str(), GetFileExInfoStandard, &fad) == 0) {
            apk_set_status(ui, L"failed",
                           ui.t(L"Cannot read that file.", L"مش قادرين نقرا الملف ده."), wide(path));
            return;
        }
        const long long size = (static_cast<long long>(fad.nFileSizeHigh) << 32) |
                               static_cast<long long>(fad.nFileSizeLow);
        entries.push_back({path, size});
    }

    adb::SplitSet set;
    std::string set_error;
    for (const auto& entry : entries) {
        if (!set.add(entry, &set_error)) {
            apk_set_status(ui, L"failed", wide(set_error), {});
            return;
        }
    }
    if (!set.valid(&set_error)) {
        apk_set_status(ui, L"failed", wide(set_error), {});
        return;
    }
    set.resolve();

    if (!win::process_alive(ui.vm)) {
        MessageBoxW(ui.hwnd,
                    ui.t(L"Start the VM first: the APK is installed through adb into the "
                         "running guest.",
                         L"شغّل الـ VM الأول: التسطيب بيتم عبر adb جوه الجهاز الشغال."),
                    L"EUM", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const std::string adb_bin = resolve_adb(ui);
    if (adb_bin.empty()) {
        MessageBoxW(ui.hwnd,
                    ui.t(L"adb.exe was not found.\n\nPut platform-tools\\adb.exe next to "
                         "eum_ui.exe (or inside platform-tools\\), or set EUM_ADB to its full "
                         "path. Install without adb is not supported: adb is the only path that "
                         "performs a real package-manager transaction.",
                         L"ملف adb.exe مش موجود.\n\nحط platform-tools\\adb.exe جنب eum_ui.exe "
                         "(أو جوه مجلد platform-tools\\)، أو اضبط EUM_ADB على المسار الكامل. "
                         "التسطيب من غير adb مش مدعوم: adb هو المسار الوحيد اللي بيعمل عملية "
                         "تسطيب حقيقية في مدير الحزم."),
                    L"EUM", MB_OK | MB_ICONWARNING);
        return;
    }

    const int port = ui.plan.adb_port != 0 ? ui.plan.adb_port : 40002;
    ui.apkBusy.store(true);
    ui.apkPercent.store(0);
    {
        std::lock_guard<std::mutex> lock(ui.apkMx);
        ui.apkSkipped.clear();
        for (const auto& name : set.skipped_names()) ui.apkSkipped.push_back(wide(name));
        ui.apkBar = L"0 / " + human_bytes_w(set.selected_bytes());
    }
    apk_set_status(ui, L"connecting",
                   ui.t(L"Connecting to the guest's adbd...", L"بنوصل لـ adbd بتاع الضيف..."),
                   wide(set.summary_en()));

    if (ui.installThread.joinable()) ui.installThread.join();
    ui.installThread = std::thread([&ui, adb_bin, entries, port]() {
        const std::string serial = adb::serial_for(port);

        const ProcessResult conn = run_capture(adb_bin, adb::connect_args(port), 8000);
        const adb::Outcome co =
            adb::parse_connect(conn.started ? conn.exit_code : -1, conn.output, port);
        if (!co.ok) {
            apk_set_status(ui, L"failed", wide(co.message_ar), wide(co.detail));
            ui.apkBusy.store(false);
            PostMessageW(ui.hwnd, kMsgApkDone, 0, 0);
            return;
        }

        apk_set_status(ui, L"installing",
                       ui.t(L"Installing in one pm session...",
                           L"بنثبّت في جلسة واحدة..."),
                       {});

        // Real progress: the bytes counted here are the bytes we write to adb's
        // stdin (whole APK set), not a timer.
        const adb::StreamFn runner = [&adb_bin](const std::vector<std::string>& args,
                                                const StreamOptions& options) {
            return run_capture_stream(adb_bin, args, options);
        };
        const auto report = adb::install_split(
            serial, entries, true, runner, [&ui](const adb::InstallStep& step) {
                const int pct = step.total > 0
                                    ? static_cast<int>((step.done * 100) / step.total)
                                    : 0;
                ui.apkPercent.store(pct);
                std::lock_guard<std::mutex> lock(ui.apkMx);
                ui.apkBar = human_bytes_w(step.done) + L" / " + human_bytes_w(step.total) +
                            L"  " + wide(ui.arabic ? step.label_ar : step.label_en);
            });

        if (!report.ok) {
            apk_set_status(ui, L"failed", wide(report.message_ar),
                           wide(adb::trim(report.detail)));
            ui.apkPercent.store(0);
            ui.apkBusy.store(false);
            PostMessageW(ui.hwnd, kMsgApkDone, 0, 0);
            return;
        }

        // Confirm with the package manager instead of trusting adb's word.
        apk_set_status(ui, L"verifying",
                       ui.t(L"Checking the package list...", L"بنتأكد من قائمة الحزم..."),
                       joined(report.written, L", "));
        const ProcessResult listed =
            run_capture(adb_bin, adb::list_packages_args(serial, true), 20000);
        const auto packages = adb::installed_packages(listed.output);

        std::wstring done = ui.t(L"Installed. Open it from inside Android.",
                                 L"اتسطّب. افتحه من جوه أندرويد.");
        if (report.written.size() > 1) {
            done = std::to_wstring(report.written.size()) +
                   ui.t(L" APKs installed in one session. Open the app from inside Android.",
                        L" ملف اتسطّبوا في جلسة واحدة. افتح التطبيق من جوه أندرويد.");
        }
        if (!packages.empty()) {
            done += L"  (";
            done += std::to_wstring(packages.size());
            done += ui.t(L" apps)", L" تطبيق)");
        }
        ui.apkPercent.store(100);
        apk_set_status(ui, L"done", done, {});
        ui.apkBusy.store(false);
        PostMessageW(ui.hwnd, kMsgApkDone, 0, 0);
    });
}

void drawApps(Ui& ui, HDC dc, const RECT& area) {
    RECT r = area;
    RECT title{r.left, r.top, r.right, r.top + ui.S(34)};
    drawText(dc, title, ui.t(L"Apps and APK install", L"التطبيقات وتسطيب APK"), kText, ui.fTitle,
             DT_LEFT | DT_TOP | DT_SINGLELINE | (ui.arabic ? DT_RTLREADING : 0u));
    r.top += ui.S(40);

    RECT hint{r.left, r.top, r.right, r.top + ui.S(20)};
    drawText(dc, hint,
             ui.t(L"Drag an .apk file onto this window, or pick one. It is installed through "
                  "adb into the running VM.",
                  L"اسحب ملف .apk على النافذة، أو اختار ملف. بيتسطّب عبر adb جوه الـ VM الشغالة."),
             kMuted, ui.fSmall, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    r.top += ui.S(28);

    // Drop zone / selected file.
    RECT drop{r.left, r.top, r.right, r.top + ui.S(96)};
    roundPanel(dc, drop, kPanelAlt, ui.apkFiles.empty() ? kBorder : RGB(35, 90, 55));
    RECT dropText = inset(drop, ui.S(14));
    if (ui.apkFiles.empty()) {
        drawText(dc, dropText,
                 ui.t(L"No file selected\nDrag an APK (or base.apk + its splits) here, "
                      L"or press \"Pick APK\"",
                      L"مفيش ملف مختار\nاسحب APK (أو base.apk مع الأجزاء) هنا، أو اضغط "
                      L"\"اختار APK\""),
                 kMuted, ui.fUi, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    } else {
        std::wstring label = std::to_wstring(ui.apkFiles.size()) +
                             ui.t(L" APK(s) selected:\n", L" ملف مختار:\n");
        for (std::size_t i = 0; i < ui.apkFiles.size() && i < 2; ++i) {
            if (i != 0) label += L"   +   ";
            label += wide(adb::file_name(narrow(ui.apkFiles[i])));
        }
        if (ui.apkFiles.size() > 2) label += L"   + ...";
        drawText(dc, dropText, label, kText, ui.fUi,
                 DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_END_ELLIPSIS);
    }
    r.top = drop.bottom + ui.S(12);

    const int bw = (width(r) - ui.S(24)) / 3;
    RECT b1{r.left, r.top, r.left + bw, r.top + ui.S(36)};
    RECT b2{b1.right + ui.S(12), r.top, b1.right + ui.S(12) + bw, r.top + ui.S(36)};
    RECT b3{b2.right + ui.S(12), r.top, b2.right + ui.S(12) + bw, r.top + ui.S(36)};
    button(ui, dc, b1, ui.t(L"Pick APK", L"اختار APK"), false, !ui.apkBusy.load(), kApkPick);
    button(ui, dc, b2, ui.t(L"Install", L"تثبيت"), true,
           !ui.apkBusy.load() && !ui.apkPath.empty(), kApkInstall);
    button(ui, dc, b3, ui.t(L"Refresh list", L"تحديث القائمة"), false, !ui.apkBusy.load(),
           kApkRefresh);
    r.top = b1.bottom + ui.S(14);

    // Live status.
    std::wstring stage, result, detail;
    std::vector<std::wstring> log;
    {
        std::lock_guard<std::mutex> lock(ui.apkMx);
        stage = ui.apkStage;
        result = ui.apkResult;
        detail = ui.apkDetail;
        log = ui.apkLog;
    }

    RECT status{r.left, r.top, r.right, r.top + ui.S(22)};
    std::wstring status_line;
    if (ui.apkBusy.load()) status_line = ui.t(L"Busy: ", L"جاري: ") + stage;
    else if (!result.empty()) status_line = result;
    else status_line = ui.t(L"Idle", L"مستني");
    const COLORREF status_color = ui.apkBusy.load()  ? kAmber
                                  : result.empty()   ? kMuted
                                  : (stage == L"failed" ? kRed : kGreen);
    drawText(dc, status, status_line, status_color, ui.fUi,
             DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | (ui.arabic ? DT_RTLREADING : 0u));
    r.top += ui.S(26);

    // Real progress: the bar is filled from bytes delivered to adb, and it only
    // appears once the installer actually started moving data.
    const int pct = ui.apkPercent.load();
    const bool show_bar = ui.apkBusy.load() || pct == 100;
    if (show_bar) {
        RECT bar_area{r.left, r.top, r.right, r.top + ui.S(18)};
        roundPanel(dc, bar_area, RGB(13, 17, 23), kBorder);
        const int inner_w = std::max(0, width(bar_area) - 2);
        const int filled = (inner_w * pct) / 100;
        if (filled > 0) {
            RECT fill{bar_area.left + 1, bar_area.top + 1, bar_area.left + 1 + filled,
                      bar_area.bottom - 1};
            fillRect(dc, fill, pct == 100 ? kGreen : kBlue);
        }
        wchar_t pct_text[16];
        swprintf(pct_text, 16, L"%d%%", pct);
        drawText(dc, bar_area, pct_text, kText, ui.fSmall,
                 DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        std::wstring bar_line;
        {
            std::lock_guard<std::mutex> lock(ui.apkMx);
            bar_line = ui.apkBar;
        }
        RECT bar_text{r.left, bar_area.bottom + ui.S(2), r.right, bar_area.bottom + ui.S(20)};
        drawText(dc, bar_text, bar_line, kMuted, ui.fSmall,
                 DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
        r.top = bar_text.bottom + ui.S(6);
    }

    // Splits refused before pushing (ARM-only parts of a bundle).
    {
        std::lock_guard<std::mutex> lock(ui.apkMx);
        if (!ui.apkSkipped.empty()) {
            RECT skip{r.left, r.top, r.right, r.top + ui.S(20)};
            drawText(dc, skip,
                     ui.t(L"Skipped ARM splits: ", L"أجزاء ARM اللي اتخطت: ") +
                         joined_wide(ui.apkSkipped, L", "),
                     kAmber, ui.fSmall,
                     DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
            r.top += ui.S(24);
        }
    }

    // Log tail (newest last, like a console).
    RECT logRect{r.left, r.top, r.right, area.bottom - ui.S(96)};
    roundPanel(dc, logRect, kBg, kBorder);
    RECT lr = inset(logRect, ui.S(10));
    const int line_h = ui.S(17);
    const int max_lines = std::max(1, height(lr) / line_h);
    const std::size_t first = log.size() > static_cast<std::size_t>(max_lines)
                                  ? log.size() - static_cast<std::size_t>(max_lines)
                                  : 0;
    for (std::size_t i = first; i < log.size(); ++i) {
        RECT line{lr.left, lr.top, lr.right, lr.top + line_h};
        drawText(dc, line, L"> " + log[i], kMuted, ui.fSmall,
                 DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
        lr.top += line_h;
    }
    if (log.empty()) {
        drawText(dc, lr, ui.t(L"Nothing installed yet in this session.",
                              L"لسه مفيش حاجة اتحاول تسطيبها في الجلسة دي."),
                 kMuted, ui.fSmall, DT_LEFT | DT_TOP | DT_SINGLELINE);
    }

    // Footer: where adb came from + the decision-C reminder.
    RECT foot{r.left, area.bottom - ui.S(84), r.right, area.bottom - ui.S(42)};
    const std::wstring adb_line =
        ui.adbPath.empty() ? ui.t(L"adb: not found (see About for the fix)",
                                  L"adb: مش موجود (شوف صفحة حول للحل)")
                           : (L"adb: " + wide(ui.adbPath));
    drawText(dc, foot, adb_line, kMuted, ui.fSmall,
             DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);

    RECT note{r.left, area.bottom - ui.S(42), r.right, area.bottom};
    drawText(dc, note,
             ui.t(L"ARM-only APKs are rejected by design (decision C: x86_64, no ARM "
                  "translation).",
                  L"ملفات APK اللي ARM بس مرفوضة بالتصميم (قرار ج: x86_64 بدون ترجمة ARM)."),
             kAmber, ui.fSmall, DT_LEFT | DT_TOP | DT_WORDBREAK);
}

void paint(Ui& ui, HDC dc, const RECT& client) {
    ui.hits.clear();
    fillRect(dc, client, kBg);
    drawHeader(ui, dc, client);
    drawSidebar(ui, dc, client);

    const RECT area = contentRect(ui, client);
    switch (ui.page) {
        case kPlay: drawPlay(ui, dc, area); break;
        case kApps: drawApps(ui, dc, area); break;
        case kKeymap: drawKeymap(ui, dc, area); break;
        case kSettings: drawSettings(ui, dc, area); break;
        case kDiagnostics: drawDiagnostics(ui, dc, area); break;
        default: drawAbout(ui, dc, area); break;
    }

    if (!ui.toast.empty() && GetTickCount() < ui.toastUntil) {
        RECT t{client.left + ui.S(24), client.bottom - ui.S(48), client.right - ui.S(240),
               client.bottom - ui.S(16)};
        roundPanel(dc, t, RGB(22, 27, 34), kGreen);
        RECT ti = inset(t, ui.S(8));
        drawText(dc, ti, ui.toast, kGreen, ui.fSmall, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
}

void apk_refresh_list(Ui& ui) {
    if (ui.apkBusy.load()) return;
    if (!win::process_alive(ui.vm)) {
        ui.notify(ui.t(L"Start the VM first", L"شغّل الـ VM الأول"));
        return;
    }
    const std::string adb_bin = resolve_adb(ui);
    if (adb_bin.empty()) {
        ui.notify(ui.t(L"adb not found", L"ملف adb مش موجود"));
        return;
    }
    const int port = ui.plan.adb_port != 0 ? ui.plan.adb_port : 40002;
    ui.apkBusy.store(true);
    apk_set_status(ui, L"listing", ui.t(L"Reading the package list...", L"بنقرا قائمة الحزم..."), {});
    if (ui.installThread.joinable()) ui.installThread.join();
    ui.installThread = std::thread([&ui, adb_bin, port]() {
        const std::string serial = adb::serial_for(port);
        run_capture(adb_bin, adb::connect_args(port), 8000);
        const ProcessResult listed =
            run_capture(adb_bin, adb::list_packages_args(serial, true), 20000);
        const auto packages = adb::installed_packages(listed.output);
        if (packages.empty()) {
            apk_set_status(ui, L"done",
                           ui.t(L"No third-party apps installed yet.",
                                L"مفيش تطبيقات خارجية متسطّبة لسه."),
                           wide(adb::trim(listed.output)));
        } else {
            for (const auto& p : packages) apk_set_status(ui, L"", wide(p), {});
            apk_set_status(ui, L"done",
                           ui.t(L"Package list refreshed.", L"قائمة الحزم اتحدّثت."), {});
        }
        ui.apkBusy.store(false);
        PostMessageW(ui.hwnd, kMsgApkDone, 0, 0);
    });
}

// ---------------------------------------------------------------- actions
void on_hit(Ui& ui, int id, POINT pt) {
    if (id >= kNav && id < kNav + static_cast<int>(kPageCount)) {
        ui.page = id - kNav;
        ui.scroll = 0;
        return;
    }
    if (id >= kBinding && id < kBinding + 400) {
        ui.dragBinding = id - kBinding;
        ui.dragging = true;
        const Binding& b = ui.profile.bindings[static_cast<std::size_t>(ui.dragBinding)];
        const int cw = width(ui.canvas), ch = height(ui.canvas);
        ui.dragGrab.x = pt.x - (ui.canvas.left + static_cast<int>(b.rect.x * cw));
        ui.dragGrab.y = pt.y - (ui.canvas.top + static_cast<int>(b.rect.y * ch));
        return;
    }
    if (id >= kSensDown && id < kSensDown + 32) {
        const auto s = static_cast<ScopeState>(id - kSensDown);
        const double v = ui.profile.sensitivity_for(s);
        ui.profile.sensitivity[s] = std::clamp(v - 0.05, 0.05, 3.0);
        ui.look.apply(ui.profile);
        return;
    }
    if (id >= kSensUp && id < kSensUp + 32) {
        const auto s = static_cast<ScopeState>(id - kSensUp);
        const double v = ui.profile.sensitivity_for(s);
        ui.profile.sensitivity[s] = std::clamp(v + 0.05, 0.05, 3.0);
        ui.look.apply(ui.profile);
        return;
    }
    if (id >= kCopyFix && id < kCopyFix + 64) {
        const std::size_t i = static_cast<std::size_t>(id - kCopyFix);
        if (i < ui.report.checks.size()) {
            const std::string& fix = ui.arabic ? ui.report.checks[i].detail.fix_ar
                                               : ui.report.checks[i].detail.fix_en;
            win::set_clipboard(wide(fix));
            ui.notify(ui.t(L"Copied", L"تم النسخ"));
        }
        return;
    }

    switch (id) {
        case kApkPick: apk_pick_file(ui); return;
        case kApkInstall: apk_start_install(ui); return;
        case kApkRefresh: apk_refresh_list(ui); return;
        case kLang: ui.arabic = !ui.arabic; break;
        case kPresetLow: apply_preset(ui, Preset::Low); break;
        case kPresetBalanced: apply_preset(ui, Preset::Balanced); break;
        case kPresetHigh: apply_preset(ui, Preset::High); break;
        case kStart: start_vm(ui); break;
        case kStop: stop_vm(ui); break;
        case kRerun: refresh_derived(ui); ui.notify(ui.t(L"Diagnostics re-run", L"تم إعادة الفحص")); break;
        case kAdvanced: ui.advanced = !ui.advanced; break;
        case kCoresDown: ui.cfg.cores = std::max(1, ui.cfg.cores - 1); refresh_derived(ui); break;
        case kCoresUp: ui.cfg.cores = std::min(16, ui.cfg.cores + 1); refresh_derived(ui); break;
        case kRamDown: ui.cfg.ram_mb = std::max(1536, ui.cfg.ram_mb - 512); refresh_derived(ui); break;
        case kRamUp: ui.cfg.ram_mb = std::min(8192, ui.cfg.ram_mb + 512); refresh_derived(ui); break;
        case kGfxCycle: {
            const GfxApi order[] = {GfxApi::D3D11, GfxApi::Vulkan, GfxApi::OpenGL};
            int idx = 0;
            for (int i = 0; i < 3; ++i) {
                if (order[i] == ui.cfg.gfx_api) idx = i;
            }
            ui.cfg.gfx_api = order[(idx + 1) % 3];
            refresh_derived(ui);
            break;
        }
        case kFpsCycle: {
            const int order[] = {30, 60, 90, 120};
            int idx = 0;
            for (int i = 0; i < 4; ++i) {
                if (order[i] == ui.cfg.fps_cap) idx = i;
            }
            ui.cfg.fps_cap = order[(idx + 1) % 4];
            refresh_derived(ui);
            break;
        }
        case kQuickBoot: ui.cfg.quickboot = !ui.cfg.quickboot; refresh_derived(ui); break;
        case kVsync: ui.cfg.vsync = !ui.cfg.vsync; refresh_derived(ui); break;
        case kSaveProfile: {
            const std::string dir = win::local_app_data() + "\\profiles";
            CreateDirectoryW(wide(dir).c_str(), nullptr);
            const std::string path = dir + "\\default.json";
            std::string err;
            if (save_profile(path, ui.profile, err)) {
                ui.notify(ui.t(L"Profile saved", L"تم حفظ البروفايل"));
            } else {
                MessageBoxW(ui.hwnd, wide(err).c_str(), L"EUM", MB_OK | MB_ICONWARNING);
            }
            break;
        }
        case kResetProfile:
            ui.profile = default_shooter_profile();
            ui.look.apply(ui.profile);
            ui.notify(ui.t(L"Profile reset", L"تم رجوع البروفايل للافتراضي"));
            break;
        case kOpenImages: win::open_folder(win::local_app_data()); break;
        case kOpenProfiles: win::open_folder(win::local_app_data() + "\\profiles"); break;
        default: break;
    }
}

void on_mouse_move(Ui& ui, POINT pt) {
    if (!ui.dragging || ui.dragBinding < 0) return;
    Binding& b = ui.profile.bindings[static_cast<std::size_t>(ui.dragBinding)];
    const int cw = std::max(1, width(ui.canvas));
    const int ch = std::max(1, height(ui.canvas));
    const int x = pt.x - ui.canvas.left - ui.dragGrab.x;
    const int y = pt.y - ui.canvas.top - ui.dragGrab.y;
    b.rect.x = static_cast<double>(x) / static_cast<double>(cw);
    b.rect.y = static_cast<double>(y) / static_cast<double>(ch);
    const Rect clamped = b.rect.clamped();
    b.rect.x = clamped.x;
    b.rect.y = clamped.y;
    b.rect.w = clamped.w;
    b.rect.h = clamped.h;
}

void on_mouse_up(Ui& ui) {
    if (!ui.dragging) return;
    ui.dragging = false;
    const auto issues = validate(ui.profile);
    const std::size_t blocking = count_at_least(issues, Severity::Error);
    if (blocking > 0) {
        ui.notify(ui.t(L"Placement has blocking issues - see the summary",
                       L"المكان فيه مشاكل مانعة - شوف الملخص"));
    }
}

}  // namespace


LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Ui* ui = reinterpret_cast<Ui*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CREATE:
            // Accept APK drag & drop on the whole window.
            DragAcceptFiles(hwnd, TRUE);
            return 0;
        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wp);
            if (ui != nullptr) {
                const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
                std::vector<std::wstring> files;
                for (UINT i = 0; i < count; ++i) {
                    const UINT len = DragQueryFileW(drop, i, nullptr, 0);
                    if (len == 0) continue;
                    std::wstring path(static_cast<std::size_t>(len) + 1, L'\0');
                    if (DragQueryFileW(drop, i, path.data(), len + 1) == 0) continue;
                    path.resize(len);
                    if (!adb::is_apk_path(narrow(path))) continue;
                    files.push_back(path);
                }
                if (files.empty()) {
                    ui->notify(ui->t(L"Drop an .apk file to install it",
                                     L"اسحب ملف .apk عشان تسطّبه"));
                } else {
                    // A dropped bundle arrives as a group: install it as one session.
                    ui->apkFiles = files;
                    ui->apkPath = files.front();
                    {
                        std::lock_guard<std::mutex> lock(ui->apkMx);
                        ui->apkLog.clear();
                        ui->apkResult.clear();
                        ui->apkStage.clear();
                        ui->apkDetail.clear();
                        ui->apkBar.clear();
                    }
                    ui->apkPercent.store(0);
                    ui->page = kApps;
                    apk_start_install(*ui);  // drop == intent to install
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            DragFinish(drop);
            return 0;
        }
        case kMsgQuickBoot:
            if (ui != nullptr) {
                std::wstring line;
                {
                    std::lock_guard<std::mutex> lock(ui->apkMx);
                    line = ui->quickbootLine;
                }
                if (!line.empty()) ui->notify(line);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case kMsgApkDone:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: InvalidateRect(hwnd, nullptr, FALSE); return 0;
        case WM_PAINT: {
            if (ui == nullptr) return DefWindowProcW(hwnd, msg, wp, lp);
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT client{};
            GetClientRect(hwnd, &client);
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, client.right, client.bottom);
            HGDIOBJ old = SelectObject(mem, bmp);
            paint(*ui, mem, client);
            BitBlt(dc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (ui == nullptr) break;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            for (auto it = ui->hits.rbegin(); it != ui->hits.rend(); ++it) {
                if (inside(it->r, pt)) {
                    on_hit(*ui, it->id, pt);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            break;
        }
        case WM_MOUSEMOVE: {
            if (ui == nullptr) break;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (ui->dragging) {
                on_mouse_move(*ui, pt);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (ui != nullptr) {
                on_mouse_up(*ui);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL: {
            if (ui == nullptr) return 0;
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            ui->scroll = std::max(0, ui->scroll - (delta / WHEEL_DELTA) * ui->S(40));
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_KEYDOWN:
            if (ui != nullptr && wp == VK_F8) {
                if (ui->rawin) ui->rawin->set_look_enabled(!ui->rawin->look_enabled());
                ui->notify(ui->t(L"Mouse look toggled", L"تم تبديل التقاط الماوس"));
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (ui != nullptr && wp == VK_ESCAPE) {
                if (ui->rawin) ui->rawin->set_look_enabled(false);
                return 0;
            }
            break;
        case WM_TIMER:
            if (ui != nullptr && wp == 1) {
                if (!win::process_alive(ui->vm)) {
                    KillTimer(hwnd, 1);
                    win::stop_vm(ui->vm);
                    ui->notify(ui->t(L"VM exited", L"الـ VM خرجت"));
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (ui != nullptr) {
                if (win::process_alive(ui->vm)) {
                    if (MessageBoxW(hwnd, ui->t(L"A VM is still running. Stop it and exit?",
                                                L"فيه VM شغالة. تحب نوقفها ونخرج؟"),
                                    L"EUM", MB_YESNO | MB_ICONQUESTION) != IDYES) {
                        return 0;
                    }
                    stop_vm(*ui);
                }
                if (ui->rawin) ui->rawin->stop();
                KillTimer(hwnd, 1);
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

namespace {

bool risk_accepted() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\EUM", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD value = 0;
    DWORD size = sizeof(value);
    const bool ok = RegQueryValueExW(key, L"RiskAccepted", nullptr, nullptr,
                                     reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS;
    RegCloseKey(key);
    return ok && value == 1;
}

void accept_risk() {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\EUM", 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        return;
    }
    const DWORD one = 1;
    RegSetValueExW(key, L"RiskAccepted", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one),
                   sizeof(one));
    RegCloseKey(key);
}

HFONT make_font(int pt, int weight) {
    return CreateFontW(-MulDiv(pt, 96, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    SetProcessDPIAware();

    // Legal gate: the ban risk is shown before anything else and stored, so it
    // is not silently skipped on later launches.
    if (!risk_accepted()) {
        const int answer = MessageBoxW(
            nullptr,
            L"EUM is an Android emulator. It is not affiliated with, endorsed by, or supported by "
            L"any game publisher.\n\n"
            L"\x2022 Individual games may detect emulators and restrict or ban accounts; that is the "
            L"publisher's decision.\n"
            L"\x2022 EUM never hides that it is an emulator and modifies no game files.\n"
            L"\x2022 There are no cheating features: no aimbot, no anti-recoil, no aim automation.\n"
            L"\x2022 No ads, no telemetry by default.\n\n"
            L"Use at your own risk.\n\n"
            L"\u2014 \u0645\u062d\u0627\u0643\u064a \u0623\u0646\u062f\u0631\u0648\u064a\u062f: "
            L"\u0627\u0644\u0623\u0644\u0639\u0627\u0628 \u0642\u062f \u062a\u0643\u0634\u0641 "
            L"\u0627\u0644\u0645\u062d\u0627\u0643\u064a \u0648\u062a\u062d\u0638\u0631 "
            L"\u0627\u0644\u062d\u0633\u0627\u0628\u0627\u062a\u060c \u0648\u0647\u0630\u0627 "
            L"\u0642\u0631\u0627\u0631 \u0627\u0644\u0646\u0627\u0634\u0631. "
            L"\u0644\u0627 \u062a\u0648\u062c\u062f \u0623\u064a \u0645\u064a\u0632\u0629 "
            L"\u063a\u0634\u060c \u0648\u0627\u0644\u0627\u0633\u062a\u062e\u062f\u0627\u0645 "
            L"\u0639\u0644\u0649 \u0645\u0633\u0624\u0648\u0644\u064a\u062a\u0643.",
            L"EUM", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (answer != IDYES) return 0;
        accept_risk();
    }

    static Ui ui;
    ui.dpi = GetDpiForSystem();

    ui.facts = probe_host();
    ui.cfg = make_config(ui.facts, Preset::Balanced);
    ui.profile = default_shooter_profile();
    ui.look.apply(ui.profile);
    ui.rawin = std::make_unique<win::RawInputSource>(&ui.ring);

    const std::string data = win::local_app_data();
    ui.cfg.overlay_dir = data + "\\instances";
    ui.cfg.shared_dir = data + "\\shared";
    ui.cfg.image_base = data + "\\images\\system.qcow2";
    CreateDirectoryW(wide(ui.cfg.overlay_dir).c_str(), nullptr);
    CreateDirectoryW(wide(ui.cfg.shared_dir).c_str(), nullptr);
    refresh_derived(ui);

    ui.fTitle = make_font(20, FW_SEMIBOLD);
    ui.fHead = make_font(11, FW_SEMIBOLD);
    ui.fUi = make_font(10, FW_NORMAL);
    ui.fSmall = make_font(9, FW_NORMAL);
    ui.fMono = CreateFontW(-MulDiv(10, 96, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Consolas");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));  // UNICODE-safe cast
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"EUM_MAIN";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, L"EUM_MAIN", L"EUM \u2014 Android VM", WS_OVERLAPPEDWINDOW,
                                64, 48, 1180, 760, nullptr, nullptr, inst, nullptr);
    if (hwnd == nullptr) return 1;
    ui.hwnd = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&ui));
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (win::process_alive(ui.vm)) stop_vm(ui);  // saves the Quick Boot snapshot
    if (ui.rawin) ui.rawin->stop();
    return 0;
}
