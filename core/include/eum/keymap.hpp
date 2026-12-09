// EUM Emulator - key mapping model, profiles and the macro policy gate.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "eum/issue.hpp"
#include "eum/json.hpp"

namespace eum {

// Camera/zoom state. Sensitivities are stored per state because every shooter
// scales look speed per optic; using one value is the #1 mapping complaint.
enum class ScopeState { Hip = 0, Ads, Scope2x, Scope3x, Scope4x, Scope6x, Scope8x, Count };

inline const char* scope_key(ScopeState s) {
    switch (s) {
        case ScopeState::Hip: return "hip";
        case ScopeState::Ads: return "ads";
        case ScopeState::Scope2x: return "2x";
        case ScopeState::Scope3x: return "3x";
        case ScopeState::Scope4x: return "4x";
        case ScopeState::Scope6x: return "6x";
        case ScopeState::Scope8x: return "8x";
        case ScopeState::Count: break;
    }
    return "hip";
}

inline std::optional<ScopeState> scope_from_key(std::string_view k) {
    for (int i = 0; i < static_cast<int>(ScopeState::Count); ++i) {
        const auto s = static_cast<ScopeState>(i);
        if (k == scope_key(s)) return s;
    }
    return std::nullopt;
}

enum class ActionKind {
    Move,          // virtual joystick (WASD)
    Look,          // mouse-look / camera
    Tap,           // single tap at rect center (fire, jump, crouch...)
    Hold,          // press-and-hold (ADS, sprint, lean)
    LeanLeft,
    LeanRight,
    ScopeToggle,   // one press = open optic, another = close
    ScopeHold,
    Swipe,         // one-shot gesture (e.g. 180 turn)
    MultiTouch,    // two-finger gesture
    Gyro,          // simulated gyroscope driven by the mouse
    Macro,         // sequence of non-combat taps
    Count
};

inline const char* action_key(ActionKind a) {
    switch (a) {
        case ActionKind::Move: return "move";
        case ActionKind::Look: return "look";
        case ActionKind::Tap: return "tap";
        case ActionKind::Hold: return "hold";
        case ActionKind::LeanLeft: return "lean_left";
        case ActionKind::LeanRight: return "lean_right";
        case ActionKind::ScopeToggle: return "scope_toggle";
        case ActionKind::ScopeHold: return "scope_hold";
        case ActionKind::Swipe: return "swipe";
        case ActionKind::MultiTouch: return "multi_touch";
        case ActionKind::Gyro: return "gyro";
        case ActionKind::Macro: return "macro";
        case ActionKind::Count: break;
    }
    return "tap";
}

inline std::optional<ActionKind> action_from_key(std::string_view k) {
    for (int i = 0; i < static_cast<int>(ActionKind::Count); ++i) {
        const auto a = static_cast<ActionKind>(i);
        if (k == action_key(a)) return a;
    }
    return std::nullopt;
}

// True for anything that changes aim or shooting. The macro policy forbids
// macros from touching these bindings (anti-cheat + game-rules compliance).
inline bool is_combat_action(ActionKind a) {
    // Tap/Hold are ambiguous (fire is combat, "open map" is not), so those are
    // classified per binding through Binding::combat.
    switch (a) {
        case ActionKind::Look:
        case ActionKind::LeanLeft:
        case ActionKind::LeanRight:
        case ActionKind::ScopeToggle:
        case ActionKind::ScopeHold:
        case ActionKind::Gyro:
        case ActionKind::Swipe:
        case ActionKind::MultiTouch: return true;
        default: return false;
    }
}

// Normalised (0..1) rectangle over the game viewport.
struct Rect {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;

    double cx() const { return x + w * 0.5; }
    double cy() const { return y + h * 0.5; }
    double area() const { return w * h; }
    bool contains(double px, double py) const { return px >= x && px <= x + w && py >= y && py <= y + h; }
    bool overlaps(const Rect& o, double eps = 0.002) const {
        return x < o.x + o.w - eps && o.x < x + w - eps && y < o.y + o.h - eps && o.y < y + h - eps;
    }
    Rect clamped() const;
};

struct Binding {
    std::string id;           // stable, referenced by macros
    std::string label_en;
    std::string label_ar;
    std::string key;          // "W", "Mouse1", "Shift+Space"
    ActionKind kind = ActionKind::Tap;
    Rect rect;
    int hold_ms = 60;         // synthetic touch duration for taps
    ScopeState scope = ScopeState::Hip;  // target optic for Scope* bindings
    bool combat = true;       // see is_combat_action(); admin/UI can override
    bool enabled = true;
};

struct MacroStep {
    std::string binding_id;
    std::string op = "tap";   // tap | hold | wait | swipe
    int wait_ms = 0;
};

struct Macro {
    std::string id;
    std::string name_en;
    std::string name_ar;
    std::string hotkey;
    std::vector<MacroStep> steps;
};

struct Profile {
    int schema_version = 1;
    std::string name = "Default";
    std::string game = "PUBG Mobile";
    std::string author = "EUM";
    std::string note;

    std::vector<Binding> bindings;
    std::map<ScopeState, double> sensitivity;
    std::vector<Macro> macros;

    // Look model. look_scale is degrees of camera rotation per raw mouse count
    // at 1.0 sensitivity and the Hip state - no acceleration term by design.
    double look_scale = 0.022;
    double dpi = 800.0;
    bool invert_y = false;
    bool raw_input = true;
    bool lock_cursor = true;
    bool gyro_enabled = false;
    double gyro_gain = 1.0;
    double stick_deadzone = 0.08;

    std::string hotkey_release_cursor = "F8";
    std::string hotkey_toggle_mode = "F9";

    double sensitivity_for(ScopeState s) const;
};

// Default profile shipped with the installer ("ready from first launch").
// Decision "C": it targets native x86_64 shooters in general, not one title.
Profile default_shooter_profile();

std::vector<Issue> validate(const Profile& p);
// Macro policy: returns Error-severity issues for anything that could affect
// aim/recoil, plus warnings for risky-but-legal sequences.
std::vector<Issue> audit_macros(const Profile& p);

json::Value to_json(const Profile& p);
// Returns std::nullopt and appends issues when the document is malformed.
std::optional<Profile> from_json(const json::Value& v, std::vector<Issue>& issues);

std::optional<Profile> load_profile(const std::string& path, std::vector<Issue>& issues);
bool save_profile(const std::string& path, const Profile& p, std::string& error);

// Exposed for the editor UI: a JSON view of the sensitivity table only, which
// is what the settings sliders bind to.
json::Value sensitivity_json(const Profile& p);

}  // namespace eum
