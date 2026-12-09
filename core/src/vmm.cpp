// EUM Emulator - QEMU plan builder.
// SPDX-License-Identifier: Apache-2.0
#include "eum/vmm.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <functional>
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

    // ---- Input: eum-input chardev -> virtio-input (no adb, no QMP) --------
    //
    // The chardev (qemu-patch/0001) owns the pipe and injects multitouch/key
    // events straight into QEMU's input core. It is *not* attached to the
    // device: virtio-multitouch-pci has no chardev property, and adding one
    // would mean patching hw/input for no benefit. The host is the pipe
    // *client*, so nothing is sent until the UI connects.
    plan.requires_patched_input = true;
    plan.input_pipe = pipe_name(c, "input");
    add(plan, "-chardev");
    add(plan, "eum-input,id=in0,path=" + plan.input_pipe + ",poll-us=250");
    add(plan, "-device");
    add(plan, "virtio-multitouch-pci");
    add(plan, "-device");
    add(plan, "virtio-keyboard-pci");
    plan.notes.push_back(note(
        "input.virtio",
        "Touch and keys injected through the eum-input chardev (24 byte packets, "
        "no adb and no QMP in the path).",
        "اللمس والمفاتيح بيتحقنوا عبر chardev اسمه eum-input (حزم 24 بايت، "
        "مفيش ADB ولا QMP في المسار)."));

    // ---- Networking: user-mode NAT; hostfwd is how APK installs reach adbd -
    plan.adb_port = 40000 + (std::max(0, c.instance_index) % 500) * 4 + 2;
    add(plan, "-netdev");
    add(plan, std::string("user,id=net0,hostfwd=tcp:127.0.0.1:") +
                  std::to_string(plan.adb_port) + "-:5555");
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

    // Quick Boot restore is done over QMP (stop -> loadvm -> cont) immediately
    // after launch, not with -loadvm on the command line. Two reasons:
    //   1. -loadvm makes QEMU exit if the snapshot is missing, so a stale
    //      metadata file would leave the user with a VM that refuses to start;
    //   2. only the QMP path can measure the restore time and report it
    //      honestly ("resumed in 3.2 s") instead of assuming it was fast.
    if (c.quickboot && c.snapshot_available) {
        plan.notes.push_back(note(
            "boot.quickboot",
            "Quick Boot: EUM restores the saved VM state over QMP right after launch "
            "(stop -> loadvm quickboot -> cont) and reports the measured resume time.",
            "الإقلاع السريع: EUM بيرجّع الحالة المحفوظة عبر QMP بعد التشغيل مباشرة "
            "(stop ← loadvm quickboot ← cont) وبيقول زمن الاستئناف الحقيقي."));
    } else if (c.quickboot) {
        plan.notes.push_back(note(
            "boot.cold",
            "Quick Boot is enabled but no valid snapshot matches this configuration: "
            "the first start is a cold boot (25-40 s), a snapshot is written on a clean exit.",
            "الإقلاع السريع مفعّل لكن مفيش snapshot مطابق للإعداد الحالي: أول تشغيل بارد (25-40 ثانية)، "
            "وبيتحفظ snapshot عند الخروج النظيف.",
            Severity::Warning));
    }

    // Control channel: TCP on loopback. `pipe:` is not a QMP transport in
    // QEMU 8.2 (only tcp:/unix:/stdio/vc/chardev=), and a tcp socket with
    // nowait is the one form that never blocks QEMU's startup waiting for us.
    plan.qmp_port = 40000 + (std::max(0, c.instance_index) % 500) * 4;
    add(plan, "-qmp");
    add(plan, std::string("tcp:127.0.0.1:") + std::to_string(plan.qmp_port) + ",server,nowait");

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

std::string QemuPlan::notes_text() const {
    std::string out;
    for (const auto& n : notes) {
        out += n.message_en;
        out += '\n';
    }
    return out;
}

std::string QemuPlan::summary_json() const {
    json::Value root = json::Value::object();
    root["exe"] = json::Value(exe);
    root["accel"] = json::Value(accel_key(accel));
    root["requires_emulator_fork"] = json::Value(requires_emulator_fork);
    root["requires_patched_audio"] = json::Value(requires_patched_audio);
    root["requires_patched_input"] = json::Value(requires_patched_input);
    root["qmp_port"] = json::Value(qmp_port);
    root["adb_port"] = json::Value(adb_port);
    root["input_pipe"] = json::Value(input_pipe);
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

namespace eum {

std::string config_hash(const VmConfig& c) {
    // Everything that ends up inside the saved guest/GPU state.
    std::ostringstream ss;
    ss << c.cores << '|' << c.ram_mb << '|' << c.width << 'x' << c.height << '@' << c.dpi << '|'
       << gfx_api_key(c.gfx_api) << '|' << (c.display == DisplayBackend::Gfxstream ? "gs" : "vg") << '|'
       << (c.vsync ? 1 : 0) << '|' << (c.audio ? 1 : 0) << '|' << c.image_base;
    const std::size_t h = std::hash<std::string>{}(ss.str());
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return std::string(buf);
}

std::string snapshot_meta_path(const VmConfig& c) { return overlay_path(c) + ".snapshot.json"; }

SnapshotMeta read_snapshot_meta(const VmConfig& c) {
    SnapshotMeta meta;
    std::ifstream in(snapshot_meta_path(c), std::ios::binary);
    if (!in) return meta;
    std::ostringstream ss;
    ss << in.rdbuf();
    const auto parsed = json::parse(ss.str());
    if (!parsed.ok || !parsed.value.is_object()) return meta;
    meta.config_hash = parsed.value.at("config_hash").as_string();
    meta.created_unix = static_cast<long long>(parsed.value.at("created_unix").as_number(0));
    meta.present = !meta.config_hash.empty();
    return meta;
}

bool write_snapshot_meta(const VmConfig& c) {
    json::Value v = json::Value::object();
    v["config_hash"] = json::Value(config_hash(c));
    v["created_unix"] = json::Value(static_cast<double>(std::time(nullptr)));
    v["cores"] = json::Value(c.cores);
    v["ram_mb"] = json::Value(c.ram_mb);
    v["gfx"] = json::Value(gfx_api_key(c.gfx_api));
    std::ofstream out(snapshot_meta_path(c), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << json::dump(v, true) << '\n';
    return out.good();
}

bool snapshot_usable(const VmConfig& c, std::string* why_not) {
    const SnapshotMeta meta = read_snapshot_meta(c);
    if (!meta.present) {
        if (why_not) *why_not = "no snapshot metadata";
        return false;
    }
    if (meta.config_hash != config_hash(c)) {
        if (why_not) *why_not = "snapshot was taken with a different configuration";
        return false;
    }
    return true;
}

void refresh_snapshot_state(VmConfig& c) { c.snapshot_available = snapshot_usable(c); }

}  // namespace eum
