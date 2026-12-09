// EUM Emulator - "install an APK into the running guest" pipeline.
//
// Why adb and not a fancy guest agent: the guest is stock AOSP on virtio, adbd
// is already there, and `adb install` handles the package manager transaction
// atomically (copy to /data/local/tmp, then `pm install`). Every other approach
// we considered (9p shared folder + `pm install /mnt/...`, QMP file push) ends
// up doing the same thing with more moving parts and worse error reporting.
//
// Nothing in this file launches a process or touches the disk: it builds the
// argument vectors and interprets adb's output, which is the part that has all
// the edge cases, so it is fully unit-tested (see tests/test_main.cpp).
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "eum/process.hpp"

namespace eum {
namespace adb {

enum class Stage { Idle, Connecting, Installing, Listing, Done, Failed };

inline const char* stage_key(Stage s) {
    switch (s) {
        case Stage::Idle: return "idle";
        case Stage::Connecting: return "connecting";
        case Stage::Installing: return "installing";
        case Stage::Listing: return "listing";
        case Stage::Done: return "done";
        case Stage::Failed: return "failed";
    }
    return "idle";
}

struct Outcome {
    bool ok = false;
    Stage stage = Stage::Idle;
    // Machine readable id: "ok", "no-device", "unauthorized", "invalid-apk",
    // "no-matching-abis", "storage", "downgrade", "timeout", "adb-missing", ...
    std::string code;
    std::string message_en;
    std::string message_ar;
    // Raw adb text (trimmed) for the log pane; never shown as the main message.
    std::string detail;
};

// Host-side TCP port that QEMU forwards to the guest's adbd (5555).
std::string serial_for(int port);  // "127.0.0.1:5585"

// ---- argument builders (no shell, one argv element per argument) -----------
std::vector<std::string> devices_args();
std::vector<std::string> connect_args(int port);
std::vector<std::string> disconnect_args(int port);
std::vector<std::string> install_args(const std::string& serial, const std::string& apk,
                                      bool grant_permissions = true);
std::vector<std::string> uninstall_args(const std::string& serial, const std::string& package);
std::vector<std::string> list_packages_args(const std::string& serial, bool third_party_only = true);
std::vector<std::string> shell_args(const std::string& serial, const std::string& command);
std::vector<std::string> pull_args(const std::string& serial, const std::string& remote,
                                   const std::string& local);

// ---- validation -----------------------------------------------------------
// True for something that looks like an APK path: .apk extension (case
// insensitive), non-empty, no control characters, no leading '-' (which would
// be parsed as an adb flag).
bool is_apk_path(std::string_view path);
std::string file_name(std::string_view path);

// ---- output interpretation ------------------------------------------------
Outcome parse_connect(int exit_code, std::string_view output, int port);
Outcome parse_install(int exit_code, std::string_view output);
Outcome parse_uninstall(int exit_code, std::string_view output);
Outcome parse_devices(int exit_code, std::string_view output, int port);

// "INSTALL_FAILED_..." / "INSTALL_PARSE_FAILED_..." -> user-facing outcome.
Outcome failure_from_code(std::string_view code);

// Parses `pm list packages [-3]` output, one "package:com.example" per line.
std::vector<std::string> installed_packages(std::string_view pm_output);
// Packages present after but not before (used to name what was just installed).
std::vector<std::string> new_packages(const std::vector<std::string>& before,
                                      const std::vector<std::string>& after);

std::string trim(std::string_view text);
std::vector<std::string> split_lines(std::string_view text);

// ---------------------------------------------------------------------------
// Split APK sets (App Bundle derived APKs: base.apk + split_config.*.apk)
//
// A modern store app is not one APK, and a game bundle usually ships every ABI
// it supports. Installing an arm64 split on an x86_64 guest is pointless (and
// makes pm fail with NO_MATCHING_ABIS), so the set is filtered before we push
// anything.
// ---------------------------------------------------------------------------
enum class SplitKind { Base, Abi, Density, Language, Feature, Unknown };

inline const char* split_kind_key(SplitKind k) {
    switch (k) {
        case SplitKind::Base: return "base";
        case SplitKind::Abi: return "abi";
        case SplitKind::Density: return "density";
        case SplitKind::Language: return "language";
        case SplitKind::Feature: return "feature";
        case SplitKind::Unknown: break;
    }
    return "unknown";
}

struct ApkEntry {
    std::string path;    // host path
    long long size = 0;  // bytes; the caller stats the file so this stays pure
};

struct SplitFile {
    ApkEntry entry;
    std::string name;       // file name, no directory
    SplitKind kind = SplitKind::Unknown;
    std::string qualifier;  // "x86_64", "xxhdpi", "en", ""
    bool selected = false;
};

struct SplitSet {
    std::vector<SplitFile> files;

    // Returns false when the file is not an APK or duplicates an existing name.
    bool add(const ApkEntry& entry, std::string* error = nullptr);
    // Exactly one base and every other file classifiable.
    bool valid(std::string* error) const;
    void resolve();  // fills SplitFile::selected
    long long total_bytes() const;
    long long selected_bytes() const;
    std::vector<std::string> skipped_names() const;
    std::string summary_en() const;
};

SplitKind classify_split(const std::string& name, std::string* qualifier);
bool abi_is_arm(const std::string& qualifier);
bool abi_is_x86(const std::string& qualifier);

// ---------------------------------------------------------------------------
// Install session: `pm install-create` -> one `install-write` per split (the
// APK is streamed through stdin, which is what gives us real progress) ->
// `pm install-commit`. This is the same transaction bundletool performs.
// ---------------------------------------------------------------------------
std::vector<std::string> install_create_args(const std::string& serial, long long total_bytes,
                                             bool grant_permissions);
std::vector<std::string> install_write_args(const std::string& serial, const std::string& session,
                                            const std::string& name, long long size);
std::vector<std::string> install_commit_args(const std::string& serial, const std::string& session);

// "Success: created install session [1234567]" -> "1234567"; "" when absent.
std::string parse_install_session(const std::string& output);
// Returns true on success, otherwise fills failure_code (e.g. INSTALL_FAILED_*).
bool parse_install_commit(const std::string& output, std::string* failure_code);

struct InstallRequest {
    std::string adb;     // resolved adb path (not used by the pure function)
    std::string serial;  // "127.0.0.1:40002"
    std::vector<ApkEntry> apks;
    bool grant_permissions = true;
};

struct InstallStep {
    int index = 0;          // 0 = create, 1..n = writes, n+1 = commit
    long long done = 0;     // bytes delivered so far (across the whole set)
    long long total = 0;    // total bytes that will be delivered
    std::string label_en;
    std::string label_ar;
};

struct InstallReport {
    bool ok = false;
    std::string code;  // ok / invalid-set / no-session / write / commit / no-matching-abis
    std::string message_en;
    std::string message_ar;
    std::string detail;
    std::vector<std::string> written;  // split names that were pushed
    std::vector<std::string> skipped;  // splits refused before pushing (ARM)
    long long total_bytes = 0;
};

// The process runner is injected so the whole transaction is unit-testable
// without adb (tests feed canned output and record progress callbacks).
using StreamFn = std::function<ProcessResult(const std::vector<std::string>& args,
                                             const StreamOptions& options)>;

InstallReport install_split(const std::string& serial, const std::vector<ApkEntry>& apks,
                            bool grant_permissions, const StreamFn& run,
                            const std::function<void(const InstallStep&)>& on_step);

}  // namespace adb
}  // namespace eum
