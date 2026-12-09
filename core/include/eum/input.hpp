// EUM Emulator - input pipeline: raw mouse -> camera, keyboard -> stick,
// actions -> scheduled multitouch events, and frame pacing.
// Everything here is deterministic and clock-injected so it can be unit tested
// and replayed offline from a captured trace.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "eum/keymap.hpp"

namespace eum {

struct Vec2 {
    double x = 0.0;
    double y = 0.0;
    double length() const;
    Vec2 normalized(double max_len = 1.0) const;
};

struct LookDelta {
    double yaw_deg = 0.0;
    double pitch_deg = 0.0;
};

// Maps raw mouse counts to camera degrees. Linear by construction: there is no
// acceleration term, so a given hand movement always produces the same
// rotation (the property competitive players call "1:1 aim").
class SensitivityModel {
public:
    SensitivityModel() = default;
    explicit SensitivityModel(const Profile& p);

    void apply(const Profile& p);
    void set_state(ScopeState s) { state_ = s; }
    ScopeState state() const { return state_; }

    LookDelta on_mouse(double dx_counts, double dy_counts) const;

    // cm of mouse travel for a full 360 degree turn at the current state.
    // Shown in the UI so users can copy their muscle memory between devices.
    double cm_per_360(ScopeState s) const;
    double degrees_per_count(ScopeState s) const;

private:
    double look_scale_ = 0.022;
    double dpi_ = 800.0;
    double dpi_scale_ = 1.0;
    bool invert_y_ = false;
    ScopeState state_ = ScopeState::Hip;
    std::map<ScopeState, double> sens_;
};

// Keyboard -> virtual stick. 8-way input is normalised so diagonal movement is
// not 1.41x faster than cardinal movement (the classic emulator bug).
class MoveResolver {
public:
    void set_deadzone(double dz) { deadzone_ = dz < 0.0 ? 0.0 : (dz > 0.9 ? 0.9 : dz); }
    double deadzone() const { return deadzone_; }
    Vec2 resolve(bool forward, bool back, bool left, bool right) const;

private:
    double deadzone_ = 0.08;
};

struct TouchEvent {
    enum class Phase : std::uint8_t { Down, Move, Up };

    std::int64_t t_us = 0;
    std::uint8_t slot = 0;
    Phase phase = Phase::Down;
    float x = 0.0f;  // normalised 0..1 over the game viewport
    float y = 0.0f;
    std::uint16_t pressure = 0;
    // Only joystick samples may be coalesced; a swipe needs every intermediate
    // Move or the guest sees a teleporting finger.
    bool stick_sample = false;
};

// Schedules synthetic multitouch. The scheduler is time-driven, never
// sleep-driven: the QEMU kick thread pulls due events, so a late frame cannot
// delay a tap (bounded by the drain interval, reported as schedule lag).
class TouchScheduler {
public:
    struct Stats {
        std::uint64_t events = 0;
        std::uint64_t coalesced = 0;
        std::int64_t max_schedule_lag_us = 0;
        std::int64_t p99_schedule_lag_us = 0;
    };

    explicit TouchScheduler(int max_slots = 10);

    void tap(const std::string& binding_id, const Rect& r, int hold_ms, std::int64_t now_us);
    void press(const std::string& binding_id, const Rect& r, std::int64_t now_us);
    void release(const std::string& binding_id, std::int64_t now_us);
    void move_stick(const std::string& binding_id, const Rect& center, const Vec2& axis,
                    std::int64_t now_us);
    void swipe(const std::string& binding_id, const Rect& from, const Rect& to, int dur_ms,
               int steps, std::int64_t now_us);

    // Returns events whose deadline has passed; safe to call at 250 Hz.
    std::vector<TouchEvent> drain(std::int64_t now_us);

    bool is_down(const std::string& binding_id) const;
    int slot_of(const std::string& binding_id) const;
    std::size_t pending() const { return pending_.size(); }
    const Stats& stats() const { return stats_; }

private:
    struct Active {
        std::uint8_t slot = 0;
        float x = 0.0f;
        float y = 0.0f;
    };

    int acquire_slot();
    void release_slot(int slot);
    void release_by_slot(int slot);
    void push(const TouchEvent& e);
    void update_lag(std::int64_t lag_us);
    void recompute_percentiles();

    int max_slots_;
    std::vector<TouchEvent> pending_;
    std::map<std::string, Active> active_;
    std::vector<bool> slot_used_;
    std::vector<std::int64_t> lag_samples_;
    Stats stats_;
};

// Frame pacing: fixed deadlines anchored to a monotonic clock instead of
// "sleep(16ms)" per frame, which is what produces the sawtooth FPS graph in
// most emulators.
class FramePacer {
public:
    struct Stats {
        std::uint64_t frames = 0;
        std::uint64_t missed_deadlines = 0;
        double effective_fps = 0.0;
        double mean_jitter_ms = 0.0;
        double p99_jitter_ms = 0.0;
    };
    struct Tick {
        bool new_frame = false;
        std::int64_t deadline_ns = 0;
        std::int64_t sleep_hint_ns = 0;  // time until the next deadline
    };

    FramePacer(double target_fps, bool vsync);

    void set_target_fps(double fps);
    double target_fps() const { return target_fps_; }
    Tick tick(std::int64_t now_ns);
    const Stats& stats() const { return stats_; }
    void reset();

private:
    void recompute();

    double target_fps_ = 60.0;
    std::int64_t period_ns_ = 16'666'667;
    std::int64_t next_ns_ = 0;
    bool started_ = false;
    bool vsync_ = false;
    std::vector<double> jitter_ms_;
    Stats stats_;
};

// Static latency budget used by diagnostics + docs. Values are microseconds and
// represent the design targets for the WHPX/virtio-input path (no adb).
struct LatencyBudget {
    std::int64_t raw_input_us = 250;
    std::int64_t ring_queue_us = 40;
    std::int64_t mapping_us = 25;
    std::int64_t shared_mem_ipc_us = 200;
    std::int64_t qemu_kick_us = 120;
    std::int64_t guest_dispatch_us = 1200;
    std::int64_t compose_scanout_us = 6500;  // glass-to-photon only

    std::int64_t input_to_guest_us() const;
    std::int64_t glass_to_photon_us() const;
    bool meets(std::int64_t target_us = 10'000) const;
};

}  // namespace eum
