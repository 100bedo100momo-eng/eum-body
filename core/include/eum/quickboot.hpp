// EUM Emulator - Quick Boot over QMP.
//
// "Quick Boot" is the feature that makes the product feel instant: instead of
// booting Android for 25-40 s, we save the whole VM state to the instance's
// qcow2 image when the session ends and restore it on the next start.
//
// The tricky part is not savevm itself, it is doing it *safely*:
//   - a snapshot of a half-booted guest is worthless (and can restore into a
//     broken surfaceflinger), so we require a minimum session length and the
//     same config hash that build_plan() uses;
//   - RAM must be quiescent while it is written: pause the vCPUs first;
//   - if anything fails we must resume the VM and say so, never leave the user
//     with a frozen window and no snapshot.
//
// This file owns that policy + the exact command sequence, with the QMP calls
// behind a small interface so the whole thing is unit-testable (and so the UI
// and the CLI share one implementation).
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace eum {

class QmpClient;

namespace quickboot {

// What the save path needs from a live VM.
class Backend {
public:
    virtual ~Backend() = default;
    virtual bool pause(std::string* error) = 0;             // QMP stop
    virtual bool resume(std::string* error) = 0;            // QMP cont
    virtual bool is_running(bool* running, std::string* error) = 0;  // QMP query-status
    virtual bool hmp(const std::string& command, std::string* output, std::string* error) = 0;
};

struct Policy {
    std::string tag = "quickboot";
    bool save_on_exit = true;
    bool load_on_start = true;
    // A guest that ran for less than this never finished booting; snapshotting it
    // would produce exactly the "restore into a black screen" bug we document in
    // docs/09-adr.md.
    long long min_session_ms = 30000;
    // Acceptance criterion: a resumed session must reach a responsive VM in
    // under 10 s. Used to warn (not to block) when the host is too slow.
    long long resume_budget_ms = 10000;
};

enum class Result { Saved, TooShort, Disabled, Failed };

inline const char* result_key(Result r) {
    switch (r) {
        case Result::Saved: return "saved";
        case Result::TooShort: return "too-short";
        case Result::Disabled: return "disabled";
        case Result::Failed: return "failed";
    }
    return "failed";
}

struct SaveReport {
    Result result = Result::Failed;
    long long duration_ms = 0;
    std::string code;  // machine readable: saved / too-short / disabled / pause / savevm / resume
    std::string message_en;
    std::string message_ar;
    std::string detail;  // raw HMP output or QMP error
};

struct RestoreReport {
    bool ok = false;
    long long resume_ms = -1;  // -1 when nothing was measured
    bool within_budget = false;
    std::string code;
    std::string message_en;
    std::string message_ar;
};

// Monotonic milliseconds. Injected in tests.
long long now_ms();

// HMP command strings - HMP is used because QEMU 8.2 has no QMP equivalent of
// savevm that does not require enumerating block nodes first.
std::string savevm_hmp(const std::string& tag);  // "savevm <tag>"
std::string delvm_hmp(const std::string& tag);   // "delvm <tag>"
std::string info_snapshots_hmp();                // "info snapshots"

// HMP reports failures as plain text on success *or* failure; these are the
// strings QEMU uses for "this did not work".
bool hmp_looks_failed(const std::string& output);

// Tags listed by "info snapshots".
std::vector<std::string> parse_snapshot_tags(const std::string& info_output);
bool has_tag(const std::string& info_output, const std::string& tag);

// Runs pause -> savevm -> resume. `session_ms` is how long the guest has been
// running in this session.
SaveReport save(Backend& backend, long long session_ms, const Policy& policy,
                const std::function<long long()>& clock = now_ms);

// Deletes the snapshot (used by "reset instance" and by a schema change).
SaveReport drop(Backend& backend, const Policy& policy);

// Builds the report for a restore that took `resume_ms` milliseconds.
RestoreReport restore_report(long long resume_ms, const Policy& policy, bool snapshot_expected);

bool policy_allows_restore(const Policy& policy);

// Backend wired to a live QMP client (see core/src/quickboot_qmp.cpp). The UI
// and the CLI both use this; tests use their own Backend.
std::unique_ptr<Backend> make_qmp_backend(QmpClient& client);

}  // namespace quickboot
}  // namespace eum
