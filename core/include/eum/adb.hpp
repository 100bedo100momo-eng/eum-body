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

#include <string>
#include <string_view>
#include <vector>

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

}  // namespace adb
}  // namespace eum
