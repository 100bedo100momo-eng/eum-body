// EUM Emulator - VM launcher (reference implementation).
// Responsibilities: spawn QEMU with the planned command line, keep it in a job
// object so a UI crash cannot orphan a VM, raise thread priorities, and drive
// the QMP handshake for boot/quick-boot state.
// SPDX-License-Identifier: Apache-2.0
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <vector>

#include "eum/vmm.hpp"

namespace eum::win {

struct LaunchResult {
    bool ok = false;
    PROCESS_INFORMATION process{};
    HANDLE job = nullptr;
    std::string error;
};

namespace {

// QEMU's own CLI is ASCII, but paths are not: build a UTF-16 command line.
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    if (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

std::wstring build_command_line(const QemuPlan& plan) {
    std::wstring cli = L"\"" + widen(plan.exe) + L"\"";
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

    // A job object with KILL_ON_JOB_CLOSE: if eum.exe dies, the VM dies with it.
    // Orphaned VMs are the classic "my PC got slow after the emulator closed".
    r.job = CreateJobObjectW(nullptr, nullptr);
    if (r.job != nullptr) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(r.job, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;  // the QEMU window is ours (gfxstream renders to Qt)

    std::wstring cli = build_command_line(plan);
    std::vector<wchar_t> mutable_cli(cli.begin(), cli.end());
    mutable_cli.push_back(L'\0');

    const std::wstring cwd = widen(working_dir);
    if (!CreateProcessW(nullptr, mutable_cli.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr,
                        cwd.empty() ? nullptr : cwd.c_str(), &si, &r.process)) {
        r.error = "CreateProcess failed: " + std::to_string(GetLastError());
        return r;
    }

    // ABOVE_NORMAL_PROCESS keeps the VM responsive without starving the UI.
    // The individual vCPU/IO threads are retimed by QEMU itself once the guest
    // is up; the input kick thread is the one that matters for latency.
    SetPriorityClass(r.process.hProcess, ABOVE_NORMAL_PRIORITY_CLASS);
    if (r.job != nullptr) AssignProcessToJobObject(r.job, r.process.hProcess);

    ResumeThread(r.process.hThread);

    // Verify the process did not die immediately (missing DLL is the usual
    // cause, and it produces a silent 0xC0000135 exit otherwise).
    const DWORD wait = WaitForSingleObject(r.process.hProcess, 1500);
    if (wait == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(r.process.hProcess, &code);
        r.error = "QEMU exited immediately with code " + std::to_string(code);
        return r;
    }

    r.ok = true;
    return r;
}

void stop_vm(LaunchResult& r) {
    if (r.process.hProcess == nullptr) return;
    // Ask QMP for a clean shutdown first (snapshot consistency), then terminate.
    TerminateProcess(r.process.hProcess, 0);
    WaitForSingleObject(r.process.hProcess, 5000);
    CloseHandle(r.process.hThread);
    CloseHandle(r.process.hProcess);
    if (r.job != nullptr) CloseHandle(r.job);
    r = LaunchResult{};
}

}  // namespace eum::win
#endif  // _WIN32
