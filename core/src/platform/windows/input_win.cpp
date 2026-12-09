// EUM Emulator - Windows Raw Input collector + path helpers.
// SPDX-License-Identifier: Apache-2.0
#include "eum/win.hpp"

#ifdef _WIN32

#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>

#include <atomic>
#include <cstring>
#include <string>
#include <thread>

#include "eum/input.hpp"

namespace eum::win {
namespace {

std::int64_t qpc_us() {
    static const std::int64_t freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart > 0 ? f.QuadPart : 1;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return (c.QuadPart * 1'000'000) / freq;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int need = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (need <= 1) return {};
    std::string out(static_cast<std::size_t>(need - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), need, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int need = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (need <= 1) return {};
    std::wstring out(static_cast<std::size_t>(need - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), need);
    return out;
}

}  // namespace

struct RawInputSource::Impl {
    InputRing* ring = nullptr;
    HWND hwnd = nullptr;
    std::thread thread;
    std::atomic<bool> running{false};
    std::atomic<bool> look{false};
    RECT clip{};
    HRAWINPUT pending_handle = nullptr;
    alignas(16) unsigned char buffer[sizeof(RAWINPUT) + 64]{};

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self == nullptr) return DefWindowProcW(hwnd, msg, wp, lp);
        if (msg == WM_INPUT) {
            self->on_raw_input(reinterpret_cast<HRAWINPUT>(lp));
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    void on_raw_input(HRAWINPUT handle) {
        UINT size = 0;
        if (GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0) return;
        if (size == 0 || size > sizeof(buffer)) return;
        if (GetRawInputData(handle, RID_INPUT, buffer, &size, sizeof(RAWINPUTHEADER)) != size) return;

        const auto* raw = reinterpret_cast<const RAWINPUT*>(buffer);
        const std::int64_t now = qpc_us();

        if (raw->header.dwType == RIM_TYPEMOUSE) {
            const RAWMOUSE& m = raw->data.mouse;
            if ((m.usFlags & MOUSE_MOVE_ABSOLUTE) != 0) return;  // tablets/RDP: no deltas
            if (!look.load(std::memory_order_acquire)) return;
            InputPacket p{};
            p.qpc_us = now;
            p.type = 0;
            p.phase = 1;
            p.slot = 0;
            p.x = static_cast<float>(m.lLastX);
            p.y = static_cast<float>(m.lLastY);
            ring->push(p);
            return;
        }
        if (raw->header.dwType == RIM_TYPEKEYBOARD) {
            const RAWKEYBOARD& k = raw->data.keyboard;
            InputPacket p{};
            p.qpc_us = now;
            p.type = 1;
            p.phase = (k.Flags & RI_KEY_BREAK) != 0 ? 2 : 0;
            p.pressure = k.MakeCode;
            p.x = static_cast<float>(k.VKey);
            ring->push(p);
        }
    }
};

RawInputSource::RawInputSource(InputRing* ring) : impl_(std::make_unique<Impl>()) {
    impl_->ring = ring;
}

RawInputSource::~RawInputSource() { stop(); }

bool RawInputSource::start() {
    if (impl_->running.load()) return true;

    static const wchar_t kClass[] = L"EUM_RAWINPUT_SINK";
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &Impl::wnd_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        registered = true;
    }
    impl_->hwnd = CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                  GetModuleHandleW(nullptr), impl_.get());
    if (impl_->hwnd == nullptr) return false;

    RAWINPUTDEVICE rid[2]{};
    rid[0].usUsagePage = 0x01;
    rid[0].usUsage = 0x02;  // mouse
    rid[0].dwFlags = RIDEV_INPUTSINK;
    rid[0].hwndTarget = impl_->hwnd;
    rid[1].usUsagePage = 0x01;
    rid[1].usUsage = 0x06;  // keyboard
    rid[1].dwFlags = RIDEV_INPUTSINK;
    rid[1].hwndTarget = impl_->hwnd;
    if (!RegisterRawInputDevices(rid, 2, sizeof(RAWINPUTDEVICE))) return false;

    impl_->running.store(true, std::memory_order_release);
    impl_->thread = std::thread([this] {
        // Dedicated pump. The window is a message-only window, so this thread
        // is the one that receives WM_INPUT - never the UI thread.
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        MSG msg{};
        while (impl_->running.load(std::memory_order_acquire)) {
            while (PeekMessageW(&msg, impl_->hwnd, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            SwitchToThread();
        }
    });
    return true;
}

void RawInputSource::stop() {
    if (!impl_) return;
    impl_->running.store(false, std::memory_order_release);
    if (impl_->thread.joinable()) impl_->thread.join();
    if (impl_->hwnd != nullptr) {
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
    }
}

bool RawInputSource::running() const { return impl_ && impl_->running.load(); }

void RawInputSource::set_look_enabled(bool on) {
    if (!impl_) return;
    impl_->look.store(on, std::memory_order_release);
    // ClipCursor on the game window only; never warp the cursor (that is what
    // introduces the "mouse creep" every competitive player complains about).
    ClipCursor(on ? &impl_->clip : nullptr);
}

void RawInputSource::set_clip_rect(const RECT& r) {
    if (impl_) impl_->clip = r;
}

bool RawInputSource::look_enabled() const { return impl_ && impl_->look.load(); }

std::uint64_t RawInputSource::dropped() const { return impl_ && impl_->ring ? impl_->ring->dropped() : 0; }

// ---------------------------------------------------------------------------
std::string app_dir() {
    wchar_t path[MAX_PATH * 2] = {};
    const DWORD n = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (n == 0) return ".";
    std::wstring w(path, n);
    const auto slash = w.find_last_of(L"\\/");
    if (slash != std::wstring::npos) w.resize(slash);
    return wide_to_utf8(w);
}

std::string local_app_data() {
    PWSTR raw = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw != nullptr) {
        base = raw;
        CoTaskMemFree(raw);
    } else {
        wchar_t buf[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH) > 0) base = buf;
    }
    const std::wstring dir = base + L"\\EUM";
    CreateDirectoryW(base.c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);
    return wide_to_utf8(dir);
}

bool qemu_available(std::string* path_used) {
    const std::string base = app_dir();
    const std::string candidates[] = {
        base + "\\qemu\\qemu-system-x86_64.exe",
        base + "\\qemu-system-x86_64.exe",
        base + "\\..\\qemu\\qemu-system-x86_64.exe",
    };
    for (const auto& c : candidates) {
        if (GetFileAttributesW(utf8_to_wide(c).c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (path_used) *path_used = c;
            return true;
        }
    }
    return false;
}

void set_clipboard(const std::wstring& text) {
    if (text.empty()) return;
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem != nullptr) {
        void* dst = GlobalLock(mem);
        if (dst != nullptr) {
            std::memcpy(dst, text.c_str(), bytes);
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

bool open_folder(const std::string& path) {
    const std::wstring w = utf8_to_wide(path);
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr,
                                                  SW_SHOWNORMAL)) > 32;
}

std::uint64_t process_rss_mb() {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
                             sizeof(pmc))) {
        return static_cast<std::uint64_t>(pmc.WorkingSetSize) / (1024ull * 1024ull);
    }
    return 0;
}

}  // namespace eum::win

#endif  // _WIN32
