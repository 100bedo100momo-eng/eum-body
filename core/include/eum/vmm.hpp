// EUM Emulator - QEMU launcher planning (the "compile a config into a QEMU
// command line" layer). Kept side-effect free: the CLI can print the plan, the
// GUI can show it, and tests can assert on it without starting a VM.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

#include "eum/config.hpp"
#include "eum/issue.hpp"

namespace eum {

enum class Accel { Whpx, AeHD, Tcg };

inline const char* accel_key(Accel a) {
    switch (a) {
        case Accel::Whpx: return "whpx";
        case Accel::AeHD: return "aehd";
        case Accel::Tcg: return "tcg";
    }
    return "tcg";
}

struct QemuPlan {
    std::string exe;
    std::vector<std::string> args;
    Accel accel = Accel::Whpx;
    // gfxstream (and Quick Boot snapshots that include GPU state) require the
    // Android-emulator QEMU fork, not vanilla upstream QEMU.
    bool requires_emulator_fork = true;
    bool requires_patched_audio = false;
    bool requires_patched_input = false;
    // Control/data channels the host side has to open after launch.
    int qmp_port = 0;            // -qmp tcp:127.0.0.1:<qmp_port>,server,nowait
    int adb_port = 0;            // hostfwd -> guest adbd 5555
    std::string input_pipe;      // named pipe of the eum-input chardev
    std::vector<Issue> notes;

    std::string command_line() const;
    std::string summary_json() const;
    // All note texts joined (English), for tests and the "why" line in the UI.
    std::string notes_text() const;
};

QemuPlan build_plan(const VmConfig& c, const HostFacts& h);

// Chooses the fastest accelerator that is actually usable on this host.
// WHPX wins whenever it is available because it coexists with Hyper-V/WSL2;
// AEHD is only chosen when the user explicitly does not run Hyper-V.
Accel choose_accel(const HostFacts& h, std::vector<Issue>* notes);

// Backing-file overlay naming; one overlay per instance keeps multi-instance
// cheap and makes "reset instance" a single file delete.
std::string overlay_path(const VmConfig& c);
std::string pipe_name(const VmConfig& c, const char* kind);

// ---------------------------------------------------------------------------
// Quick Boot snapshot bookkeeping.
// A snapshot captures guest RAM + GPU state. It is only reusable while the VM
// shape is identical, so every config that affects that state is hashed. When
// the hash differs we cold boot instead of restoring a mismatched image (which
// is exactly how competitors end up with black screens and corrupted userdata).
// ---------------------------------------------------------------------------
std::string config_hash(const VmConfig& c);
std::string snapshot_meta_path(const VmConfig& c);

struct SnapshotMeta {
    bool present = false;
    std::string config_hash;
    long long created_unix = 0;
};

SnapshotMeta read_snapshot_meta(const VmConfig& c);
bool write_snapshot_meta(const VmConfig& c);
// True when a snapshot exists AND matches this config. `why_not` gets a
// user-facing reason when it returns false.
bool snapshot_usable(const VmConfig& c, std::string* why_not = nullptr);
// Fills c.snapshot_available from the metadata on disk.
void refresh_snapshot_state(VmConfig& c);

}  // namespace eum
