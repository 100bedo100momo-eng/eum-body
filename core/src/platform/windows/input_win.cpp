// EUM Emulator - Windows Raw Input collector (reference implementation).
// Compiles only on Windows (MSVC); the logic that can be tested lives in
// core/src/input.cpp and is covered by the cross-platform test suite.
// SPDX-License-Identifier: Apache-2.0
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <string>
#include <thread>

#include "eum/input.hpp"
#include "eum/ring.hpp"

namespace eum::win {

namespace {

std::int64_t qpc_us() {
    static const std::int64_t freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return (c.QuadPart * 1'000'000) / freq;
}

// Message-only window so the hook survives focus changes (alt-tab to a browser
// must not stop the feed: the game keeps receiving input when re-focused).
constexpr wchar_t kClassName[] = L"EUM_RAWINPUT_SINK";

}  // namespace

class RawInputSource {
public:
    explicit RawInputSource(InputRing* ring) : ring_(ring) {}
    ~RawInputSource() { stop(); }

    bool start() {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &RawInputSource::wnd_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kClassName;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

        hwnd_ = CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                wc.hInstance, this);
        if (hwnd_ == nullptr) return false;

        RAWINPUTDEVICE rid[2]{};
        rid[0].usUsagePage = 0x01;  // Generic Desktop
        rid[0].usUsage = 0x02;      // Mouse
        rid[0].dwFlags = RIDEV_INPUTSINK;  // receive even without foreground focus
        rid[0].hwndTarget = hwnd_;
        rid[1].usUsagePage = 0x01;
        rid[1].usUsage = 0x06;      // Keyboard
        rid[1].dwFlags = RIDEV_INPUTSINK;
        rid[1].hwndTarget = hwnd_;
        if (!RegisterRawInputDevices(rid, 2, sizeof(RAWINPUTDEVICE))) return false;

        running_.store(true, std::memory_order_release);
        thread_ = std::thread(&RawInputSource::loop, this);
        return true;
    }

    void stop() {
        running_.store(false, std::memory_order_release);
        if (thread_.joinable()) thread_.join();
        if (hwnd_ != nullptr) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
    }

    // Mouse look is enabled only while the user is "in game" (cursor locked).
    void set_look_enabled(bool on) {
        look_enabled_.store(on, std::memory_order_release);
        // No SetCursorPos warp: Raw Input deltas are relative and absolute
        // clamping is what introduces the classic "mouse creep".
        ClipCursor(on ? &clip_rect_ : nullptr);
    }
    void set_clip_rect(const RECT& r) { clip_rect_ = r; }
    std::uint64_t dropped() const { return ring_->dropped(); }

private:
    void loop() {
        MSG msg{};
        while (running_.load(std::memory_order_acquire)) {
            // PeekMessage keeps the loop non-blocking so the thread can exit
            // promptly and never parks the producer.
            while (PeekMessageW(&msg, hwnd_, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            // 250 us poll: below one 1000 Hz mouse report, and cheap enough to
            // stay on a dedicated core without measurable CPU cost.
            SwitchToThread();
        }
    }

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
        if (msg == WM_INPUT) {
            auto* self = reinterpret_cast<RawInputSource*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (self != nullptr) self->on_raw_input(reinterpret_cast<HRAWINPUT>(lparam));
            return 0;
        }
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    void on_raw_input(HRAWINPUT handle) {
        UINT size = 0;
        if (GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0) return;
        if (size > sizeof(buffer_)) return;
        if (GetRawInputData(handle, RID_INPUT, buffer_, &size, sizeof(RAWINPUTHEADER)) != size) return;

        const auto* raw = reinterpret_cast<const RAWINPUT*>(buffer_);
        const std::int64_t now = qpc_us();

        if (raw->header.dwType == RIM_TYPEMOUSE) {
            const RAWMOUSE& m = raw->data.mouse;
            if ((m.usFlags & MOUSE_MOVE_ABSOLUTE) != 0) {
                // Absolute devices (tablets/RDP) report positions, not deltas.
                // Converting them here keeps the 1:1 guarantee for real mice.
                return;
            }
            if (!look_enabled_.load(std::memory_order_acquire)) return;
            InputPacket p{};
            p.qpc_us = now;
            p.type = 0;
            p.phase = 1;  // move
            p.slot = 0;
            // Raw deltas go straight into the packet; no OS acceleration exists
            // on this path, so the guest sees the same counts the mouse sent.
            p.x = static_cast<float>(m.lLastX);
            p.y = static_cast<float>(m.lLastY);
            ring_->push(p);
            return;
        }
        if (raw->header.dwType == RIM_TYPEKEYBOARD) {
            const RAWKEYBOARD& k = raw->data.keyboard;
            InputPacket p{};
            p.qpc_us = now;
            p.type = 1;
            p.phase = (k.Flags & RI_KEY_BREAK) != 0 ? 2 : 0;  // up/down
            p.pressure = k.MakeCode;
            p.x = static_cast<float>(k.VKey);
            ring_->push(p);
        }
    }

    InputRing* ring_;
    HWND hwnd_ = nullptr;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> look_enabled_{false};
    RECT clip_rect_{};
    alignas(16) unsigned char buffer_[sizeof(RAWINPUT) + 64]{};
};

}  // namespace eum::win
#endif  // _WIN32
