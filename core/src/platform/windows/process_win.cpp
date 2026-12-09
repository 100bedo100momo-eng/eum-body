// EUM Emulator - process runner for Windows (used by the APK installer).
// No shell is involved: the command line is built with explicit quoting so an
// APK path containing spaces or quotes cannot turn into shell injection.
// SPDX-License-Identifier: Apache-2.0
#ifdef _WIN32

#include <windows.h>

#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "eum/process.hpp"

namespace eum {
namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string narrow(const char* data, std::size_t len) {
    // adb speaks UTF-8; keep the bytes as-is rather than mangling them.
    return std::string(data, len);
}

std::wstring quote_arg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    std::size_t backslashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(c);
        }
        backslashes = 0;
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

std::string trim_ws(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    std::size_t start = 0;
    while (start < s.size() && (s[start] == '\n' || s[start] == '\r' || s[start] == ' ')) ++start;
    return s.substr(start);
}

}  // namespace

bool path_exists(const std::string& path) {
    const std::wstring w = widen(path);
    const DWORD attrs = GetFileAttributesW(w.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

std::string exe_dir() {
    wchar_t buf[MAX_PATH * 4];
    const DWORD cap = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
    const DWORD n = GetModuleFileNameW(nullptr, buf, cap);
    if (n == 0 || n >= cap) return {};
    std::wstring full(buf, n);
    const auto slash = full.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    // back to UTF-8 for the rest of the (portable) core
    const std::wstring dir = full.substr(0, slash);
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, dir.c_str(), static_cast<int>(dir.size()),
                                          nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, dir.c_str(), static_cast<int>(dir.size()), out.data(), bytes,
                        nullptr, nullptr);
    return out;
}

ProcessResult run_capture(const std::string& exe, const std::vector<std::string>& args,
                          int timeout_ms) {
    ProcessResult r;

    std::wstring cli = quote_arg(widen(exe));
    for (const auto& a : args) {
        cli += L' ';
        cli += quote_arg(widen(a));
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 64 * 1024)) {
        r.error = "CreatePipe failed (" + std::to_string(GetLastError()) + ")";
        return r;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             OPEN_EXISTING, 0, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutable_cli(cli.begin(), cli.end());
    mutable_cli.push_back(L'\0');

    const BOOL ok = CreateProcessW(nullptr, mutable_cli.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(write_pipe);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);

    if (!ok) {
        const DWORD err = GetLastError();
        CloseHandle(read_pipe);
        r.error = "CreateProcess failed (" + std::to_string(err) + ")";
        return r;
    }

    r.started = true;

    const DWORD deadline = GetTickCount() + static_cast<DWORD>(timeout_ms);
    char buf[4096];
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail > 0) {
            DWORD got = 0;
            const DWORD want = avail < sizeof(buf) ? avail : static_cast<DWORD>(sizeof(buf));
            if (ReadFile(read_pipe, buf, want, &got, nullptr) && got > 0) {
                r.output += narrow(buf, got);
                continue;
            }
            break;
        }
        if (WaitForSingleObject(pi.hProcess, 15) == WAIT_OBJECT_0) {
            // drain whatever is still buffered after exit
            DWORD got = 0;
            while (ReadFile(read_pipe, buf, sizeof(buf), &got, nullptr) && got > 0) {
                r.output += narrow(buf, got);
            }
            break;
        }
        if (GetTickCount() > deadline) {
            TerminateProcess(pi.hProcess, 1);
            r.error = "timeout after " + std::to_string(timeout_ms) + " ms";
            break;
        }
    }

    DWORD code = 0;
    if (WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0 && GetExitCodeProcess(pi.hProcess, &code)) {
        r.exit_code = static_cast<int>(code);
    }

    CloseHandle(read_pipe);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    r.output = trim_ws(r.output);
    return r;
}

ProcessResult run_capture_stream(const std::string& exe, const std::vector<std::string>& args,
                                 const StreamOptions& options) {
    ProcessResult r;

    std::wstring cli = quote_arg(widen(exe));
    for (const auto& a : args) {
        cli += L' ';
        cli += quote_arg(widen(a));
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE in_read = nullptr, in_write = nullptr;
    HANDLE out_read = nullptr, out_write = nullptr;
    if (!CreatePipe(&in_read, &in_write, &sa, 256 * 1024) ||
        !CreatePipe(&out_read, &out_write, &sa, 64 * 1024)) {
        r.error = "CreatePipe failed (" + std::to_string(GetLastError()) + ")";
        return r;
    }
    // Only the child's ends may be inherited.
    SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_read;
    si.hStdOutput = out_write;
    si.hStdError = out_write;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutable_cli(cli.begin(), cli.end());
    mutable_cli.push_back(L'\0');

    const BOOL ok = CreateProcessW(nullptr, mutable_cli.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(in_read);
    CloseHandle(out_write);
    if (!ok) {
        const DWORD err = GetLastError();
        CloseHandle(in_write);
        CloseHandle(out_read);
        r.error = "CreateProcess failed (" + std::to_string(err) + ")";
        return r;
    }
    r.started = true;

    std::FILE* source = nullptr;
    long long total = 0;
    if (!options.stdin_file.empty()) {
        // _wfopen: the path is UTF-8 (Arabic/CJK file names are normal here).
        source = _wfopen(widen(options.stdin_file).c_str(), L"rb");
        if (source != nullptr) {
            std::fseek(source, 0, SEEK_END);
            total = std::ftell(source);
            std::fseek(source, 0, SEEK_SET);
        }
    }

    std::thread writer([&]() {
        long long fed = 0;
        if (source != nullptr) {
            std::vector<char> chunk(static_cast<std::size_t>(options.chunk_bytes > 0
                                                                 ? options.chunk_bytes
                                                                 : 256 * 1024));
            for (;;) {
                const std::size_t got = std::fread(chunk.data(), 1, chunk.size(), source);
                if (got == 0) break;
                DWORD written = 0;
                if (!WriteFile(in_write, chunk.data(), static_cast<DWORD>(got), &written, nullptr) ||
                    written == 0) {
                    break;
                }
                fed += static_cast<long long>(written);
                if (options.on_progress) options.on_progress(fed, total);
            }
            std::fclose(source);
        }
        // EOF for the child: adb's `pm install-write ... -` needs it to finish.
        CloseHandle(in_write);
    });

    const DWORD deadline = GetTickCount() + static_cast<DWORD>(options.timeout_ms);
    char buf[4096];
    bool exited = false;
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(out_read, nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail > 0) {
            DWORD got = 0;
            const DWORD want = avail < sizeof(buf) ? avail : static_cast<DWORD>(sizeof(buf));
            if (ReadFile(out_read, buf, want, &got, nullptr) && got > 0) {
                r.output += narrow(buf, got);
                continue;
            }
            break;
        }
        if (WaitForSingleObject(pi.hProcess, 15) == WAIT_OBJECT_0) {
            exited = true;
            DWORD got = 0;
            while (ReadFile(out_read, buf, sizeof(buf), &got, nullptr) && got > 0) {
                r.output += narrow(buf, got);
            }
            break;
        }
        if (GetTickCount() > deadline) {
            TerminateProcess(pi.hProcess, 1);
            r.error = "timeout after " + std::to_string(options.timeout_ms) + " ms";
            break;
        }
    }
    (void)exited;

    DWORD code = 0;
    if (WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0 &&
        GetExitCodeProcess(pi.hProcess, &code)) {
        r.exit_code = static_cast<int>(code);
    }
    if (writer.joinable()) writer.join();

    CloseHandle(out_read);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    r.output = trim_ws(r.output);
    return r;
}

}  // namespace eum

#endif  // _WIN32
