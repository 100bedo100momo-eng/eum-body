// EUM Emulator - shared issue/severity type used by profile validation,
// macro policy and the diagnostics engine.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace eum {

enum class Severity { Info, Warning, Error, Critical };

inline const char* severity_key(Severity s) {
    switch (s) {
        case Severity::Info: return "info";
        case Severity::Warning: return "warning";
        case Severity::Error: return "error";
        case Severity::Critical: return "critical";
    }
    return "info";
}

// All user-facing text is bilingual from the model layer: the UI never has to
// invent technical wording, and the Arabic text is reviewed in one place.
struct Issue {
    Severity severity = Severity::Info;
    std::string code;        // stable machine code, e.g. "virt.disabled"
    std::string message_en;
    std::string message_ar;
    std::string fix_en;      // may be empty
    std::string fix_ar;

    bool blocking() const { return severity == Severity::Error || severity == Severity::Critical; }
};

inline bool has_blocking(const std::vector<Issue>& issues) {
    for (const auto& i : issues) {
        if (i.blocking()) return true;
    }
    return false;
}

inline std::size_t count_at_least(const std::vector<Issue>& issues, Severity s) {
    std::size_t n = 0;
    for (const auto& i : issues) {
        if (static_cast<int>(i.severity) >= static_cast<int>(s)) ++n;
    }
    return n;
}

}  // namespace eum
