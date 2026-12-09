// EUM Emulator - Windows platform API (raw input, VM process, paths).
// Only included by Windows sources and the Win32 app.
// SPDX-License-Identifier: Apache-2.0
#pragma once
#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>

#include "eum/ring.hpp"
#include "eum/vmm.hpp"

namespace eum::win {

// Raw Input collector: producer thread that fills an InputRing with relative
// mouse deltas and key events, timestamped from QueryPerformanceCounter.
// All Win32 state is hidden behind pimpl so the header stays cheap to include.
class RawInputSource {
public:
    explicit RawInputSource(InputRing* ring);
    ~RawInputSource();
    RawInputSource(const RawInputSource&) = delete;
    RawInputSource& operator=(const RawInputSource&) = delete;

    bool start();
    void stop();
    bool running() const;

    // Cursor capture for mouse-look. Off = normal desktop cursor.
    void set_look_enabled(bool on);
    void set_clip_rect(const RECT& r);
    bool look_enabled() const;

    std::uint64_t dropped() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct LaunchResult {
    bool ok = false;
    void* process = nullptr;   // HANDLE
    void* thread = nullptr;    // HANDLE
    void* job = nullptr;       // HANDLE
    unsigned long pid = 0;
    std::string error;
};

// Spawns QEMU with the planned command line inside a kill-on-close job object.
LaunchResult launch_vm(const QemuPlan& plan, const std::string& working_dir);
void stop_vm(LaunchResult& r);
bool process_alive(const LaunchResult& r);

// Paths -------------------------------------------------------------------
std::string app_dir();                       // directory of the running exe
std::string local_app_data();                // %LOCALAPPDATA%\EUM (created)
bool qemu_available(std::string* path_used); // looks next to the exe and in qemu\

// Small helpers ------------------------------------------------------------
void set_clipboard(const std::wstring& text);
bool open_folder(const std::string& path);
std::uint64_t process_rss_mb();

}  // namespace eum::win

#endif  // _WIN32
