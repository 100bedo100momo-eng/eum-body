// EUM Emulator - presets and host-aware clamping.
// SPDX-License-Identifier: Apache-2.0
#include "eum/config.hpp"

#include <algorithm>

namespace eum {
namespace {

Issue warn(std::string code, std::string en, std::string ar, std::string fix_en = {},
           std::string fix_ar = {}) {
    Issue i;
    i.severity = Severity::Warning;
    i.code = std::move(code);
    i.message_en = std::move(en);
    i.message_ar = std::move(ar);
    i.fix_en = std::move(fix_en);
    i.fix_ar = std::move(fix_ar);
    return i;
}

Issue err(std::string code, std::string en, std::string ar, std::string fix_en = {},
          std::string fix_ar = {}) {
    Issue i;
    i.severity = Severity::Error;
    i.code = std::move(code);
    i.message_en = std::move(en);
    i.message_ar = std::move(ar);
    i.fix_en = std::move(fix_en);
    i.fix_ar = std::move(fix_ar);
    return i;
}

}  // namespace

Preset preset_from_key(const std::string& k) {
    if (k == "low") return Preset::Low;
    if (k == "high") return Preset::High;
    return Preset::Balanced;
}

VmConfig make_config(const HostFacts& h, Preset p) {
    VmConfig c;
    c.preset = p;

    switch (p) {
        case Preset::Low:
            c.cores = 2;
            c.ram_mb = 2048;
            c.width = 1280;
            c.height = 720;
            c.dpi = 240;
            c.fps_cap = 30;
            break;
        case Preset::Balanced:
            c.cores = 4;
            c.ram_mb = 3072;
            c.width = 1600;
            c.height = 900;
            c.dpi = 240;
            c.fps_cap = 60;
            break;
        case Preset::High:
            c.cores = 6;
            c.ram_mb = 4096;
            c.width = 1920;
            c.height = 1080;
            c.dpi = 320;
            c.fps_cap = 90;
            break;
    }

    // Never hand the guest more than ~60% of RAM nor more vCPUs than physical
    // cores minus one: the host must keep a core for QEMU's IO thread, the
    // compositor and the input thread (input latency is what suffers first).
    const std::uint64_t ram_budget = (h.ram_available_mb * 60) / 100;
    c.cores = std::max(1, std::min(c.cores, h.physical_cores - 1));
    c.ram_mb = static_cast<int>(std::max<std::uint64_t>(1536, std::min<std::uint64_t>(
                                   static_cast<std::uint64_t>(c.ram_mb), ram_budget)));

    if (c.gfx_api == GfxApi::Auto) {
        switch (h.gpu) {
            case GpuVendor::Nvidia:
            case GpuVendor::Amd: c.gfx_api = GfxApi::Vulkan; break;  // best driver quality
            case GpuVendor::Intel: c.gfx_api = GfxApi::D3D11; break;  // ANGLE/D3D11 is the safe path
            default: c.gfx_api = GfxApi::D3D11; break;
        }
    }
    // gfxstream on Windows is proven with ANGLE; virgl is the fallback when the
    // gfxstream build is unavailable for the selected API.
    c.display = DisplayBackend::Gfxstream;
    c.audio_exclusive = false;
    return c;
}

std::vector<Issue> validate_config(const VmConfig& c, const HostFacts& h) {
    std::vector<Issue> out;

    if (!h.virtualization_firmware) {
        out.push_back(err("cfg.no_vmx", "Hardware virtualization is disabled in the firmware",
                          "الـ Virtualization مقفولة من الـ BIOS/UEFI",
                          "Enable VT-x (Intel) / SVM (AMD) in BIOS, then reboot.",
                          "فعّل VT-x أو SVM من الـ BIOS ثم أعد التشغيل."));
    }
    if (!h.whpx_usable) {
        out.push_back(err("cfg.no_whpx", "Windows Hypervisor Platform is not usable",
                          "منصة Windows Hypervisor غير مفعّلة أو غير متاحة",
                          "Enable the 'Windows Hypervisor Platform' optional feature.",
                          "فعّل ميزة Windows Hypervisor Platform من Windows Features."));
    }
    if (c.ram_mb > static_cast<int>(h.ram_available_mb)) {
        out.push_back(err("cfg.ram_over", "VM RAM exceeds currently available RAM",
                          "ذاكرة الـ VM أكبر من المتاح فعليًا",
                          "Close other apps or choose the Low preset.",
                          "اقفل البرامج التانية أو اختار Preset منخفض."));
    } else if (c.ram_mb * 100 / std::max<std::uint64_t>(1, h.ram_available_mb) > 70) {
        out.push_back(warn("cfg.ram_tight", "VM RAM is more than 70% of what is free now",
                           "ذاكرة الـ VM أكتر من 70% من المتاح حاليًا",
                           "Windows may start paging, which causes FPS stutter.",
                           "الويندوز ممكن يبدأ يستخدم الـ page file وتظهر تقطيعات."));
    }
    if (h.ram_total_mb <= 6 * 1024 && c.preset != Preset::Low) {
        out.push_back(warn("cfg.small_host", "On a 4-6 GB machine the Low preset is recommended",
                           "على جهاز 4-6 جيجا الأفضل تستخدم Preset منخفض",
                           "Balanced may cause paging and frame drops.",
                           "الـ Balanced ممكن يعمل تهنيج بسبب الـ paging."));
    }
    if (c.cores >= h.physical_cores && h.physical_cores <= 4) {
        out.push_back(warn("cfg.cores_all", "All physical cores are assigned to the VM",
                           "كل أنوية المعالج مخصصة للـ VM",
                           "Leave one core for the host input/render threads.",
                           "اترك نواة للهوست عشان الإدخال والرسم."));
    }
    if (c.fps_cap > 60 && c.preset != Preset::High) {
        out.push_back(warn("cfg.fps_high", "FPS cap above 60 on a non-High preset usually lowers average FPS",
                           "سقف FPS أعلى من 60 على Preset غير عالي بيقلل متوسط الـ FPS",
                           "Use 30/60 for Low/Balanced.", "استخدم 30 أو 60 للـ Low/Balanced."));
    }
    if (c.gfx_api == GfxApi::OpenGL && h.gpu == GpuVendor::Intel) {
        out.push_back(warn("cfg.gl_intel", "OpenGL on Intel Windows drivers is the least reliable path",
                           "OpenGL على تعريفات Intel أقل مسار موثوق",
                           "Prefer DirectX 11 (ANGLE) or Vulkan.", "استخدم DirectX 11 أو Vulkan."));
    }
    if (h.gpu == GpuVendor::Unknown) {
        out.push_back(warn("cfg.gpu_unknown", "GPU vendor not detected; using the safe D3D11 path",
                           "لم يتم التعرف على كارت الشاشة؛ سيتم استخدام D3D11 الآمن",
                           "Run Diagnostics to re-detect.", "شغّل التشخيص لإعادة الكشف."));
    }
    if (!h.high_performance_power_plan) {
        out.push_back(warn("cfg.power_plan", "Power plan is not 'High performance'",
                           "خطة الطاقة مش High performance",
                           "Windows may downclock the CPU mid-game.",
                           "الويندوز ممكن يقلل تردد المعالج أثناء اللعب."));
    }
    if (h.free_disk_mb < 8 * 1024) {
        out.push_back(err("cfg.disk", "Less than 8 GB free disk space",
                          "المساحة الفاضية أقل من 8 جيجا",
                          "Quick Boot snapshots and the overlay need room.",
                          "الـ snapshots والـ overlay محتاجين مساحة."));
    }
    if (c.ram_mb < 1024) {
        out.push_back(err("cfg.ram_low", "VM RAM below 1 GB cannot boot Android 11",
                          "ذاكرة أقل من 1 جيجا مش هتقدر تشغل أندرويد 11",
                          "Use at least 1536 MB.", "استخدم 1536 ميجا على الأقل."));
    }
    return out;
}

std::uint64_t estimate_total_mb(const VmConfig& c) {
    // Guest RAM + QEMU overhead + address space for the virtio-gpu blob cache +
    // ANGLE/gfxstream + a fixed host-side reserve (input ring, capture, UI).
    const std::uint64_t overhead = 420 + static_cast<std::uint64_t>(c.ram_mb) / 10;
    const std::uint64_t gpu_cache = (c.preset == Preset::High) ? 768 : (c.preset == Preset::Balanced ? 512 : 320);
    return static_cast<std::uint64_t>(c.ram_mb) + overhead + gpu_cache + 300;
}

int estimate_fps_ceiling(const VmConfig& c, const HostFacts& h) {
    // Planning heuristic calibrated on published emulator benchmarks:
    // ARM->x86 translation costs roughly 35-50% of native frame time.
    double score = 0.0;
    score += static_cast<double>(h.physical_cores) * 9.0;
    score += static_cast<double>(std::min<std::uint64_t>(h.ram_total_mb, 16384)) / 1024.0 * 6.0;
    switch (h.gpu) {
        case GpuVendor::Nvidia: score += 55.0; break;
        case GpuVendor::Amd: score += 48.0; break;
        case GpuVendor::Intel: score += 26.0; break;
        default: score += 12.0; break;
    }
    const double res_scale = 1280.0 * 720.0 / static_cast<double>(c.width * c.height);
    score *= std::clamp(res_scale, 0.35, 1.6);
    const int ceiling = static_cast<int>(std::clamp(score, 18.0, 144.0));
    return std::min(ceiling, c.fps_cap > 0 ? std::max(c.fps_cap, 15) : ceiling);
}

}  // namespace eum
