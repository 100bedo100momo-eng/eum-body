// EUM Emulator - host probing.
// Windows: real Win32 queries (firmware virtualization, WHPX feature state,
// GPU, power plan, memory, disk). Other platforms: synthetic profile so CI and
// the CLI keep working, clearly flagged by `running_on_windows()`.
// SPDX-License-Identifier: Apache-2.0
#include "eum/diagnostics.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// powrprof / ntverp are linked by CMake (PowrProf.lib, Version.lib).
#include <powrprof.h>
#include <winternl.h>

#include <string>
#include <vector>
#endif

namespace eum {

bool running_on_windows() {
#ifdef _WIN32
    return true;
#else
    return false;
#endif
}

#ifdef _WIN32
namespace {

std::string wide_to_utf8(const wchar_t* w) {
    if (w == nullptr) return {};
    const int need = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (need <= 1) return {};
    std::string out(static_cast<std::size_t>(need - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), need, nullptr, nullptr);
    return out;
}

bool registry_flag(HKEY root, const wchar_t* path, const wchar_t* name) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    DWORD value = 0;
    DWORD size = sizeof(value);
    DWORD type = 0;
    const bool ok =
        RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size) ==
            ERROR_SUCCESS &&
        type == REG_DWORD;
    RegCloseKey(key);
    return ok && value != 0;
}

std::string windows_build() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0,
                      KEY_READ, &key) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t buf[64] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    std::string out;
    if (RegQueryValueExW(key, L"CurrentBuildNumber", nullptr, &type, reinterpret_cast<LPBYTE>(buf),
                         &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        out = wide_to_utf8(buf);
    }
    RegCloseKey(key);
    return out;
}

GpuVendor detect_vendor(const std::string& name) {
    struct Entry { const char* needle; GpuVendor vendor; };
    static const Entry kTable[] = {
        {"nvidia", GpuVendor::Nvidia}, {"geforce", GpuVendor::Nvidia}, {"quadro", GpuVendor::Nvidia},
        {"rtx", GpuVendor::Nvidia},  {"radeon", GpuVendor::Amd},     {"amd", GpuVendor::Amd},
        {"intel", GpuVendor::Intel}, {"arc", GpuVendor::Intel},      {"microsoft", GpuVendor::Microsoft},
    };
    std::string lower = name;
    for (char& c : lower) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    for (const auto& e : kTable) {
        if (lower.find(e.needle) != std::string::npos) return e.vendor;
    }
    return GpuVendor::Unknown;
}

void probe_gpu(HostFacts& f) {
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
        // Skip mirror/remote adapters: they report generic names.
        if ((dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) != 0) continue;
        const std::string name = wide_to_utf8(dd.DeviceString);
        if (name.empty()) continue;
        const GpuVendor v = detect_vendor(name);
        if (v == GpuVendor::Unknown) continue;
        f.gpu_name = name;
        f.gpu = v;
        // Driver version is only exposed through DXGI/WMI; the launcher fills
        // it in from the WMI query in `probe_gpu_driver()` during first run.
        break;
    }
}

}  // namespace

HostFacts probe_host() {
    HostFacts f;

    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    f.logical_cores = static_cast<int>(si.dwNumberOfProcessors);
    f.physical_cores = f.logical_cores;
    {
        DWORD len = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
        if (len > 0) {
            std::vector<unsigned char> buf(len);
            if (GetLogicalProcessorInformationEx(
                    RelationProcessorCore,
                    reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()), &len)) {
                int cores = 0;
                std::size_t off = 0;
                while (off < buf.size()) {
                    const auto* e = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(
                        buf.data() + off);
                    if (e->Relationship == RelationProcessorCore) ++cores;
                    if (e->Size == 0) break;
                    off += e->Size;
                }
                if (cores > 0) f.physical_cores = cores;
            }
        }
    }

    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        f.ram_total_mb = ms.ullTotalPhys / (1024ull * 1024ull);
        f.ram_available_mb = ms.ullAvailPhys / (1024ull * 1024ull);
    }

    // VT-x/AMD-V exposed by the firmware hypervisor-present bit.
    f.virtualization_firmware =
        IsProcessorFeaturePresent(PF_VIRT_FIRMWARE_ENABLED) != 0;
    f.hyperv_running = registry_flag(HKEY_LOCAL_MACHINE,
                                     L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Virtualization",
                                     L"HyperVisorPresent");
    f.whpx_feature_installed = registry_flag(
        HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\OptionalFeatures",
        L"HypervisorPlatform");
    // WHPX is usable when the platform feature exists *and* a hypervisor runs.
    f.whpx_usable = f.whpx_feature_installed && (f.hyperv_running || f.virtualization_firmware);

    f.os_build = windows_build();

    GUID* scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) == ERROR_SUCCESS && scheme != nullptr) {
        // SCHEME_MIN is the well-known "High performance" GUID.
        static const GUID kHigh = {0x8c5e7fda, 0xe8a6, 0x4a96,
                                   {0x9a, 0x85, 0xa6, 0xe2, 0x3f, 0x4a, 0x9c, 0x9d}};
        f.high_performance_power_plan = IsEqualGUID(*scheme, kHigh) != 0;
        LocalFree(scheme);
    }

    SYSTEM_POWER_STATUS ps{};
    if (GetSystemPowerStatus(&ps)) f.on_battery = ps.ACLineStatus == 0;

    f.game_mode_enabled = registry_flag(
        HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", L"AutoGameModeEnabled");

    wchar_t exe_path[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
        ULARGE_INTEGER free_bytes{};
        std::wstring dir(exe_path);
        const auto slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) dir.resize(slash);
        if (GetDiskFreeSpaceExW(dir.c_str(), &free_bytes, nullptr, nullptr)) {
            f.free_disk_mb = free_bytes.QuadPart / (1024ull * 1024ull);
        }
    }

    probe_gpu(f);
    return f;
}

#else

HostFacts probe_host() {
    // Synthetic but plausible profile for development/CI on Linux/macOS.
    // The UI shows a "probe unavailable" banner when running_on_windows() is
    // false; this data never reaches a release build on Windows.
    HostFacts f;
    f.os_build = "22631";
    f.physical_cores = 4;
    f.logical_cores = 8;
    f.ram_total_mb = 8 * 1024;
    f.ram_available_mb = 5 * 1024;
    f.gpu = GpuVendor::Intel;
    f.gpu_name = "Synthetic Intel UHD (dev probe)";
    f.gpu_driver_version = "31.0.101.4502";
    f.virtualization_firmware = true;
    f.whpx_feature_installed = true;
    f.whpx_usable = true;
    f.hyperv_running = true;
    f.high_performance_power_plan = false;
    f.free_disk_mb = 40 * 1024;
    return f;
}

#endif

}  // namespace eum
