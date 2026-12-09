// EUM Emulator - tiny process runner used by the adb/APK installer.
// Deliberately minimal: no shell, no environment inheritance tricks, no
// streaming callbacks. We start the child, capture combined stdout+stderr,
// and give it a hard deadline so a hung adb can never freeze the UI.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

namespace eum {

struct ProcessResult {
    bool started = false;
    int exit_code = -1;
    std::string output;  // stdout + stderr, trailing whitespace trimmed
    std::string error;   // why it never ran (missing file, permission, ...)
};

// Runs `exe` with `args` (no shell interpretation) and waits up to `timeout_ms`.
// On timeout the child is killed and exit_code stays -1 with error = "timeout".
ProcessResult run_capture(const std::string& exe, const std::vector<std::string>& args,
                          int timeout_ms = 30000);

bool path_exists(const std::string& path);

// Search order for adb: explicit env override (EUM_ADB), the copy we ship next
// to the executable (platform-tools\), then PATH. Returns "" when not found.
std::vector<std::string> candidate_adb_paths(const std::string& exe_dir,
                                             const std::string& env_override);
std::string find_adb(const std::string& exe_dir, const std::string& env_override = {});

// Directory of the running executable ("" when it cannot be determined).
std::string exe_dir();

// Splits PATH-like lists using the platform separator.
std::vector<std::string> split_path_list(const std::string& value);

}  // namespace eum
