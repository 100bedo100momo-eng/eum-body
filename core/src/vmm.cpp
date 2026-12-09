// EUM Emulator - QEMU plan builder.
// SPDX-License-Identifier: Apache-2.0
#include "eum/vmm.hpp"

#include <algorithm>
#include <sstream>

#include "eum/json.hpp"

namespace eum {
namespace {

Issue note(std::string code, std::string en, std::string ar, Severity sev = Severity::Info) {
    Issue i;
    i.severity = sev;
    i.code = std::move(code);
    i.message_en = std::move(en);
    i.message_ar = std::move(ar);
    return i;
}

std::string quote(const std::string& s) {
    if (s.find_first_of(" \t\"") == std::string::npos) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else out += c;
    }
    out += '"';
    return out;
}

void add(QemuPlan& plan, std::string arg) { plan.args.push_back(std::move(arg)); }

}  // namespace

Accel choose_accel(const HostFacts& h, std::vector<Issue>* notes) {
    if (h.whpx_usable) {
        if (notes) {
            notes->push_back(note("accel.whpx",
                                  "Using WHPX: coexists with Hyper-V, WSL2, Docker and Memory Integrity.",
                                  "بنستخدم WHPX: بيتعايش مع Hyper-V وWSL2 وDocker وMemory Integrity."));
        }
        return Accel::Whpx;
    }
    if (h.aeHD_installed && !h.hyperv_running) {
        if (notes) {
            notes->push_back(note("accel.aehd",
                                  "WHPX unavailable, falling back to AEHD (faster, but requires Hyper-V off).",
                                  "WHPX غير متاح، بنرجع لـ AEHD (أسرع لكن يحتاج إيقاف Hyper-V).",
                                  Severity::Warning));
        }
        return Accel::AeHD;
    }
    if (notes) {
        notes->push_back(note("accel.tcg",
                              "No hardware acceleration available: software emulation will be far too slow for games.",
                              "مفيش تسريع عتاد متاح: المحاكاة البرمجية أبطأ بكتير من إنها تشغل الألعاب.",
                              Severity::Critical));
    }
    return Accel::Tcg;
}

std::string overlay_path(const VmConfig& c) {
    std::ostringstream ss;
    ss << (c.overlay_dir.empty() ? std::string(".") : c.overlay_dir) << "/" << c.instance_name << "."
       << c.instance_index << ".qcow2";
    return ss.str();
}

std::string pipe_name(const VmConfig& c, const char* kind) {
    std::ostringstream ss;
    ss << "\\\\.\\pipe\\" << c.pipe_prefix << "-" << kind << "-" << c.instance_name << "-"
       << c.instance_index;
    return ss.str();
}

QemuPlan build_plan(const VmConfig& c, const HostFacts& h) {
    QemuPlan plan;
    plan.exe = "qemu-system-x86_64.exe";
    plan.accel = choose_accel(h, &plan.notes);

    add(plan, "-name");
    add(plan, "EUM:" + c.instance_name);

    // q35 + no legacy devices: less guest kernel work during boot.
    add(plan, "-machine");
    add(plan, "q35,usb=off,vmport=off,smm=off");
    add(plan, "-accel");
    add(plan, std::string(accel_key(plan.accel)));

    // WHPX does not expose the host CPU model verbatim; "max" gives the widest
    // feature set the hypervisor accepts (AVX2 matters for the ARM translator).
    add(plan, "-cpu");
    add(plan, "max");
    add(plan, "-smp");
    add(plan, std::to_string(c.cores) + ",cores=" + std::to_string(c.cores) + ",threads=1,sockets=1");
    add(plan, "-m");
    add(plan, std::to_string(c.ram_mb));
    add(plan, "-overcommit");
    add(plan, "mem-lock=off");

    // ---- Storage: read-only base image + per-instance qcow2 overlay ---------
    const std::string base = c.image_base.empty() ? "system.img" : c.image_base;
    add(plan, "-drive");
    add(plan, "file=" + base + ",if=none,id=sysbase,format=qcow2,read-only=on,cache=none,discard=unmap");
    add(plan, "-drive");
    add(plan, "file=" + overlay_path(c) +
                  ",if=none,id=sys,format=qcow2,cache=writeback,discard=unmap," +
                  "backing=" + base);
    add(plan, "-device");
    add(plan, "virtio-blk-pci,drive=sys,bootindex=1,num-queues=" + std::to_string(std::min(4, c.cores)));

    // ---- Graphics ----------------------------------------------------------
    if (c.display == DisplayBackend::Gfxstream) {
        plan.requires_emulator_fork = true;
        add(plan, "-device");
        add(plan, "virtio-gpu-pci,id=gpu0,blob=true,hostmem=512M");
        // Renders on the host through ANGLE; the guest only sees GLES/Vulkan
        // command streams, so the game's textures never leave the GPU.
        add(plan, "-gpu");
        add(plan, std::string("host,api=") + gfx_api_key(c.gfx_api));
        add(plan, "-display");
        add(plan, "none");
        plan.notes.push_back(note(
            "gfx.gfxstream",
            "gfxstream + ANGLE on the host (requires the Android-emulator QEMU fork).",
            "gfxstream مع ANGLE على الهوست (يحتاج نسخة QEMU الخاصة بمحاكي أندرويد)."));
    } else {
        plan.requires_emulator_fork = false;
        add(plan, "-device");
        add(plan, "virtio-vga-gl,id=gpu0");
        add(plan, "-display");
        add(plan, "sdl,gl=on");
        plan.notes.push_back(note(
            "gfx.virgl",
            "virglrenderer path: works with vanilla QEMU, lower compatibility with modern GLES.",
            "مسار virglrenderer: يشتغل مع QEMU العادي، لكن التوافق مع GLES الحديث أقل.",
            Severity::Warning));
    }
    if (c.vsync) {
        add(plan, "-global");
        add(plan, "virtio-gpu-pci.vsync=on");  // honoured by the fork
    }

    // ---- Audio: WASAPI low latency, dsound only as a last resort ----------
    if (c.audio) {
        plan.requires_patched_audio = true;
        add(plan, "-audiodev");
        add(plan, std::string("wasapi,id=aud0,exclusive=") + (c.audio_exclusive ? "on" : "off") +
                      ",buffer-ms=10");
        add(plan, "-device");
        add(plan, "intel-hda");
        add(plan, "-device");
        add(plan, "hda-duplex,audiodev=aud0");
        plan.notes.push_back(note("audio.wasapi",
                                  "WASAPI backend (patched into QEMU): 10 ms host buffer, clocked by audio.",
                                  "خلفية WASAPI (مضافة لـ QEMU): بافر 10 مللي، والساعة متزامنة مع الصوت."));
    }

    // ---- Input: shared-memory ring -> virtio-multitouch (no adb) ----------
    plan.requires_patched_input = true;
    add(plan, "-chardev");
    add(plan, "pipe,id=in0,path=" + pipe_name(c, "input"));
    add(plan, "-device");
    add(plan, "virtio-multitouch-pci,chardev=in0");
    plan.notes.push_back(note(
        "input.virtio",
        "Touch injected through virtio-input from shared memory; adb is never in the path.",
        "اللمس بيتحقن عبر virtio-input من ذاكرة مشتركة؛ مفيش ADB في المسار."));

    // ---- Networking: user-mode NAT, adb forward only for diagnostics ------
    add(plan, "-netdev");
    add(plan, "user,id=net0,hostfwd=tcp:127.0.0.1:5585-:5555");
    add(plan, "-device");
    add(plan, "virtio-net-pci,netdev=net0,mq=on,vectors=8");

    // ---- Shared folder (9p): file transfer without adb --------------------
    if (!c.shared_dir.empty()) {
        add(plan, "-virtfs");
        add(plan, "local,path=" + c.shared_dir + ",mount_tag=hostshare,security_model=none,multidevs=remap");
        plan.notes.push_back(note("fs.shared",
                                  "Shared folder uses 9p: fine for file drops, not for databases.",
                                  "المجلد المشترك بيستخدم 9p: مناسب لنقل الملفات فقط."));
    }

    add(plan, "-device");
    add(plan, "virtio-rng-pci");
    add(plan, "-no-reboot");
    add(plan, "-rtc");
    add(plan, "base=utc,clock=host");

    if (c.quickboot) {
        add(plan, "-loadvm");
        add(plan, "quickboot");
        plan.notes.push_back(note(
            "boot.quickboot",
            "Quick Boot: resumes the saved VM state (skips Android boot). Only valid if the snapshot exists.",
            "الإقلاع السريع: بيكمل من حالة محفوظة (بدون إقلاع أندرويد كامل). لازم يكون فيه snapshot موجود.",
            Severity::Info));
    }

    add(plan, "-qmp");
    add(plan, "pipe:" + pipe_name(c, "qmp"));

    if (c.high_priority) {
        plan.notes.push_back(note(
            "sched.priority",
            "Launcher sets QEMU to ABOVE_NORMAL and its IO/input threads to TIME_CRITICAL.",
            "المشغّل بيرفع أولوية QEMU لـ ABOVE_NORMAL وخيوط الإدخال لـ TIME_CRITICAL."));
    }
    return plan;
}

std::string QemuPlan::command_line() const {
    std::ostringstream ss;
    ss << quote(exe);
    for (const auto& a : args) ss << ' ' << quote(a);
    return ss.str();
}

std::string QemuPlan::summary_json() const {
    json::Value root = json::Value::object();
    root["exe"] = json::Value(exe);
    root["accel"] = json::Value(accel_key(accel));
    root["requires_emulator_fork"] = json::Value(requires_emulator_fork);
    root["requires_patched_audio"] = json::Value(requires_patched_audio);
    root["requires_patched_input"] = json::Value(requires_patched_input);
    json::Value arr = json::Value::array();
    for (const auto& a : args) arr.push(json::Value(a));
    root["args"] = arr;
    json::Value notes = json::Value::array();
    for (const auto& n : this->notes) {
        json::Value j = json::Value::object();
        j["code"] = json::Value(n.code);
        j["severity"] = json::Value(severity_key(n.severity));
        j["en"] = json::Value(n.message_en);
        j["ar"] = json::Value(n.message_ar);
        notes.push(j);
    }
    root["notes"] = notes;
    return json::dump(root, true);
}

}  // namespace eum
