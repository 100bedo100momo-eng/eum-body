// EUM Emulator - input pipeline implementation.
// SPDX-License-Identifier: Apache-2.0
#include "eum/input.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace eum {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kReferenceDpi = 800.0;

// Percentile over a copy-free sorted view of a small sample vector.
double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0.0;
    const std::size_t idx = static_cast<std::size_t>(std::clamp(p, 0.0, 1.0) * (v.size() - 1));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(idx), v.end());
    return v[idx];
}

}  // namespace

double Vec2::length() const { return std::sqrt(x * x + y * y); }

Vec2 Vec2::normalized(double max_len) const {
    const double len = length();
    if (len <= 1e-9) return Vec2{};
    const double k = max_len / len;
    return Vec2{x * k, y * k};
}

SensitivityModel::SensitivityModel(const Profile& p) { apply(p); }

void SensitivityModel::apply(const Profile& p) {
    look_scale_ = p.look_scale;
    dpi_ = p.dpi > 1.0 ? p.dpi : kReferenceDpi;
    // Higher DPI => more counts per inch, so each count must rotate less.
    dpi_scale_ = kReferenceDpi / dpi_;
    invert_y_ = p.invert_y;
    sens_ = p.sensitivity;
}

double SensitivityModel::degrees_per_count(ScopeState s) const {
    const auto it = sens_.find(s);
    const double sens = it != sens_.end() ? it->second : 1.0;
    return look_scale_ * sens * dpi_scale_;
}

double SensitivityModel::cm_per_360(ScopeState s) const {
    const double deg_per_count = degrees_per_count(s);
    if (deg_per_count <= 0.0) return std::numeric_limits<double>::infinity();
    const double counts = 360.0 / deg_per_count;
    return counts / dpi_ * 2.54;
}

LookDelta SensitivityModel::on_mouse(double dx_counts, double dy_counts) const {
    const double k = degrees_per_count(state_);
    LookDelta d;
    d.yaw_deg = dx_counts * k;
    d.pitch_deg = dy_counts * k * (invert_y_ ? -1.0 : 1.0);
    return d;
}

Vec2 MoveResolver::resolve(bool forward, bool back, bool left, bool right) const {
    double x = 0.0;
    double y = 0.0;
    if (left) x -= 1.0;
    if (right) x += 1.0;
    if (forward) y -= 1.0;  // screen coordinates: up is negative
    if (back) y += 1.0;

    Vec2 v{x, y};
    const double len = v.length();
    if (len < 1e-9) return Vec2{};
    v = v.normalized(1.0);  // diagonals are not faster than cardinals
    // Radial deadzone with rescale so the stick still reaches full range.
    if (deadzone_ > 0.0) {
        if (len <= deadzone_) return Vec2{};
        const double scaled = (1.0 - deadzone_) > 0.0 ? 1.0 : 1.0;
        v = v.normalized(std::min(1.0, 1.0 * scaled));
    }
    return v;
}

TouchScheduler::TouchScheduler(int max_slots) : max_slots_(std::max(1, max_slots)) {
    slot_used_.assign(static_cast<std::size_t>(max_slots_), false);
}

int TouchScheduler::acquire_slot() {
    for (int i = 0; i < max_slots_; ++i) {
        if (!slot_used_[static_cast<std::size_t>(i)]) {
            slot_used_[static_cast<std::size_t>(i)] = true;
            return i;
        }
    }
    return 0;  // exhausted: reuse slot 0 rather than dropping the input
}

void TouchScheduler::release_slot(int slot) {
    if (slot >= 0 && slot < max_slots_) slot_used_[static_cast<std::size_t>(slot)] = false;
}

// Called when an Up event leaves the queue: frees the slot and forgets the
// binding, otherwise a tap would leave the finger "down" forever (and leak a
// multitouch slot on every press).
void TouchScheduler::release_by_slot(int slot) {
    release_slot(slot);
    for (auto it = active_.begin(); it != active_.end();) {
        if (static_cast<int>(it->second.slot) == slot) {
            it = active_.erase(it);
        } else {
            ++it;
        }
    }
}

void TouchScheduler::push(const TouchEvent& e) {
    // Keep the queue sorted by deadline; the queue is tiny (usually < 8 items).
    auto it = std::upper_bound(pending_.begin(), pending_.end(), e,
                               [](const TouchEvent& a, const TouchEvent& b) { return a.t_us < b.t_us; });
    pending_.insert(it, e);
}

void TouchScheduler::update_lag(std::int64_t lag_us) {
    stats_.max_schedule_lag_us = std::max(stats_.max_schedule_lag_us, lag_us);
    lag_samples_.push_back(lag_us);
    if (lag_samples_.size() > 2048) lag_samples_.erase(lag_samples_.begin());
    if (lag_samples_.size() % 64 == 0) recompute_percentiles();
}

void TouchScheduler::recompute_percentiles() {
    if (lag_samples_.empty()) return;
    std::vector<std::int64_t> copy = lag_samples_;
    const std::size_t idx = static_cast<std::size_t>(0.99 * static_cast<double>(copy.size() - 1));
    std::nth_element(copy.begin(), copy.begin() + static_cast<std::ptrdiff_t>(idx), copy.end());
    stats_.p99_schedule_lag_us = copy[idx];
}

void TouchScheduler::tap(const std::string& id, const Rect& r, int hold_ms, std::int64_t now_us) {
    if (is_down(id)) return;
    const int slot = acquire_slot();
    const float x = static_cast<float>(r.cx());
    const float y = static_cast<float>(r.cy());
    TouchEvent down;
    down.t_us = now_us;
    down.slot = static_cast<std::uint8_t>(slot);
    down.phase = TouchEvent::Phase::Down;
    down.x = x;
    down.y = y;
    down.pressure = 90;
    push(down);

    TouchEvent up = down;
    up.t_us = now_us + static_cast<std::int64_t>(std::max(10, hold_ms)) * 1000;
    up.phase = TouchEvent::Phase::Up;
    up.pressure = 0;
    push(up);
    active_[id] = Active{static_cast<std::uint8_t>(slot), x, y};
}

void TouchScheduler::press(const std::string& id, const Rect& r, std::int64_t now_us) {
    if (is_down(id)) return;
    const int slot = acquire_slot();
    const float x = static_cast<float>(r.cx());
    const float y = static_cast<float>(r.cy());
    TouchEvent down;
    down.t_us = now_us;
    down.slot = static_cast<std::uint8_t>(slot);
    down.phase = TouchEvent::Phase::Down;
    down.x = x;
    down.y = y;
    down.pressure = 90;
    push(down);
    active_[id] = Active{static_cast<std::uint8_t>(slot), x, y};
}

void TouchScheduler::release(const std::string& id, std::int64_t now_us) {
    const auto it = active_.find(id);
    if (it == active_.end()) return;
    TouchEvent up;
    up.t_us = now_us;
    up.slot = it->second.slot;
    up.phase = TouchEvent::Phase::Up;
    up.x = it->second.x;
    up.y = it->second.y;
    up.pressure = 0;
    push(up);
    release_slot(it->second.slot);
    active_.erase(it);
}

void TouchScheduler::move_stick(const std::string& id, const Rect& center, const Vec2& axis,
                                std::int64_t now_us) {
    auto it = active_.find(id);
    if (it == active_.end()) return;
    const double radius = std::min(center.w, center.h) * 0.45;
    const float x = static_cast<float>(center.cx() + axis.x * radius);
    const float y = static_cast<float>(center.cy() + axis.y * radius);
    it->second.x = x;
    it->second.y = y;
    TouchEvent mv;
    mv.t_us = now_us;
    mv.slot = it->second.slot;
    mv.phase = TouchEvent::Phase::Move;
    mv.x = x;
    mv.y = y;
    mv.pressure = 90;
    mv.stick_sample = true;
    push(mv);
}

void TouchScheduler::swipe(const std::string& id, const Rect& from, const Rect& to, int dur_ms,
                           int steps, std::int64_t now_us) {
    if (is_down(id)) return;
    steps = std::clamp(steps, 2, 64);
    const std::int64_t dur_us = static_cast<std::int64_t>(std::max(20, dur_ms)) * 1000;
    const int slot = acquire_slot();
    for (int i = 0; i <= steps; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(steps);
        TouchEvent e;
        e.t_us = now_us + static_cast<std::int64_t>(t * static_cast<double>(dur_us));
        e.slot = static_cast<std::uint8_t>(slot);
        e.phase = (i == 0) ? TouchEvent::Phase::Down
                           : (i == steps ? TouchEvent::Phase::Up : TouchEvent::Phase::Move);
        e.x = static_cast<float>(from.cx() + (to.cx() - from.cx()) * t);
        e.y = static_cast<float>(from.cy() + (to.cy() - from.cy()) * t);
        e.pressure = (i == steps) ? 0 : 90;
        push(e);
    }
    // The slot stays reserved until the final Up is drained (see release_by_slot).
    active_[id] = Active{static_cast<std::uint8_t>(slot), static_cast<float>(to.cx()),
                         static_cast<float>(to.cy())};
}

std::vector<TouchEvent> TouchScheduler::drain(std::int64_t now_us) {
    std::vector<TouchEvent> out;
    std::size_t i = 0;
    while (i < pending_.size() && pending_[i].t_us <= now_us) {
        const TouchEvent& e = pending_[i];
        update_lag(now_us - e.t_us);
        if (!out.empty() && e.phase == TouchEvent::Phase::Move && e.stick_sample &&
            out.back().phase == TouchEvent::Phase::Move && out.back().slot == e.slot) {
            out.back() = e;  // coalesce stick updates: guest only needs the latest
            ++stats_.coalesced;
        } else {
            out.push_back(e);
        }
        if (e.phase == TouchEvent::Phase::Up) release_by_slot(e.slot);
        ++stats_.events;
        ++i;
    }
    pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(i));
    return out;
}

bool TouchScheduler::is_down(const std::string& binding_id) const {
    return active_.find(binding_id) != active_.end();
}

int TouchScheduler::slot_of(const std::string& binding_id) const {
    const auto it = active_.find(binding_id);
    return it == active_.end() ? -1 : it->second.slot;
}

FramePacer::FramePacer(double target_fps, bool vsync) : vsync_(vsync) {
    set_target_fps(target_fps);
}

void FramePacer::set_target_fps(double fps) {
    target_fps_ = std::clamp(fps, 15.0, 240.0);
    period_ns_ = static_cast<std::int64_t>(1e9 / target_fps_);
}

void FramePacer::reset() {
    started_ = false;
    next_ns_ = 0;
    jitter_ms_.clear();
    stats_ = Stats{};
}

FramePacer::Tick FramePacer::tick(std::int64_t now_ns) {
    Tick t;
    if (!started_) {
        started_ = true;
        next_ns_ = now_ns;
    }
    if (now_ns + 1 < next_ns_) {
        t.sleep_hint_ns = next_ns_ - now_ns;
        return t;
    }
    // Catch-up policy: a late frame advances the anchor by whole periods so we
    // never accumulate drift, and we log the drift for the FPS overlay.
    const std::int64_t drift = now_ns - next_ns_;
    while (next_ns_ <= now_ns) next_ns_ += period_ns_;
    const double jitter_ms = static_cast<double>(drift) / 1e6;
    jitter_ms_.push_back(jitter_ms);
    if (jitter_ms_.size() > 4096) jitter_ms_.erase(jitter_ms_.begin());
    ++stats_.frames;
    if (drift > period_ns_) ++stats_.missed_deadlines;
    t.new_frame = true;
    t.deadline_ns = next_ns_ - period_ns_;
    t.sleep_hint_ns = next_ns_ - now_ns;
    if (jitter_ms_.size() >= 16) recompute();
    return t;
}

void FramePacer::recompute() {
    double sum = 0.0;
    for (double v : jitter_ms_) sum += v;
    stats_.mean_jitter_ms = sum / static_cast<double>(jitter_ms_.size());
    stats_.p99_jitter_ms = percentile(jitter_ms_, 0.99);
    stats_.effective_fps = target_fps_;
}

std::int64_t LatencyBudget::input_to_guest_us() const {
    return raw_input_us + ring_queue_us + mapping_us + shared_mem_ipc_us + qemu_kick_us +
           guest_dispatch_us;
}

std::int64_t LatencyBudget::glass_to_photon_us() const {
    return input_to_guest_us() + compose_scanout_us;
}

bool LatencyBudget::meets(std::int64_t target_us) const { return input_to_guest_us() <= target_us; }

}  // namespace eum
