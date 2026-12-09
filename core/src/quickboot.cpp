// EUM Emulator - Quick Boot policy and command sequence.
// SPDX-License-Identifier: Apache-2.0
#include "eum/quickboot.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace eum {
namespace quickboot {
namespace {

SaveReport fail(const std::string& code, const std::string& en, const std::string& ar,
                const std::string& detail, long long duration_ms) {
    SaveReport r;
    r.result = Result::Failed;
    r.code = code;
    r.message_en = en;
    r.message_ar = ar;
    r.detail = detail;
    r.duration_ms = duration_ms;
    return r;
}

std::string trim(const std::string& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    auto ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (b < e && ws(s[b])) ++b;
    while (e > b && ws(s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

}  // namespace

long long now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string savevm_hmp(const std::string& tag) { return "savevm " + tag; }

std::string delvm_hmp(const std::string& tag) { return "delvm " + tag; }

std::string info_snapshots_hmp() { return "info snapshots"; }

bool hmp_looks_failed(const std::string& output) {
    const std::string text = lower(output);
    // Real strings produced by QEMU's savevm path:
    //   "Error: no such snapshot"
    //   "Error while writing VM state: ..."
    //   "Device 'ide0-hd0' is writable but does not support snapshots"
    //   "savevm: No block device can accept snapshots"
    //   "Snapshot 'quickboot' does not exist"
    static const char* const kMarkers[] = {
        "error", "does not support snapshot", "no block device", "does not exist",
        "failed", "not found", "cannot", "unable",
    };
    for (const char* marker : kMarkers) {
        if (text.find(marker) != std::string::npos) return true;
    }
    return false;
}

std::vector<std::string> parse_snapshot_tags(const std::string& info_output) {
    std::vector<std::string> tags;
    // "info snapshots" lists:  ID  TAG  VM SIZE  DATE  VM CLOCK
    // followed by lines like:   1   quickboot  2.0G  2026-01-01 12:00:00  00:01:23.45
    bool in_table = false;
    std::size_t start = 0;
    while (start <= info_output.size()) {
        const auto nl = info_output.find('\n', start);
        const std::size_t end = nl == std::string::npos ? info_output.size() : nl;
        const std::string line = info_output.substr(start, end - start);
        start = (nl == std::string::npos) ? info_output.size() + 1 : nl + 1;

        const std::string t = trim(line);
        if (t.empty()) continue;
        if (!in_table) {
            if (t.rfind("ID", 0) == 0 && t.find("TAG") != std::string::npos) in_table = true;
            continue;
        }
        // First token is the numeric id, second is the tag.
        std::size_t i = 0;
        while (i < t.size() && t[i] == ' ') ++i;
        std::size_t id_end = i;
        while (id_end < t.size() && t[id_end] != ' ') ++id_end;
        std::size_t tag_start = id_end;
        while (tag_start < t.size() && t[tag_start] == ' ') ++tag_start;
        std::size_t tag_end = tag_start;
        while (tag_end < t.size() && t[tag_end] != ' ') ++tag_end;
        // Separator rows ("--  ---  -------") are dashes and spaces only.
        if (t.find_first_not_of("- ") == std::string::npos) continue;
        if (tag_end > tag_start) tags.push_back(t.substr(tag_start, tag_end - tag_start));
    }
    return tags;
}

bool has_tag(const std::string& info_output, const std::string& tag) {
    const auto tags = parse_snapshot_tags(info_output);
    return std::find(tags.begin(), tags.end(), tag) != tags.end();
}

SaveReport save(Backend& backend, long long session_ms, const Policy& policy,
                const std::function<long long()>& clock) {
    const long long t0 = clock();

    if (!policy.save_on_exit) {
        SaveReport r;
        r.result = Result::Disabled;
        r.code = "disabled";
        r.message_en = "Quick Boot saving is disabled in settings.";
        r.message_ar = "حفظ الإقلاع السريع مقفول من الإعدادات.";
        return r;
    }
    if (session_ms < policy.min_session_ms) {
        SaveReport r;
        r.result = Result::TooShort;
        r.code = "too-short";
        r.message_en = "Session was shorter than " + std::to_string(policy.min_session_ms / 1000) +
                       " s: no snapshot (the guest had not finished booting).";
        r.message_ar = "الجلسة كانت أقل من " + std::to_string(policy.min_session_ms / 1000) +
                       " ثانية: مفيش snapshot (الضيف ما كانش خلّص إقلاع).";
        return r;
    }

    std::string error;
    if (!backend.pause(&error)) {
        return fail("pause", "Could not pause the VM to take a snapshot.",
                    "مش قادرين نوقف الـ VM لحظة أخذ الـ snapshot.", error, clock() - t0);
    }

    std::string output;
    if (!backend.hmp(savevm_hmp(policy.tag), &output, &error)) {
        std::string ignored;
        backend.resume(&ignored);  // never leave a frozen VM behind
        return fail("hmp", "QMP rejected the savevm command.",
                    "أمر savevm اترفض من QMP.", error, clock() - t0);
    }
    if (hmp_looks_failed(output)) {
        std::string ignored;
        backend.resume(&ignored);
        return fail("savevm", "QEMU could not write the snapshot.",
                    "QEMU مش قادر يكتب الـ snapshot.", trim(output), clock() - t0);
    }

    if (!backend.resume(&error)) {
        return fail("resume", "Snapshot written, but the VM did not resume.",
                    "الـ snapshot اتكتب، لكن الـ VM ما رجعش يكمل.", error, clock() - t0);
    }

    SaveReport r;
    r.result = Result::Saved;
    r.code = "saved";
    r.duration_ms = clock() - t0;
    r.message_en = "Quick Boot snapshot saved in " + std::to_string(r.duration_ms) + " ms.";
    r.message_ar = "الـ snapshot اتحفظ في " + std::to_string(r.duration_ms) + " مللي ثانية.";
    r.detail = trim(output);
    return r;
}

SaveReport drop(Backend& backend, const Policy& policy) {
    const long long t0 = now_ms();
    std::string error;
    if (!backend.pause(&error)) {
        return fail("pause", "Could not pause the VM.", "مش قادرين نوقف الـ VM.", error, now_ms() - t0);
    }
    std::string output;
    const bool ok = backend.hmp(delvm_hmp(policy.tag), &output, &error);
    std::string ignored;
    backend.resume(&ignored);

    if (!ok) {
        return fail("hmp", "QMP rejected the delvm command.", "أمر delvm اترفض من QMP.", error,
                    now_ms() - t0);
    }
    SaveReport r;
    r.result = Result::Saved;  // "the snapshot is gone", same success-ish shape
    r.code = "dropped";
    r.duration_ms = now_ms() - t0;
    r.message_en = "Snapshot deleted.";
    r.message_ar = "الـ snapshot اتمسح.";
    r.detail = trim(output);
    return r;
}

RestoreReport restore_report(long long resume_ms, const Policy& policy, bool snapshot_expected) {
    RestoreReport r;
    r.resume_ms = resume_ms;
    r.within_budget = resume_ms >= 0 && resume_ms <= policy.resume_budget_ms;

    if (!snapshot_expected) {
        r.ok = true;
        r.code = "cold";
        r.message_en = "Cold boot (no snapshot matching this configuration).";
        r.message_ar = "إقلاع بارد (مفيش snapshot مطابق للإعداد الحالي).";
        return r;
    }
    if (resume_ms < 0) {
        r.ok = false;
        r.code = "no-qmp";
        r.message_en = "Could not measure the resume: QMP did not answer.";
        r.message_ar = "مش قادرين نقيس الاستئناف: QMP ما ردش.";
        return r;
    }
    r.ok = true;
    r.code = r.within_budget ? "resumed" : "slow";
    r.message_en = "Resumed in " + std::to_string(resume_ms) + " ms" +
                   (r.within_budget ? "." : " (over the 10 s budget: the host is too slow).");
    r.message_ar = "اتاستأنف في " + std::to_string(resume_ms) + " مللي" +
                   (r.within_budget ? "." : " (أكتر من ميزانية 10 ثواني: الجهاز بطيء).");
    return r;
}

bool policy_allows_restore(const Policy& policy) { return policy.load_on_start; }

}  // namespace quickboot
}  // namespace eum
