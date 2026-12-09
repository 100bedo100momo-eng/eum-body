// EUM Emulator - presets and host-aware clamping.
// SPDX-License-Identifier: Apache-2.0
#include "eum/config.hpp"

#include <algorithm>
#include <cmath>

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
    // On a 4-6 GB machine Android 11 still boots fine at 1792 MB, and that is
    // what keeps the *measured* total (guest + QEMU + GPU cache + UI) under 3 GB.
    if (p == Preset::Low && h.ram_total_mb <= 6 * 1024) c.ram_mb = 1792;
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
    const std::uint64_t overhead = 350 + static_cast<std::uint64_t>(c.ram_mb) / 12;
    const std::uint64_t gpu_cache = (c.preset == Preset::High) ? 640 : (c.preset == Preset::Balanced ? 384 : 200);
    const std::uint64_t ui = 200;
    return static_cast<std::uint64_t>(c.ram_mb) + overhead + gpu_cache + ui;
}

int estimate_fps_ceiling(const VmConfig& c, const HostFacts& h) {
    // Planning heuristic for *native x86_64* guests (decision C): no ARM
    // translation penalty, so the ceiling is dominated by guest CPU and the
    // host GPU. Deliberately conservative - it exists to warn users, not to
    // advertise.
    double score = 30.0;
    score += static_cast<double>(h.physical_cores) * 6.0;
    score += static_cast<double>(std::min<std::uint64_t>(h.ram_total_mb, 16 * 1024)) / 1024.0 * 3.0;
    switch (h.gpu) {
        case GpuVendor::Nvidia: score += 70.0; break;
        case GpuVendor::Amd: score += 62.0; break;
        case GpuVendor::Intel: score += 34.0; break;
        case GpuVendor::Microsoft: score += 8.0; break;
        case GpuVendor::Unknown: score += 18.0; break;
    }
    score *= 0.55;
    const double ref_pixels = 1280.0 * 720.0;
    const double pixels = static_cast<double>(c.width) * static_cast<double>(c.height);
    const double res_scale = std::pow(ref_pixels / std::max(1.0, pixels), 0.35);
    score *= std::clamp(res_scale, 0.50, 1.0);
    return static_cast<int>(std::clamp(score, 20.0, 240.0));
}

std::vector<GpuChoice> gpu_fallback_chain(const HostFacts& h, GfxApi preferred) {
    // Order matters: gfxstream+ANGLE is the only Windows-proven path, virgl is
    // the last resort. The chain is what the launcher walks when a VM fails to
    // bring up a GPU (driver crash, missing extension, black screen).
    std::vector<GpuChoice> chain;
    const auto add = [&](GfxApi api, DisplayBackend be, const char* en, const char* ar) {
        GpuChoice g;
        g.api = api;
        g.backend = be;
        g.reason_en = en;
        g.reason_ar = ar;
        chain.push_back(g);
    };

    if (preferred != GfxApi::Auto) {
        add(preferred, DisplayBackend::Gfxstream, "Explicitly selected by the user.", "اختيار المستخدم.");
    }
    switch (h.gpu) {
        case GpuVendor::Nvidia:
        case GpuVendor::Amd:
            add(GfxApi::Vulkan, DisplayBackend::Gfxstream, "Best driver quality on this vendor.",
                "أفضل جودة تعريفات على الكارت ده.");
            add(GfxApi::D3D11, DisplayBackend::Gfxstream, "ANGLE/D3D11 fallback.", "بديل ANGLE/D3D11.");
            break;
        default:
            add(GfxApi::D3D11, DisplayBackend::Gfxstream, "Most compatible path on Windows.",
                "أكثر مسار متوافق على ويندوز.");
            add(GfxApi::Vulkan, DisplayBackend::Gfxstream, "Try Vulkan if D3D11 shows artifacts.",
                "جرّب Vulkan لو ظهرت مشاكل في D3D11.");
            break;
    }
    add(GfxApi::OpenGL, DisplayBackend::Virgl, "Last resort: virglrenderer (lower GLES compatibility).",
        "آخر حل: virglrenderer (توافق أقل مع GLES).");
    return chain;
}

AbiReport check_guest_abi(std::string_view abilist, std::string_view native_bridge) {
    AbiReport r;
    r.native_bridge = std::string(native_bridge);

    bool x86 = false;
    bool arm = false;
    std::size_t start = 0;
    while (start <= abilist.size()) {
        const std::size_t comma = abilist.find(',', start);
        const std::string_view abi = abilist.substr(
            start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
        if (abi == "x86_64" || abi == "x86") x86 = true;
        if (abi == "arm64-v8a" || abi == "armeabi-v7a" || abi == "armeabi") arm = true;
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    r.x86_64 = x86;
    r.has_arm_abis = arm;

    if (!x86) {
        r.issues.push_back(err(
            "abi.no_x86_64",
            "Guest image has no x86/x86_64 ABI: nothing can run natively.",
            "صورة الأندرويد مفيهاش x86/x86_64: مفيش حاجة هتشتغل natively.",
            "Use an x86_64 system image (Android 9/11 x86_64).",
            "استخدم صورة x86_64 (أندرويد 9 أو 11 x86_64)."));
    }
    if (arm && !x86) {
        r.issues.push_back(err("abi.arm_only",
                               "ARM-only image: EUM does not ship ARM translation (decision C).",
                               "صورة ARM فقط: EUM مش بيوزّع ترجمة ARM (قرار ج).",
                               "Install an x86_64 build of the game, or use an image that already "
                               "contains a native bridge that you are licensed to use.",
                               "ثبّت نسخة x86_64 من اللعبة، أو استخدم صورة فيها native bridge مرخّص لك."));
    }
    if (!r.native_bridge.empty()) {
        r.issues.push_back(warn(
            "abi.bridge_present",
            "Image declares native bridge '" + r.native_bridge +
                "'. EUM does not redistribute it; ARM apps are unsupported here.",
            "الصورة بتحتوي native bridge '" + r.native_bridge +
                "'. EUM مش بيوزّعه؛ تطبيقات ARM غير مدعومة.",
            "Use x86_64 builds of your games.", "استخدم نسخ x86_64 من ألعابك."));
    }
    return r;
}

bool AbiReport::usable() const { return x86_64 && !has_blocking(issues); }

}  // namespace eum
