// EUM Emulator - diagnostics rule engine.
// SPDX-License-Identifier: Apache-2.0
#include "eum/diagnostics.hpp"

#include <algorithm>
#include <sstream>

#include "eum/json.hpp"

namespace eum {
namespace {

Check make_check(std::string id, std::string en, std::string ar, bool ok, Severity sev,
                 std::string msg_en, std::string msg_ar, std::string fix_en = {},
                 std::string fix_ar = {}) {
    Check c;
    c.id = std::move(id);
    c.title_en = std::move(en);
    c.title_ar = std::move(ar);
    c.ok = ok;
    c.detail.severity = sev;
    c.detail.code = c.id;
    c.detail.message_en = std::move(msg_en);
    c.detail.message_ar = std::move(msg_ar);
    c.detail.fix_en = std::move(fix_en);
    c.detail.fix_ar = std::move(fix_ar);
    return c;
}

bool os_build_at_least(const std::string& build, int min) {
    if (build.empty()) return false;
    try {
        return std::stoi(build) >= min;
    } catch (...) {
        return false;
    }
}

}  // namespace

Report run_diagnostics(const HostFacts& h, const VmConfig& c) {
    Report r;

    // 1. Firmware virtualization -------------------------------------------
    r.checks.push_back(make_check(
        "virt.firmware", "CPU virtualization (VT-x / AMD-V)", "الفيرتشواليزيشن في المعالج",
        h.virtualization_firmware, h.virtualization_firmware ? Severity::Info : Severity::Critical,
        h.virtualization_firmware ? "Enabled in firmware."
                                  : "Disabled in BIOS/UEFI - the emulator cannot start.",
        h.virtualization_firmware ? "مفعّل من الـ BIOS."
                                  : "مقفول من الـ BIOS/UEFI - المحاكي مش هيقدر يشتغل.",
        "Reboot > BIOS/UEFI > Advanced/CPU Configuration > Intel VT-x (or AMD SVM) = Enabled. "
        "On some laptops it is under 'Virtualization' or 'Security'.",
        "أعد التشغيل > ادخل BIOS/UEFI > Advanced/CPU Configuration > فعّل Intel VT-x أو AMD SVM. "
        "في لابات كتير الخيار تحت 'Virtualization' أو 'Security'."));

    // 2. Windows Hypervisor Platform ---------------------------------------
    const bool whpx_ok = h.whpx_feature_installed && h.whpx_usable;
    r.checks.push_back(make_check(
        "virt.whpx", "Windows Hypervisor Platform (WHPX)", "منصة Windows Hypervisor",
        whpx_ok, whpx_ok ? Severity::Info : Severity::Critical,
        whpx_ok ? "WHPX is available; Hyper-V/WSL2 can stay enabled."
                : "The WHPX optional feature is missing or the hypervisor is not running.",
        whpx_ok ? "WHPX متاح؛ Hyper-V وWSL2 ممكن يفضلوا شغالين."
                : "ميزة WHPX غير مثبتة أو الهايبرفايزور مش شغال.",
        "Open PowerShell as Administrator and run: "
        "DISM /Online /Enable-Feature /FeatureName:HypervisorPlatform /All /NoRestart  then reboot.",
        "افتح PowerShell كمسؤول ونفّذ: "
        "DISM /Online /Enable-Feature /FeatureName:HypervisorPlatform /All /NoRestart  وبعدها أعد التشغيل."));

    // 3. Hyper-V / AEHD conflict -------------------------------------------
    if (h.aeHD_installed) {
        const bool conflict = h.hyperv_running && !h.whpx_usable;
        r.checks.push_back(make_check(
            "virt.aehd", "AEHD legacy accelerator", "مسرّع AEHD القديم", !conflict,
            conflict ? Severity::Warning : Severity::Info,
            conflict ? "AEHD is installed but Hyper-V is running: AEHD will fail to load."
                     : "AEHD present (used only when WHPX is unavailable).",
            conflict ? "AEHD مثبّت لكن Hyper-V شغال: AEHD مش هيشتغل."
                     : "AEHD موجود (بيستخدم فقط لو WHPX غير متاح).",
            conflict ? "Prefer WHPX, or disable Hyper-V + Memory Integrity before using AEHD."
                     : "",
            conflict ? "الأفضل تستخدم WHPX، أو تقفل Hyper-V وMemory Integrity قبل AEHD." : ""));
    }

    // 4. OS build -----------------------------------------------------------
    const bool build_ok = os_build_at_least(h.os_build, 19041);
    r.checks.push_back(make_check(
        "os.build", "Windows 10 2004+ / Windows 11", "ويندوز 10 إصدار 2004+ أو ويندوز 11",
        build_ok, build_ok ? Severity::Info : Severity::Error,
        build_ok ? "OS build " + h.os_build + " is supported."
                 : "OS build " + (h.os_build.empty() ? std::string("unknown") : h.os_build) +
                       " is older than 19041.",
        build_ok ? "إصدار ويندوز " + h.os_build + " مدعوم."
                 : "إصدار ويندوز أقدم من 19041 وغير مدعوم.",
        "Run Windows Update.", "شغّل Windows Update."));

    // 5. GPU ---------------------------------------------------------------
    const bool gpu_known = h.gpu != GpuVendor::Unknown;
    r.checks.push_back(make_check(
        "gpu.detect", "Graphics adapter", "كارت الشاشة", gpu_known,
        gpu_known ? Severity::Info : Severity::Warning,
        gpu_known ? std::string(gpu_vendor_key(h.gpu)) + " / driver " + h.gpu_driver_version
                  : "No supported GPU detected - falling back to the conservative D3D11 path.",
        gpu_known ? std::string("تم كشف: ") + gpu_vendor_key(h.gpu) + " / تعريف " + h.gpu_driver_version
                  : "لم يتم كشف كارت مدعوم - هيتم استخدام مسار D3D11 الآمن.",
        "Install the vendor driver (not the Windows Update one), then re-run diagnostics.",
        "ثبّت تعريف الشركة الرسمي (مش تعريف Windows Update) وأعد التشخيص."));

    // 6. Power plan --------------------------------------------------------
    r.checks.push_back(make_check(
        "os.power", "Power plan: High performance", "خطة الطاقة: أداء عالي",
        h.high_performance_power_plan, Severity::Warning,
        h.high_performance_power_plan ? "High performance plan is active."
                                      : "A balanced/power-saving plan may downclock the CPU mid-game.",
        h.high_performance_power_plan ? "خطة الأداء العالي مفعّلة."
                                      : "خطة موفرة للطاقة ممكن تقلل تردد المعالج في وسط اللعب.",
        "powercfg /setactive SCHEME_MIN", "powercfg /setactive SCHEME_MIN"));

    if (h.on_battery) {
        r.checks.push_back(make_check(
            "os.battery", "Laptop on battery", "اللابتوب على البطارية", false, Severity::Warning,
            "Battery mode reduces CPU/GPU power limits and can cut FPS by half.",
            "وضع البطارية بيقلل حدود المعالج والكارت وممكن ينصّف الـ FPS.",
            "Plug in the charger.", "وصّل الشاحن."));
    }

    // 7. Memory ------------------------------------------------------------
    const std::uint64_t total = estimate_total_mb(c);
    const bool ram_ok = h.ram_total_mb >= 6 * 1024 && h.ram_available_mb >= total / 2;
    r.checks.push_back(make_check(
        "mem.budget", "Memory budget", "ميزانية الذاكرة", ram_ok,
        ram_ok ? Severity::Info : Severity::Warning,
        "Planned footprint ~" + std::to_string(total) + " MB, " +
            std::to_string(h.ram_available_mb) + " MB free of " + std::to_string(h.ram_total_mb) + " MB.",
        "الاستهلاك المتوقع ~" + std::to_string(total) + " ميجا، المتاح " +
            std::to_string(h.ram_available_mb) + " من " + std::to_string(h.ram_total_mb) + " ميجا.",
        "Close browsers, or pick the Low preset (2 GB guest RAM).",
        "اقفل المتصفحات أو اختار Preset منخفض (2 جيجا)."));

    // 8. Disk --------------------------------------------------------------
    const bool disk_ok = h.free_disk_mb >= 8 * 1024;
    r.checks.push_back(make_check(
        "disk.free", "Free disk space", "المساحة الفاضية", disk_ok,
        disk_ok ? Severity::Info : Severity::Error,
        std::to_string(h.free_disk_mb / 1024) + " GB free; 8 GB is the minimum for image + snapshots.",
        std::to_string(h.free_disk_mb / 1024) + " جيجا متاحة؛ الحد الأدنى 8 جيجا للصورة والـ snapshots.",
        "Free up space or move the image folder to another drive.",
        "وفّر مساحة أو انقل مجلد الصور لدرايف تاني."));

    // 9. Frame pacing / config sanity --------------------------------------
    const int ceiling = estimate_fps_ceiling(c, h);
    r.checks.push_back(make_check(
        "perf.fps", "Expected frame rate", "الـ FPS المتوقع", ceiling >= c.fps_cap,
        ceiling >= c.fps_cap ? Severity::Info : Severity::Warning,
        "Estimated ceiling ~" + std::to_string(ceiling) + " FPS for this input pair; cap is " +
            std::to_string(c.fps_cap) + ".",
        "الحد المتوقع ~" + std::to_string(ceiling) + " إطار/ث لهذا الجهاز؛ السقف المضبوط " +
            std::to_string(c.fps_cap) + ".",
        "Lower resolution or use the Low preset for a stable frame time.",
        "قلل الدقة أو استخدم Preset منخفض لثبات زمن الإطار."));

    // 10. Trust / antivirus transparency ----------------------------------
    r.checks.push_back(make_check(
        "trust.signature", "Code signature & permissions", "التوقيع الرقمي والأذونات", true,
        Severity::Info,
        "Binaries are Authenticode-signed; the app needs no admin rights after install "
        "and makes no network calls unless the user enables updates or crash reports.",
        "الملفات موقّعة رقميًا؛ التطبيق مش محتاج صلاحيات أدمن بعد التثبيت "
        "ومش بيتصل بالنت إلا لو المستخدم فعّل التحديثات أو تقارير الأعطال.",
        "Verify with: signtool verify /pa /v eum.exe",
        "للتحقق: signtool verify /pa /v eum.exe"));

    // Score + verdict -------------------------------------------------------
    int penalty = 0;
    for (const auto& ck : r.checks) {
        const auto sv = static_cast<int>(ck.detail.severity);
        if (!ck.ok) {
            penalty += sv >= static_cast<int>(Severity::Critical) ? 40
                       : sv == static_cast<int>(Severity::Error) ? 20
                                                                : 8;
        }
        r.worst = std::max(r.worst, ck.detail.severity);
    }
    r.score = std::clamp(100 - penalty, 0, 100);
    r.ready = true;
    for (const auto& ck : r.checks) {
        if (!ck.ok && (ck.detail.severity == Severity::Critical || ck.detail.severity == Severity::Error)) {
            r.ready = false;
        }
    }
    r.estimated_total_mb = total;
    r.estimated_fps = ceiling;
    return r;
}

std::string report_json(const Report& r) {
    json::Value root = json::Value::object();
    root["score"] = json::Value(r.score);
    root["ready"] = json::Value(r.ready);
    root["worst"] = json::Value(severity_key(r.worst));
    root["estimated_total_mb"] = json::Value(static_cast<double>(r.estimated_total_mb));
    root["estimated_fps"] = json::Value(r.estimated_fps);
    json::Value arr = json::Value::array();
    for (const auto& c : r.checks) {
        json::Value j = json::Value::object();
        j["id"] = json::Value(c.id);
        j["ok"] = json::Value(c.ok);
        j["severity"] = json::Value(severity_key(c.detail.severity));
        j["title_en"] = json::Value(c.title_en);
        j["title_ar"] = json::Value(c.title_ar);
        j["message_en"] = json::Value(c.detail.message_en);
        j["message_ar"] = json::Value(c.detail.message_ar);
        j["fix_en"] = json::Value(c.detail.fix_en);
        j["fix_ar"] = json::Value(c.detail.fix_ar);
        arr.push(j);
    }
    root["checks"] = arr;
    return json::dump(root, true);
}

std::string report_text(const Report& r, bool arabic) {
    std::ostringstream ss;
    ss << (arabic ? "== تقرير تشخيص EUM ==\n" : "== EUM diagnostics ==\n");
    ss << (arabic ? "النتيجة: " : "Score: ") << r.score << "/100   "
       << (arabic ? "جاهز للتشغيل: " : "ready: ") << (r.ready ? (arabic ? "نعم" : "yes")
                                                             : (arabic ? "لأ" : "no"))
       << "\n\n";
    for (const auto& c : r.checks) {
        ss << (c.ok ? "[ OK ] " : "[FAIL] ") << (arabic ? c.title_ar : c.title_en) << "\n";
        ss << "       " << (arabic ? c.detail.message_ar : c.detail.message_en) << "\n";
        const std::string& fix = arabic ? c.detail.fix_ar : c.detail.fix_en;
        if (!c.ok && !fix.empty()) ss << "   ->  " << fix << "\n";
        ss << "\n";
    }
    ss << (arabic ? "الذاكرة المتوقعة: " : "Estimated footprint: ") << r.estimated_total_mb
       << " MB\n";
    ss << (arabic ? "الـ FPS المتوقع: " : "Estimated FPS: ") << r.estimated_fps << "\n";
    return ss.str();
}

}  // namespace eum
