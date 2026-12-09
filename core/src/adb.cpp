// EUM Emulator - adb/APK install logic (no I/O, fully testable).
// SPDX-License-Identifier: Apache-2.0
#include "eum/adb.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace eum {
namespace adb {
namespace {

Outcome make(bool ok, Stage stage, std::string code, std::string en, std::string ar) {
    Outcome o;
    o.ok = ok;
    o.stage = stage;
    o.code = std::move(code);
    o.message_en = std::move(en);
    o.message_ar = std::move(ar);
    return o;
}

std::string lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool contains(std::string_view haystack, std::string_view needle) {
    return haystack.find(needle) != std::string_view::npos;
}

// Pulls INSTALL_FAILED_XYZ out of "Failure [INSTALL_FAILED_XYZ: reason]".
std::string extract_failure_code(std::string_view line) {
    const auto open = line.find('[');
    if (open == std::string_view::npos) return {};
    auto end = line.find(']', open);
    if (end == std::string_view::npos) end = line.size();
    std::string_view inside = line.substr(open + 1, end - open - 1);
    const auto colon = inside.find(':');
    if (colon != std::string_view::npos) inside = inside.substr(0, colon);
    while (!inside.empty() && (inside.back() == ' ' || inside.back() == '\r')) {
        inside.remove_suffix(1);
    }
    return std::string(inside);
}

}  // namespace

std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        const auto nl = text.find('\n', start);
        const std::size_t end = nl == std::string_view::npos ? text.size() : nl;
        out.emplace_back(text.substr(start, end - start));
        if (nl == std::string_view::npos) break;
        start = nl + 1;
    }
    return out;
}

std::string trim(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (begin < end && ws(text[begin])) ++begin;
    while (end > begin && ws(text[end - 1])) --end;
    return std::string(text.substr(begin, end - begin));
}

std::string serial_for(int port) { return "127.0.0.1:" + std::to_string(port); }

std::vector<std::string> devices_args() { return {"devices"}; }

std::vector<std::string> connect_args(int port) { return {"connect", serial_for(port)}; }

std::vector<std::string> disconnect_args(int port) { return {"disconnect", serial_for(port)}; }

std::vector<std::string> install_args(const std::string& serial, const std::string& apk,
                                      bool grant_permissions) {
    // -r: replace an existing install (keeps user data, which is what people
    //     expect when they re-install a modded build of the same game).
    // -g: grant all runtime permissions up front; without it the launcher has
    //     to prompt inside the guest, which is painful with touch mapping.
    // -t: allow test-only APKs, harmless for release builds.
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.push_back("-s");
        args.push_back(serial);
    }
    args.push_back("install");
    args.push_back("-r");
    args.push_back("-t");
    if (grant_permissions) args.push_back("-g");
    args.push_back(apk);
    return args;
}

std::vector<std::string> uninstall_args(const std::string& serial, const std::string& package) {
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.push_back("-s");
        args.push_back(serial);
    }
    args.push_back("uninstall");
    args.push_back(package);
    return args;
}

std::vector<std::string> list_packages_args(const std::string& serial, bool third_party_only) {
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.push_back("-s");
        args.push_back(serial);
    }
    args.push_back("shell");
    args.push_back("pm");
    args.push_back("list");
    args.push_back("packages");
    if (third_party_only) args.push_back("-3");
    return args;
}

std::vector<std::string> shell_args(const std::string& serial, const std::string& command) {
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.push_back("-s");
        args.push_back(serial);
    }
    args.push_back("shell");
    args.push_back(command);
    return args;
}

std::vector<std::string> pull_args(const std::string& serial, const std::string& remote,
                                   const std::string& local) {
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.push_back("-s");
        args.push_back(serial);
    }
    args.push_back("pull");
    args.push_back(remote);
    args.push_back(local);
    return args;
}

bool is_apk_path(std::string_view path) {
    if (path.empty() || path.size() > 4096) return false;
    if (path.front() == '-') return false;  // would be parsed as an adb flag
    for (char c : path) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc < 0x20 || uc == 0x7f) return false;  // control characters break argv
        if (c == '"') {
            // quotes are legal on NTFS but our quoting layer is the only thing
            // that should ever produce them; treat them as suspicious input.
            return false;
        }
    }
    if (path.size() < 5) return false;
    return lower(path.substr(path.size() - 4)) == ".apk";
}

std::string file_name(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

Outcome parse_connect(int exit_code, std::string_view output, int port) {
    const std::string detail = trim(output);
    const std::string target = serial_for(port);

    // Text first: adb's exit code for `connect` is inconsistent across
    // versions (0 on "refused" in some builds), the message is not.
    if (contains(detail, "connected to")) {
        Outcome o = make(true, Stage::Connecting, "ok", "Connected to the guest's adbd at " + target + ".",
                         "اتوصلنا بـ adbd بتاع الضيف على " + target + ".");
        o.detail = detail;
        return o;
    }
    if (contains(detail, "already connected")) {
        Outcome o = make(true, Stage::Connecting, "ok", "adbd was already connected.",
                         "الاتصال بـ adbd كان موجود بالفعل.");
        o.detail = detail;
        return o;
    }
    if (contains(detail, "unable to connect") || contains(detail, "cannot connect") ||
        contains(detail, "refused") || contains(detail, "Connection refused")) {
        Outcome o = make(false, Stage::Failed, "no-device",
                         "Could not reach adbd on " + target +
                             ". Is the VM running, and is service.adb.tcp.port=5555 set in the image?",
                         "مش قادرين نوصل لـ adbd على " + target +
                             ". الجهاز شغال؟ وهل service.adb.tcp.port=5555 مضبوط في الصورة؟");
        o.detail = detail;
        return o;
    }
    if (contains(detail, "unauthorized")) {
        Outcome o = make(false, Stage::Failed, "unauthorized",
                         "The guest has not authorised this host for debugging.",
                         "الضيف لسه مش مصرّح للجهاز ده بالتطوير (تأكيد USB debugging).");
        o.detail = detail;
        return o;
    }
    if (exit_code != 0) {
        Outcome o = make(false, Stage::Failed, "adb-failed",
                         "adb connect failed (exit " + std::to_string(exit_code) + ").",
                         "أمر adb connect فشل (خروج " + std::to_string(exit_code) + ").");
        o.detail = detail;
        return o;
    }
    Outcome o = make(false, Stage::Failed, "unknown",
                     "Unexpected answer from adb connect.", "رد غير متوقع من adb connect.");
    o.detail = detail;
    return o;
}

Outcome failure_from_code(std::string_view code) {
    const std::string c(code);

    if (c == "INSTALL_FAILED_NO_MATCHING_ABIS" || c == "INSTALL_FAILED_NO_MATCHING_ABI") {
        // This is the decision-"C" wall: we ship no ARM translation, so an
        // arm64-only APK cannot run. Say it plainly instead of "failed".
        return make(false, Stage::Failed, "no-matching-abis",
                    "This APK only contains ARM native code, and EUM runs x86_64 without an ARM "
                    "translator (decision C). It cannot be installed here.",
                    "الـ APK ده فيه كود ARM بس، وEUM بيشغّل x86_64 من غير مترجم ARM (قرار ج). "
                    "مش ممكن يتسطّب هنا.");
    }
    if (c == "INSTALL_FAILED_INSUFFICIENT_STORAGE") {
        return make(false, Stage::Failed, "storage",
                    "The guest ran out of storage. Grow the data image or free space in Android.",
                    "مساحة الضيف خلصت. كبّر قرص البيانات أو فضّي مساحة في أندرويد.");
    }
    if (c == "INSTALL_FAILED_VERSION_DOWNGRADE" || c == "INSTALL_FAILED_UPDATE_INCOMPATIBLE" ||
        c == "INSTALL_FAILED_ALREADY_EXISTS") {
        return make(false, Stage::Failed, "downgrade",
                    "An older or differently signed build of this app is already installed. "
                    "Uninstall it inside Android first.",
                    "فيه نسخة أقدم أو بتوقيع مختلف متسطّبة بالفعل. اعمل uninstall جوه أندرويد الأول.");
    }
    if (c == "INSTALL_PARSE_FAILED_NOT_APK" || c == "INSTALL_FAILED_INVALID_APK" ||
        c == "INSTALL_PARSE_FAILED_NO_CERTIFICATES" || c == "INSTALL_PARSE_FAILED_BAD_MANIFEST") {
        return make(false, Stage::Failed, "invalid-apk",
                    "The file is not a valid APK (corrupt download or split bundle).",
                    "الملف مش APK سليم (تنزيل ناقص أو حزمة split).");
    }
    if (c == "INSTALL_FAILED_USER_RESTRICTED") {
        return make(false, Stage::Failed, "restricted",
                    "Android blocked the install (\"Install unknown apps\" is off for this session).",
                    "أندرويد رفض التسطيب (خيار \"تسطيب تطبيقات مجهولة\" مقفول).");
    }
    if (c == "INSTALL_FAILED_OLDER_SDK") {
        return make(false, Stage::Failed, "sdk",
                    "The APK needs a newer Android than the image provides (API 30).",
                    "الـ APK محتاج أندرويد أحدث من الصورة (API 30).");
    }
    if (c == "INSTALL_FAILED_TEST_ONLY") {
        return make(false, Stage::Failed, "test-only",
                    "The APK is marked test-only and adb refused it.",
                    "الـ APK متعمول debug/test-only وأدب رفضه.");
    }
    if (c.empty()) {
        return make(false, Stage::Failed, "unknown", "The package manager reported a failure.",
                    "مدير الحزم رجّع فشل.");
    }
    return make(false, Stage::Failed, "install-failed",
                "The package manager rejected the APK (" + c + ").",
                "مدير الحزم رفض الـ APK (" + c + ").");
}

Outcome parse_install(int exit_code, std::string_view output) {
    const std::string detail = trim(output);

    // adb prints "Success" on its own line for a good install. Some adb
    // versions add a leading "Performing Streamed Install".
    if (contains(detail, "Success")) {
        Outcome o = make(true, Stage::Done, "ok", "APK installed.", "الـ APK اتسطّب.");
        o.detail = detail;
        return o;
    }

    const auto failure_pos = detail.find("Failure");
    if (failure_pos != std::string::npos) {
        Outcome o = failure_from_code(extract_failure_code(std::string_view(detail).substr(failure_pos)));
        o.detail = detail;
        return o;
    }

    if (exit_code == 0) {
        Outcome o = make(true, Stage::Done, "ok", "APK installed (no explicit confirmation from adb).",
                         "الـ APK اتسطّب (adb مأكدش صريح).");
        o.detail = detail;
        return o;
    }
    if (contains(detail, "no devices") || contains(detail, "device not found") ||
        contains(detail, "device offline")) {
        Outcome o = make(false, Stage::Failed, "no-device", "The VM is not reachable over adb anymore.",
                         "الجهاز مبقاش متاح على adb.");
        o.detail = detail;
        return o;
    }
    if (detail.empty()) {
        Outcome o = make(false, Stage::Failed, "adb-failed",
                         "adb exited with code " + std::to_string(exit_code) + " and said nothing.",
                         "adb خرج بكود " + std::to_string(exit_code) + " من غير أي رسالة.");
        o.detail = detail;
        return o;
    }
    Outcome o = make(false, Stage::Failed, "adb-failed", "adb install failed.", "أمر adb install فشل.");
    o.detail = detail;
    return o;
}

Outcome parse_uninstall(int exit_code, std::string_view output) {
    const std::string detail = trim(output);
    if (contains(detail, "Success") || exit_code == 0) {
        Outcome o = make(true, Stage::Done, "ok", "App removed.", "التطبيق اتشال.");
        o.detail = detail;
        return o;
    }
    Outcome o = make(false, Stage::Failed, "unknown", "adb uninstall failed.", "أمر adb uninstall فشل.");
    o.detail = detail;
    return o;
}

Outcome parse_devices(int exit_code, std::string_view output, int port) {
    const std::string detail = trim(output);
    const std::string target = serial_for(port);

    if (exit_code != 0) {
        Outcome o = make(false, Stage::Failed, "adb-failed", "adb devices failed.", "أمر adb devices فشل.");
        o.detail = detail;
        return o;
    }
    // Look for the exact serial as the first token of a line.
    for (const auto& line : split_lines(detail)) {
        const std::string t = trim(line);
        if (t.rfind(target, 0) == 0) {
            if (contains(t, "device")) {
                Outcome o = make(true, Stage::Connecting, "ok", "The guest is online.", "الضيف متاح.");
                o.detail = detail;
                return o;
            }
            Outcome o = make(false, Stage::Failed, "unauthorized",
                             "The guest is listed but not authorised.", "الضيف موجود بس مش مصرّح.");
            o.detail = detail;
            return o;
        }
    }
    Outcome o = make(false, Stage::Failed, "no-device", "No device at " + target + ".",
                     "مفيش جهاز على " + target + ".");
    o.detail = detail;
    return o;
}

std::vector<std::string> installed_packages(std::string_view pm_output) {
    std::vector<std::string> out;
    for (const auto& line : split_lines(pm_output)) {
        const std::string t = trim(line);
        constexpr std::string_view prefix = "package:";
        if (t.rfind(prefix, 0) == 0 && t.size() > prefix.size()) {
            out.push_back(t.substr(prefix.size()));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<std::string> new_packages(const std::vector<std::string>& before,
                                      const std::vector<std::string>& after) {
    std::vector<std::string> out;
    for (const auto& p : after) {
        if (!std::binary_search(before.begin(), before.end(), p)) out.push_back(p);
    }
    return out;
}

// ---------------------------------------------------------------------------
// split APK sets
// ---------------------------------------------------------------------------
SplitKind classify_split(const std::string& name, std::string* qualifier) {
    if (qualifier != nullptr) qualifier->clear();
    const std::string lower_name = lower(name);
    if (lower_name == "base.apk" || lower_name.rfind("split", 0) != 0) {
        return SplitKind::Base;
    }

    constexpr std::string_view kPrefix = "split_config.";
    if (lower_name.rfind(kPrefix, 0) != 0) {
        return SplitKind::Feature;  // split_feature_*.apk or anything else
    }

    const std::string rest = lower_name.substr(kPrefix.size());
    const auto dot = rest.rfind(".apk");
    const std::string q = dot == std::string::npos ? rest : rest.substr(0, dot);
    if (qualifier != nullptr) *qualifier = q;

    if (abi_is_arm(q) || abi_is_x86(q) || q == "mips" || q == "mips64") return SplitKind::Abi;
    if (q.size() > 3 && q.rfind("dpi") == q.size() - 3) return SplitKind::Density;
    if (q.size() >= 2 && q.size() <= 6 && q.find('_') == std::string::npos) return SplitKind::Language;
    return SplitKind::Unknown;
}

bool abi_is_arm(const std::string& qualifier) {
    const std::string q = lower(qualifier);
    return q == "arm64_v8a" || q == "arm64-v8a" || q == "armeabi_v7a" || q == "armeabi-v7a" ||
           q == "armeabi";
}

bool abi_is_x86(const std::string& qualifier) {
    const std::string q = lower(qualifier);
    return q == "x86_64" || q == "x86-64" || q == "x86";
}

bool SplitSet::add(const ApkEntry& entry, std::string* error) {
    const std::string name = file_name(entry.path);
    if (!is_apk_path(entry.path)) {
        if (error) *error = name + " is not an APK";
        return false;
    }
    for (const auto& existing : files) {
        if (existing.name == name) {
            if (error) *error = name + " is already in the set";
            return false;
        }
    }
    SplitFile file;
    file.entry = entry;
    file.name = name;
    file.kind = classify_split(name, &file.qualifier);
    files.push_back(file);
    return true;
}

bool SplitSet::valid(std::string* error) const {
    if (files.empty()) {
        if (error) *error = "the set is empty";
        return false;
    }
    int bases = 0;
    for (const auto& f : files) {
        if (f.kind == SplitKind::Base) ++bases;
        if (f.kind == SplitKind::Unknown) {
            if (error) *error = "cannot classify " + f.name;
            return false;
        }
    }
    if (bases != 1) {
        if (error) {
            *error = bases == 0 ? "no base.apk in the set"
                                : "more than one base APK in the set";
        }
        return false;
    }
    return true;
}

void SplitSet::resolve() {
    for (auto& f : files) {
        switch (f.kind) {
            case SplitKind::Base:
            case SplitKind::Density:
            case SplitKind::Language:
            case SplitKind::Feature:
                f.selected = true;
                break;
            case SplitKind::Abi:
                // Decision C: only x86/x86_64 native code can run here.
                f.selected = abi_is_x86(f.qualifier);
                break;
            case SplitKind::Unknown:
                f.selected = false;
                break;
        }
    }
}

long long SplitSet::total_bytes() const {
    long long sum = 0;
    for (const auto& f : files) sum += f.entry.size;
    return sum;
}

long long SplitSet::selected_bytes() const {
    long long sum = 0;
    for (const auto& f : files) {
        if (f.selected) sum += f.entry.size;
    }
    return sum;
}

std::vector<std::string> SplitSet::skipped_names() const {
    std::vector<std::string> out;
    for (const auto& f : files) {
        if (!f.selected) out.push_back(f.name);
    }
    return out;
}

std::string SplitSet::summary_en() const {
    std::string out = std::to_string(files.size()) + " APK(s), " +
                      std::to_string(selected_bytes() / 1024) + " KiB to push";
    const auto skipped = skipped_names();
    if (!skipped.empty()) out += " (" + std::to_string(skipped.size()) + " arm/unknown split(s) skipped)";
    return out;
}

// ---------------------------------------------------------------------------
// install session
// ---------------------------------------------------------------------------
std::vector<std::string> install_create_args(const std::string& serial, long long total_bytes,
                                             bool grant_permissions) {
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.push_back("-s");
        args.push_back(serial);
    }
    std::string cmd = "pm install-create -r -t -S " + std::to_string(total_bytes);
    if (grant_permissions) cmd += " -g";
    args.push_back("shell");
    args.push_back(cmd);
    return args;
}

std::vector<std::string> install_write_args(const std::string& serial, const std::string& session,
                                            const std::string& name, long long size) {
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.push_back("-s");
        args.push_back(serial);
    }
    // exec-in, not shell: it streams stdin as raw binary. `adb shell` rewrites
    // CR/LF on some Windows builds, which would corrupt the APK mid-transfer.
    args.push_back("exec-in");
    // The trailing "-" tells pm to read the APK from stdin; we stream the file
    // ourselves, which is what makes the progress bar honest.
    args.push_back("pm install-write -S " + std::to_string(size) + " " + session + " " + name + " -");
    return args;
}

std::vector<std::string> install_commit_args(const std::string& serial, const std::string& session) {
    std::vector<std::string> args;
    if (!serial.empty()) {
        args.push_back("-s");
        args.push_back(serial);
    }
    args.push_back("shell");
    args.push_back("pm install-commit " + session);
    return args;
}

std::string parse_install_session(const std::string& output) {
    // "Success: created install session [1234567]"
    const auto open = output.find('[');
    if (open == std::string::npos) return {};
    const auto close = output.find(']', open);
    if (close == std::string::npos) return {};
    std::string id = output.substr(open + 1, close - open - 1);
    id = trim(id);
    for (char c : id) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return {};
    }
    return id;
}

bool parse_install_commit(const std::string& output, std::string* failure_code) {
    if (failure_code != nullptr) failure_code->clear();
    if (output.find("Success") != std::string::npos &&
        output.find("Failure") == std::string::npos) {
        return true;
    }
    const auto failure = output.find("Failure");
    if (failure != std::string::npos) {
        if (failure_code != nullptr) {
            *failure_code = extract_failure_code(std::string_view(output).substr(failure));
            if (failure_code->empty()) *failure_code = "INSTALL_FAILED";
        }
        return false;
    }
    // No explicit verdict: treat a clean run with no output as success (older pm).
    return trim(output).empty();
}

InstallReport install_split(const std::string& serial, const std::vector<ApkEntry>& apks,
                            bool grant_permissions, const StreamFn& run,
                            const std::function<void(const InstallStep&)>& on_step) {
    InstallReport report;

    SplitSet set;
    std::string error;
    for (const auto& entry : apks) {
        if (!set.add(entry, &error)) {
            report.code = "invalid-set";
            report.message_en = "APK set is invalid: " + error;
            report.message_ar = "مجموعة الملفات غير صالحة: " + error;
            return report;
        }
    }
    if (!set.valid(&error)) {
        report.code = "invalid-set";
        report.message_en = "APK set is invalid: " + error;
        report.message_ar = "مجموعة الملفات غير صالحة: " + error;
        return report;
    }
    set.resolve();
    report.skipped = set.skipped_names();
    report.total_bytes = set.selected_bytes();

    std::vector<const SplitFile*> selected;
    for (const auto& f : set.files) {
        if (f.selected) selected.push_back(&f);
    }

    InstallStep step;
    step.total = report.total_bytes;
    step.label_en = "creating the install session";
    step.label_ar = "بنعمل جلسة تسطيب";
    if (on_step) on_step(step);

    const ProcessResult create =
        run(install_create_args(serial, report.total_bytes, grant_permissions), StreamOptions{});
    report.detail = create.output;
    if (!create.started) {
        report.code = "no-adb";
        report.message_en = "Could not run adb: " + create.error;
        report.message_ar = "مش قادرين نشغّل adb: " + create.error;
        return report;
    }
    const std::string session = parse_install_session(create.output);
    if (session.empty()) {
        std::string code;
        if (!parse_install_commit(create.output, &code)) {
            const Outcome mapped = failure_from_code(code);
            report.code = mapped.code;
            report.message_en = mapped.message_en;
            report.message_ar = mapped.message_ar;
            return report;
        }
        report.code = "no-session";
        report.message_en = "pm did not create an install session.";
        report.message_ar = "pm ماعملش جلسة تسطيب.";
        return report;
    }

    long long done = 0;
    for (std::size_t i = 0; i < selected.size(); ++i) {
        const SplitFile* file = selected[i];
        InstallStep write_step;
        write_step.index = static_cast<int>(i) + 1;
        write_step.done = done;
        write_step.total = report.total_bytes;
        write_step.label_en = "pushing " + file->name;
        write_step.label_ar = "بنرفع " + file->name;
        if (on_step) on_step(write_step);

        StreamOptions options;
        options.stdin_file = file->entry.path;
        const long long base = done;
        options.on_progress = [&](long long fed, long long) {
            if (!on_step) return;
            InstallStep p = write_step;
            p.done = base + fed;
            on_step(p);
        };
        options.timeout_ms = 300000;

        const ProcessResult written =
            run(install_write_args(serial, session, file->name, file->entry.size), options);
        done += file->entry.size;
        if (!written.started) {
            report.code = "no-adb";
            report.message_en = "Could not run adb: " + written.error;
            report.message_ar = "مش قادرين نشغّل adb: " + written.error;
            return report;
        }
        // `pm install-write` answers "Success: streamed N bytes"; anything else
        // means the split did not land, and a commit would then fail obscurely.
        if (written.output.find("Success") == std::string::npos) {
            std::string code;
            if (!parse_install_commit(written.output, &code)) {
                const Outcome mapped = failure_from_code(code);
                report.code = mapped.code;
                report.message_en = mapped.message_en;
                report.message_ar = mapped.message_ar;
                report.detail = written.output;
                return report;
            }
            report.code = "write";
            report.message_en = "pm refused the split " + file->name + ".";
            report.message_ar = "pm رفض الجزء " + file->name + ".";
            report.detail = written.output;
            return report;
        }
        report.written.push_back(file->name);
    }

    InstallStep commit_step;
    commit_step.index = static_cast<int>(selected.size()) + 1;
    commit_step.done = report.total_bytes;
    commit_step.total = report.total_bytes;
    commit_step.label_en = "committing";
    commit_step.label_ar = "بنأكد التسطيب";
    if (on_step) on_step(commit_step);

    const ProcessResult commit = run(install_commit_args(serial, session), StreamOptions{});
    report.detail = commit.output;
    std::string failure;
    if (!parse_install_commit(commit.output, &failure)) {
        const Outcome mapped = failure_from_code(failure);
        report.code = mapped.code;
        report.message_en = mapped.message_en;
        report.message_ar = mapped.message_ar;
        return report;
    }

    report.ok = true;
    report.code = "ok";
    report.message_en = "Installed " + std::to_string(report.written.size()) + " APK(s).";
    report.message_ar = "اتسطّب " + std::to_string(report.written.size()) + " ملف.";
    return report;
}

}  // namespace adb
}  // namespace eum
