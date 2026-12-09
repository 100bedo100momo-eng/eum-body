// EUM Emulator - Windows client for the eum-input chardev pipe.
// SPDX-License-Identifier: Apache-2.0
#ifdef _WIN32

#include <windows.h>

#include <chrono>
#include <thread>

#include "eum/inputpipe.hpp"

namespace eum {
namespace win {
namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

}  // namespace

bool input_pipe_supported() { return true; }

InputPipe::~InputPipe() { close(); }

bool InputPipe::connect(const std::string& path, int timeout_ms) {
    close();
    if (path.empty()) return false;

    const std::wstring wpath = widen(path);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);

    for (;;) {
        HANDLE h = CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            handle_ = h;
            return true;
        }
        if (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PIPE_BUSY) {
            return false;
        }
        if (std::chrono::steady_clock::now() >= deadline) return false;
        // QEMU's chardev is created during its own init, a few ms after launch.
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

bool InputPipe::write(const InputPacket& packet) {
    if (handle_ == nullptr) return false;

    DWORD written = 0;
    const BOOL ok = WriteFile(static_cast<HANDLE>(handle_), &packet,
                              static_cast<DWORD>(sizeof(packet)), &written, nullptr);
    if (!ok) {
        // ERROR_BROKEN_PIPE: the VM went away; caller stops pumping.
        return false;
    }
    return written == sizeof(packet);
}

void InputPipe::close() {
    if (handle_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
}

}  // namespace win
}  // namespace eum

#endif  // _WIN32
