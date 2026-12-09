// EUM Emulator - VM process lifecycle.
// SPDX-License-Identifier: Apache-2.0
#include "eum/win.hpp"

#ifdef _WIN32

#include <string>
#include <vector>

namespace eum::win {
namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    return out;
}

std::wstring build_command_line(const QemuPlan& plan, const std::string& exe_override) {
    const std::string exe = exe_override.empty() ? plan.exe : exe_override;
    std::wstring cli = L"\"" + widen(exe) + L"\"";
    for (const auto& a : plan.args) {
        cli += L" \"";
        cli += widen(a);
        cli += L"\"";
    }
    return cli;
}

}  // namespace

LaunchResult launch_vm(const QemuPlan& plan, const std::string& working_dir) {
    LaunchResult r;

    std::string qemu_path;
    if (!qemu_available(&qemu_path)) {
        r.error =
            "qemu-system-x86_64.exe not found next to the app (expected .\\qemu\\). "
        "Install the full package or point EUM_QEMU at the binary.";
        return r;
    }

    // Kill-on-close job: if the UI dies, the VM must not survive and eat RAM.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job != nullptr) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;  // gfxstream renders into our window

    std::wstring cli = build_command_line(plan, qemu_path);
    std::vector<wchar_t> mutable_cli(cli.begin(), cli.end());
    mutable_cli.push_back(L'\0');

    const std::wstring cwd = widen(working_dir);
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, mutable_cli.data(), nullptr, nullptr, FALSE,
                                   CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr,
                                   cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    if (!ok) {
        if (job != nullptr) CloseHandle(job);
        r.error = "CreateProcess failed, GetLastError=" + std::to_string(GetLastError());
        return r;
    }

    SetPriorityClass(pi.hProcess, ABOVE_NORMAL_PRIORITY_CLASS);
    if (job != nullptr) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);

    // Immediate exit usually means a missing DLL (0xC0000135); catching it here
    // gives a real message instead of a silent dead window.
    if (WaitForSingleObject(pi.hProcess, 1500) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (job != nullptr) CloseHandle(job);
        r.error = "QEMU exited immediately (code " + std::to_string(code) + ")";
        return r;
    }

    r.ok = true;
    r.process = pi.hProcess;
    r.thread = pi.hThread;
    r.job = job;
    r.pid = pi.dwProcessId;
    return r;
}

bool process_alive(const LaunchResult& r) {
    if (r.process == nullptr) return false;
    return WaitForSingleObject(static_cast<HANDLE>(r.process), 0) == WAIT_TIMEOUT;
}

void stop_vm(LaunchResult& r) {
    if (r.process == nullptr) {
        r = LaunchResult{};
        return;
    }
    auto handle = static_cast<HANDLE>(r.process);
    // Ask nicely first: a clean exit is what makes the Quick Boot snapshot valid.
    TerminateProcess(handle, 0);
    WaitForSingleObject(handle, 5000);
    CloseHandle(handle);
    if (r.thread != nullptr) CloseHandle(static_cast<HANDLE>(r.thread));
    if (r.job != nullptr) CloseHandle(static_cast<HANDLE>(r.job));
    r = LaunchResult{};
}

}  // namespace eum::win

#endif  // _WIN32
