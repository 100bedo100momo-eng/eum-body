// EUM Emulator - one-click diagnostics. Pure rule engine over HostFacts so the
// same report can be produced by the GUI, the CLI and CI tests.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

#include "eum/config.hpp"
#include "eum/issue.hpp"

namespace eum {

struct Check {
    std::string id;
    std::string title_en;
    std::string title_ar;
    bool ok = true;
    Issue detail;  // severity + explanation + fix
};

struct Report {
    std::vector<Check> checks;
    int score = 100;
    Severity worst = Severity::Info;
    bool ready = false;  // no blocking issue
    std::uint64_t estimated_total_mb = 0;
    int estimated_fps = 0;
};

Report run_diagnostics(const HostFacts& h, const VmConfig& c);
std::string report_json(const Report& r);
std::string report_text(const Report& r, bool arabic);

// Platform probe. Windows implementation lives in
// src/platform/windows/probe_win.cpp; other platforms return a clearly marked
// synthetic profile so the CLI and tests still work in CI.
HostFacts probe_host();
bool running_on_windows();

}  // namespace eum
