// EUM Emulator - host facts, VM configuration and presets.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "eum/issue.hpp"

namespace eum {

enum class Preset { Low, Balanced, High };
enum class GfxApi { Auto, D3D11, Vulkan, OpenGL };
enum class DisplayBackend { Gfxstream, Virgl };
enum class GpuVendor { Unknown, Nvidia, Amd, Intel, Microsoft };

inline const char* preset_key(Preset p) {
    switch (p) {
        case Preset::Low: return "low";
        case Preset::Balanced: return "balanced";
        case Preset::High: return "high";
    }
    return "balanced";
}
Preset preset_from_key(const std::string& k);

inline const char* gfx_api_key(GfxApi a) {
    switch (a) {
        case GfxApi::Auto: return "auto";
        case GfxApi::D3D11: return "d3d11";
        case GfxApi::Vulkan: return "vulkan";
        case GfxApi::OpenGL: return "opengl";
    }
    return "auto";
}

inline const char* gpu_vendor_key(GpuVendor v) {
    switch (v) {
        case GpuVendor::Nvidia: return "nvidia";
        case GpuVendor::Amd: return "amd";
        case GpuVendor::Intel: return "intel";
        case GpuVendor::Microsoft: return "microsoft";
        case GpuVendor::Unknown: break;
    }
    return "unknown";
}

// Everything the platform probe reports about the machine. Kept as plain data
// so the decision logic is unit-testable without a Windows box.
struct HostFacts {
    std::string os_build;          // e.g. "22631"
    int physical_cores = 4;
    int logical_cores = 8;
    std::uint64_t ram_total_mb = 8 * 1024;
    std::uint64_t ram_available_mb = 4 * 1024;
    GpuVendor gpu = GpuVendor::Unknown;
    std::string gpu_name;
    std::string gpu_driver_version;
    bool virtualization_firmware = true;  // VT-x/AMD-V enabled in BIOS
    bool whpx_feature_installed = false;
    bool whpx_usable = false;             // feature on + hypervisor running
    bool hyperv_running = false;
    bool aeHD_installed = false;
    bool acpi_thermal_zone = true;
    bool high_performance_power_plan = false;
    bool on_battery = false;
    bool game_mode_enabled = true;
    std::uint64_t free_disk_mb = 20 * 1024;
};

struct VmConfig {
    Preset preset = Preset::Balanced;
    int cores = 4;
    int ram_mb = 3072;
    int width = 1280;
    int height = 720;
    int dpi = 240;
    int fps_cap = 60;
    GfxApi gfx_api = GfxApi::Auto;
    DisplayBackend display = DisplayBackend::Gfxstream;
    bool vsync = false;
    bool audio = true;
    bool audio_exclusive = false;
    bool quickboot = true;
    bool high_priority = true;
    int instance_index = 0;
    std::string instance_name = "main";
    std::string image_base;        // base system qcow2 (read-only backing file)
    std::string overlay_dir;
    std::string shared_dir;
    std::string pipe_prefix = "eum";
    // Set by the launcher after checking the snapshot metadata; build_plan only
    // tells the launcher to restore over QMP (otherwise it cold boots).
    bool snapshot_available = false;
};

// Applies preset defaults, clamps to the host (cores/RAM) and resolves
// "Auto" graphics API from the GPU vendor + available backends.
VmConfig make_config(const HostFacts& h, Preset p);

std::vector<Issue> validate_config(const VmConfig& c, const HostFacts& h);

// Naive but useful planning number for the diagnostics page: VM RAM + QEMU
// overhead + gfxstream/ANGLE + host side buffers.
std::uint64_t estimate_total_mb(const VmConfig& c);

// Ordered list of graphics backends to try, best first, with the reason for
// each step. Decision "C": we only target hosts with working GPU acceleration,
// so the chain always ends with the software-safe entry rather than failing.
struct GpuChoice {
    GfxApi api = GfxApi::D3D11;
    DisplayBackend backend = DisplayBackend::Gfxstream;
    std::string reason_en;
    std::string reason_ar;
};
std::vector<GpuChoice> gpu_fallback_chain(const HostFacts& h, GfxApi preferred = GfxApi::Auto);

// Guest ABI gate. Decision "C" (docs/01): EUM ships no ARM translation, so an
// image/APK that cannot run x86_64 natively is a hard stop with an explanation
// instead of a mysterious crash or a 3 fps experience.
struct AbiReport {
    bool x86_64 = false;
    bool has_arm_abis = false;
    std::string native_bridge;
    std::vector<Issue> issues;
    bool usable() const;
};
AbiReport check_guest_abi(std::string_view abilist, std::string_view native_bridge);

// Expected steady-state frame rate ceiling for a given preset on this host.
// Deliberately pessimistic: it is a *planning* estimate used to warn the user,
// not a benchmark result.
int estimate_fps_ceiling(const VmConfig& c, const HostFacts& h);

}  // namespace eum
