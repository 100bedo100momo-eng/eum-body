// EUM Emulator - platform neutral part of the process runner / adb lookup.
// SPDX-License-Identifier: Apache-2.0
#include "eum/process.hpp"

#include <cstdlib>

namespace eum {
namespace {

#ifdef _WIN32
constexpr char kPathSep = ';';
constexpr char kListSep = '\\';
constexpr const char* kAdbName = "adb.exe";
#else
constexpr char kPathSep = ':';
constexpr char kListSep = '/';
constexpr const char* kAdbName = "adb";
#endif

std::string join(const std::string& dir, const std::string& leaf) {
    if (dir.empty()) return leaf;
    if (dir.back() == '/' || dir.back() == kListSep) return dir + leaf;
    return dir + kListSep + leaf;
}

}  // namespace

std::vector<std::string> split_path_list(const std::string& value) {
    std::vector<std::string> parts;
    std::string cur;
    for (char c : value) {
        if (c == kPathSep) {
            if (!cur.empty()) parts.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) parts.push_back(cur);
    return parts;
}

std::vector<std::string> candidate_adb_paths(const std::string& exe_dir,
                                            const std::string& env_override) {
    std::vector<std::string> out;

    // 1) explicit override wins, so a user with a custom SDK is never surprised.
    if (!env_override.empty()) out.push_back(env_override);

    // 2) the bundle we ship: .\platform-tools\adb.exe next to eum_ui.exe
    if (!exe_dir.empty()) {
        out.push_back(join(join(exe_dir, "platform-tools"), kAdbName));
        out.push_back(join(exe_dir, kAdbName));
    }

    // 3) anything already on PATH
    if (const char* path = std::getenv("PATH")) {
        for (const auto& dir : split_path_list(path)) out.push_back(join(dir, kAdbName));
    }
    return out;
}

std::string find_adb(const std::string& dir, const std::string& env_override) {
    if (!env_override.empty() && !path_exists(env_override)) {
        // A wrong explicit override is a user error worth reporting, not
        // something to paper over by silently using another adb.
        return {};
    }
    for (const auto& candidate : candidate_adb_paths(dir, env_override)) {
        if (path_exists(candidate)) return candidate;
    }
    return {};
}

}  // namespace eum
