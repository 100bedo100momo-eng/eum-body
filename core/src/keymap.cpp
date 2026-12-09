// EUM Emulator - key mapping model, profiles and macro policy.
// SPDX-License-Identifier: Apache-2.0
#include "eum/keymap.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>

namespace eum {
namespace {

Issue make_issue(Severity sev, std::string code, std::string en, std::string ar,
                 std::string fix_en = {}, std::string fix_ar = {}) {
    Issue i;
    i.severity = sev;
    i.code = std::move(code);
    i.message_en = std::move(en);
    i.message_ar = std::move(ar);
    i.fix_en = std::move(fix_en);
    i.fix_ar = std::move(fix_ar);
    return i;
}

Binding make_binding(std::string id, std::string key, ActionKind kind, Rect r,
                     std::string en, std::string ar, bool combat, int hold_ms = 60,
                     ScopeState scope = ScopeState::Hip) {
    Binding b;
    b.id = std::move(id);
    b.key = std::move(key);
    b.kind = kind;
    b.rect = r;
    b.label_en = std::move(en);
    b.label_ar = std::move(ar);
    b.combat = combat;
    b.hold_ms = hold_ms;
    b.scope = scope;
    return b;
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool contains_any(const std::string& hay, const std::vector<std::string>& needles) {
    for (const auto& n : needles) {
        if (hay.find(n) != std::string::npos) return true;
    }
    return false;
}

double overlap_ratio(const Rect& a, const Rect& b) {
    const double x1 = std::max(a.x, b.x);
    const double y1 = std::max(a.y, b.y);
    const double x2 = std::min(a.x + a.w, b.x + b.w);
    const double y2 = std::min(a.y + a.h, b.y + b.h);
    if (x2 <= x1 || y2 <= y1) return 0.0;
    const double inter = (x2 - x1) * (y2 - y1);
    const double smaller = std::min(a.area(), b.area());
    return smaller > 0.0 ? inter / smaller : 0.0;
}

const Binding* find_binding(const Profile& p, std::string_view id) {
    for (const auto& b : p.bindings) {
        if (b.id == id) return &b;
    }
    return nullptr;
}

json::Value rect_json(const Rect& r) {
    json::Value v = json::Value::object();
    v["x"] = json::Value(r.x);
    v["y"] = json::Value(r.y);
    v["w"] = json::Value(r.w);
    v["h"] = json::Value(r.h);
    return v;
}

Rect rect_from_json(const json::Value& v) {
    Rect r;
    r.x = v.at("x").as_number(0.0);
    r.y = v.at("y").as_number(0.0);
    r.w = v.at("w").as_number(0.0);
    r.h = v.at("h").as_number(0.0);
    return r;
}

}  // namespace

Rect Rect::clamped() const {
    Rect r;
    r.w = std::clamp(w, 0.02, 1.0);
    r.h = std::clamp(h, 0.02, 1.0);
    r.x = std::clamp(x, 0.0, 1.0 - r.w);
    r.y = std::clamp(y, 0.0, 1.0 - r.h);
    return r;
}

double Profile::sensitivity_for(ScopeState s) const {
    const auto it = sensitivity.find(s);
    if (it != sensitivity.end()) return it->second;
    const auto hip = sensitivity.find(ScopeState::Hip);
    return hip != sensitivity.end() ? hip->second : 1.0;
}

// ---------------------------------------------------------------------------
// Default layout for a landscape x86_64 mobile shooter (normalised coords).
// Values were chosen for a 1280x720+ viewport: the fire button and the ADS
// button are kept large enough to hit without a "fat finger" tolerance layer,
// while the joystick stays clear of the movement-critical left thumb zone.
// ---------------------------------------------------------------------------
Profile default_shooter_profile() {
    Profile p;
    p.name = "Shooter (x86_64) - Default";
    p.game = "Generic x86_64 mobile shooter";
    p.author = "EUM";
    p.note =
        "Controls only. No recoil/aim assistance of any kind - see docs/06-legal-risk-no-cheat.md";

    p.bindings = {
        make_binding("move", "WASD", ActionKind::Move, Rect{0.055, 0.640, 0.215, 0.290},
                     "Movement", "الحركة", false),
        make_binding("look", "Mouse", ActionKind::Look, Rect{0.320, 0.060, 0.360, 0.520},
                     "Camera", "الكاميرا", true),
        make_binding("fire", "Mouse1", ActionKind::Tap, Rect{0.800, 0.585, 0.115, 0.140},
                     "Fire", "إطلاق", true, 45),
        make_binding("ads", "Mouse2", ActionKind::Hold, Rect{0.640, 0.700, 0.105, 0.105},
                     "ADS (hold)", "تصويب (استمرار)", true, 2000),
        make_binding("scope", "Mouse4", ActionKind::ScopeToggle, Rect{0.700, 0.805, 0.085, 0.085},
                     "Scope toggle", "فتح/غلق السكوب", true, 70, ScopeState::Ads),
        make_binding("jump", "Space", ActionKind::Tap, Rect{0.905, 0.790, 0.085, 0.090},
                     "Jump", "قفز", false, 60),
        make_binding("crouch", "C", ActionKind::Tap, Rect{0.815, 0.800, 0.080, 0.080},
                     "Crouch", "انحناء", false, 60),
        make_binding("prone", "Z", ActionKind::Tap, Rect{0.735, 0.875, 0.070, 0.070},
                     "Prone", "انبطاح", false, 60),
        make_binding("reload", "R", ActionKind::Tap, Rect{0.620, 0.850, 0.075, 0.075},
                     "Reload", "تعبئة", false, 60),
        make_binding("weapon1", "1", ActionKind::Tap, Rect{0.020, 0.905, 0.095, 0.055},
                     "Weapon 1", "سلاح 1", false, 55),
        make_binding("weapon2", "2", ActionKind::Tap, Rect{0.020, 0.825, 0.095, 0.055},
                     "Weapon 2", "سلاح 2", false, 55),
        make_binding("inventory", "Tab", ActionKind::Tap, Rect{0.105, 0.020, 0.060, 0.080},
                     "Inventory", "الحقيبة", false, 55),
        make_binding("map", "M", ActionKind::Tap, Rect{0.035, 0.020, 0.060, 0.080},
                     "Map", "الخريطة", false, 55),
        make_binding("lean_left", "Q", ActionKind::LeanLeft, Rect{0.300, 0.790, 0.065, 0.070},
                     "Lean left", "ميل يسار", true, 2000),
        make_binding("lean_right", "E", ActionKind::LeanRight, Rect{0.375, 0.790, 0.065, 0.070},
                     "Lean right", "ميل يمين", true, 2000),
        make_binding("vehicle", "G", ActionKind::Tap, Rect{0.430, 0.870, 0.075, 0.075},
                     "Enter/exit vehicle", "ركوب/نزول العربية", false, 60),
        make_binding("interact", "F", ActionKind::Tap, Rect{0.520, 0.800, 0.075, 0.075},
                     "Interact / pick up", "تفاعل / التقاط", false, 60),
    };

    p.sensitivity = {
        {ScopeState::Hip, 1.00},  {ScopeState::Ads, 0.85},  {ScopeState::Scope2x, 0.70},
        {ScopeState::Scope3x, 0.55}, {ScopeState::Scope4x, 0.45}, {ScopeState::Scope6x, 0.35},
        {ScopeState::Scope8x, 0.28},
    };

    // One non-combat macro only, to demonstrate the policy gate. Combat
    // sequences are rejected by audit_macros() at load *and* at save time.
    Macro bag;
    bag.id = "open_bag";
    bag.name_en = "Open inventory";
    bag.name_ar = "فتح الحقيبة";
    bag.hotkey = "CapsLock";
    bag.steps = {MacroStep{"inventory", "tap", 0}};
    p.macros = {bag};

    return p;
}

std::vector<Issue> validate(const Profile& p) {
    std::vector<Issue> out;

    if (p.schema_version != 1) {
        out.push_back(make_issue(Severity::Error, "profile.schema",
                                 "Unsupported profile schema version " + std::to_string(p.schema_version),
                                 "نسخة مخطط الملف غير مدعومة: " + std::to_string(p.schema_version),
                                 "Export the profile again from this version.",
                                 "أعد تصدير الملف من هذه النسخة."));
    }
    if (p.name.empty()) {
        out.push_back(make_issue(Severity::Warning, "profile.name", "Profile has no name",
                                 "الملف بدون اسم", "Give the profile a name.", "اكتب اسم للملف."));
    }
    if (p.dpi < 200.0 || p.dpi > 32000.0) {
        out.push_back(make_issue(Severity::Warning, "profile.dpi",
                                 "DPI outside 200-32000: look speed will be wrong",
                                 "قيمة DPI خارج النطاق 200-32000: سرعة الكاميرا هتكون غلط",
                                 "Set the DPI your mouse actually runs at.", "اكتب الـ DPI الحقيقي للماوس."));
    }
    if (p.look_scale <= 0.0 || p.look_scale > 1.0) {
        out.push_back(make_issue(Severity::Error, "look.scale", "look_scale must be in (0, 1]",
                                 "قيمة look_scale لازم تكون بين 0 و1",
                                 "Reset the look model to defaults.", "رجّع إعدادات الكاميرا للافتراضي."));
    }

    std::set<std::string> ids;
    std::set<std::string> keys;
    bool has_move = false, has_look = false, has_fire = false;

    for (const auto& b : p.bindings) {
        if (b.id.empty()) {
            out.push_back(make_issue(Severity::Error, "mapping.id", "Binding with empty id",
                                     "يوجد زر بدون معرّف", "Recreate the binding.", "أعد إنشاء الزر."));
        } else if (!ids.insert(b.id).second) {
            out.push_back(make_issue(Severity::Error, "mapping.id_dup",
                                     "Duplicate binding id: " + b.id,
                                     "معرّف مكرر للزر: " + b.id, "Rename one of them.", "غيّر اسم واحد منهم."));
        }
        if (!b.enabled) continue;

        if (b.key.empty()) {
            out.push_back(make_issue(Severity::Warning, "mapping.key",
                                     "Binding '" + b.id + "' has no key assigned",
                                     "الزر '" + b.id + "' بدون مفتاح",
                                     "Assign a key in the mapper.", "خصص مفتاح من المحرر."));
        } else if (!keys.insert(b.key).second) {
            out.push_back(make_issue(Severity::Error, "mapping.key_dup",
                                     "Key '" + b.key + "' is mapped more than once",
                                     "المفتاح '" + b.key + "' مخصص لأكثر من زر",
                                     "Pick a different key.", "اختار مفتاح تاني."));
        }

        const Rect c = b.rect.clamped();
        if (std::fabs(c.x - b.rect.x) > 1e-9 || std::fabs(c.y - b.rect.y) > 1e-9 ||
            std::fabs(c.w - b.rect.w) > 1e-9 || std::fabs(c.h - b.rect.h) > 1e-9) {
            out.push_back(make_issue(Severity::Error, "mapping.rect_bounds",
                                     "Binding '" + b.id + "' is outside the viewport (0..1)",
                                     "الزر '" + b.id + "' خارج حدود الشاشة",
                                     "Drag it back inside the screen.", "اسحبه جوه الشاشة."));
        }
        if (b.rect.area() < 0.0009) {
            out.push_back(make_issue(Severity::Info, "mapping.rect_tiny",
                                     "Binding '" + b.id + "' is very small; taps may miss",
                                     "الزر '" + b.id + "' صغير جدًا وممكن ما يتضغطش",
                                     "Enlarge it a little.", "كبّره شوية."));
        }
        if (b.hold_ms < 10 || b.hold_ms > 5000) {
            out.push_back(make_issue(Severity::Error, "mapping.hold_ms",
                                     "Binding '" + b.id + "' hold_ms out of range 10..5000",
                                     "مدة الضغط للزر '" + b.id + "' خارج النطاق 10..5000",
                                     "Use 30-80 ms for taps.", "استخدم 30-80 مللي ثانية للضغطات."));
        }
        if (b.kind == ActionKind::Move) has_move = true;
        if (b.kind == ActionKind::Look) has_look = true;
        if (b.kind == ActionKind::Tap && b.combat) has_fire = true;
    }

    if (!has_move) {
        out.push_back(make_issue(Severity::Error, "mapping.missing_move", "No movement (joystick) binding",
                                 "لا يوجد زر حركة (Joystick)",
                                 "Add a Move binding mapped to WASD.", "أضف زر Move وخصص له WASD."));
    }
    if (!has_look) {
        out.push_back(make_issue(Severity::Error, "mapping.missing_look", "No camera (mouse look) binding",
                                 "لا يوجد زر كاميرا (Mouse Look)",
                                 "Add a Look binding and drag it over the camera area.",
                                 "أضف زر Look واسحبه على مساحة الكاميرا."));
    }
    if (!has_fire) {
        out.push_back(make_issue(Severity::Warning, "mapping.missing_fire", "No fire button mapped",
                                 "لا يوجد زر إطلاق",
                                 "Map Left Mouse Button to the fire button.", "خصص زر الماوس الشمال للإطلاق."));
    }

    // Pointer-region conflicts: look and move must never share space, otherwise
    // a drag is ambiguous and the camera freezes mid-fight.
    for (const auto& a : p.bindings) {
        if (!a.enabled) continue;
        for (const auto& b : p.bindings) {
            if (&a == &b || !b.enabled) continue;
            if (a.id >= b.id) continue;
            const double r = overlap_ratio(a.rect, b.rect);
            if (r < 0.25) continue;
            const bool pointer_pair = (a.kind == ActionKind::Look && b.kind == ActionKind::Move) ||
                                      (a.kind == ActionKind::Move && b.kind == ActionKind::Look);
            if (pointer_pair) {
                out.push_back(make_issue(Severity::Error, "mapping.pointer_conflict",
                                         "Camera and movement overlap ('" + a.id + "' / '" + b.id + "')",
                                         "منطقة الكاميرا متداخلة مع الحركة ('" + a.id + "' / '" + b.id + "')",
                                         "Separate the two regions.", "افصل المنطقتين."));
            } else {
                out.push_back(make_issue(Severity::Warning, "mapping.overlap",
                                         "Controls overlap: '" + a.id + "' / '" + b.id + "'",
                                         "أزرار متداخلة: '" + a.id + "' / '" + b.id + "'",
                                         "Slight overlap is fine for big buttons.", "التداخل البسيط مقبول للأزرار الكبيرة."));
            }
        }
    }

    for (int i = 0; i < static_cast<int>(ScopeState::Count); ++i) {
        const auto s = static_cast<ScopeState>(i);
        const auto it = p.sensitivity.find(s);
        if (it == p.sensitivity.end()) {
            out.push_back(make_issue(Severity::Info, "sensitivity.missing",
                                     std::string("No sensitivity for state '") + scope_key(s) + "' - using hip",
                                     std::string("لا توجد حساسية لحالة '") + scope_key(s) + "' - هيستخدم الافتراضي",
                                     "Set it explicitly for consistent aim.",
                                     "حددها بشكل صريح لثبات التصويب."));
        } else if (it->second <= 0.0 || it->second > 10.0) {
            out.push_back(make_issue(Severity::Error, "sensitivity.range",
                                     std::string("Sensitivity for '") + scope_key(s) + "' out of range (0, 10]",
                                     std::string("حساسية '") + scope_key(s) + "' خارج النطاق (0, 10]",
                                     "Use 0.05-5.0.", "استخدم 0.05-5.0."));
        }
    }

    for (const auto& m : p.macros) {
        if (m.steps.empty()) {
            out.push_back(make_issue(Severity::Warning, "macro.empty",
                                     "Macro '" + m.id + "' has no steps",
                                     "الماكرو '" + m.id + "' فاضي",
                                     "Delete it or add steps.", "امسحه أو أضف خطوات."));
        }
    }

    const auto macro_issues = audit_macros(p);
    out.insert(out.end(), macro_issues.begin(), macro_issues.end());
    return out;
}

// ---------------------------------------------------------------------------
// Macro policy gate (compliance, enforced in code and not only in the UI).
// Legal: everything that does not touch aim, recoil, spray or rapid-fire.
// ---------------------------------------------------------------------------
std::vector<Issue> audit_macros(const Profile& p) {
    std::vector<Issue> out;
    static const std::vector<std::string> forbidden = {
        "recoil", "no-recoil", "antirecoil", "spray", "aimbot", "aim-assist", "aimassist",
        "triggerbot", "trigger-bot", "silent", "crosshair-lock", "magic", "burst-lock",
    };

    std::set<std::string> seen_ids;
    std::set<std::string> seen_hotkeys;

    for (const auto& m : p.macros) {
        const std::string blob = lower(m.id + " " + m.name_en + " " + m.name_ar);
        if (contains_any(blob, forbidden)) {
            out.push_back(make_issue(
                Severity::Error, "macro.forbidden_pattern",
                "Macro '" + m.id + "' is a combat-assist macro and is not supported",
                "الماكرو '" + m.id + "' من نوع مساعدة قتالية وغير مدعوم",
                "EUM never automates aim, recoil or rapid fire.", "التطبيق لا يوفر أي أتمتة للتصويب أو الارتداد."));
        }
        if (!seen_ids.insert(m.id).second) {
            out.push_back(make_issue(Severity::Error, "macro.id_dup", "Duplicate macro id: " + m.id,
                                     "معرّف ماكرو مكرر: " + m.id, "Rename it.", "غيّر الاسم."));
        }
        if (!m.hotkey.empty() && !seen_hotkeys.insert(m.hotkey).second) {
            out.push_back(make_issue(Severity::Error, "macro.hotkey_dup",
                                     "Two macros share the hotkey " + m.hotkey,
                                     "ماكروين على نفس المفتاح " + m.hotkey,
                                     "Assign a different hotkey.", "خصص مفتاح مختلف."));
        }
        for (const auto& b : p.bindings) {
            if (!b.enabled) continue;
            if (!m.hotkey.empty() && m.hotkey == b.key && b.combat) {
                out.push_back(make_issue(Severity::Error, "macro.hotkey_conflict",
                                         "Macro '" + m.id + "' reuses combat key " + b.key,
                                         "الماكرو '" + m.id + "' يستخدم مفتاح قتالي " + b.key,
                                         "Pick a non-combat hotkey.", "اختار مفتاح غير قتالي."));
            }
        }

        int total_wait = 0;
        for (const auto& s : m.steps) {
            total_wait += s.wait_ms;
            const Binding* b = find_binding(p, s.binding_id);
            if (b == nullptr) {
                out.push_back(make_issue(Severity::Error, "macro.binding_unknown",
                                         "Macro '" + m.id + "' references unknown binding '" + s.binding_id + "'",
                                         "الماكرو '" + m.id + "' بيشير لزر غير موجود: " + s.binding_id,
                                         "Fix or remove the step.", "صحح الخطوة أو امسحها."));
                continue;
            }
            if (b->combat) {
                out.push_back(make_issue(Severity::Error, "macro.combat_binding",
                                         "Macro '" + m.id + "' drives combat control '" + b->id + "'",
                                         "الماكرو '" + m.id + "' بيتحكم في زر قتالي: " + b->id,
                                         "Macros may only touch menus, inventory, map and vehicle controls.",
                                         "المسموح فقط أوامر القوائم والحقيبة والخريطة والعربية."));
            }
            if (s.wait_ms < 0 || s.wait_ms > 2000) {
                out.push_back(make_issue(Severity::Error, "macro.wait_range",
                                         "Macro '" + m.id + "' step delay out of range 0..2000 ms",
                                         "تأخير خطوة في الماكرو '" + m.id + "' خارج النطاق 0..2000",
                                         "Use longer, human-like delays.", "استخدم تأخير طبيعي أطول."));
            }
        }
        if (m.steps.size() > 12) {
            out.push_back(make_issue(Severity::Warning, "macro.too_long",
                                     "Macro '" + m.id + "' has more than 12 steps",
                                     "الماكرو '" + m.id + "' أكثر من 12 خطوة",
                                     "Long sequences look like automation to anti-cheat.",
                                     "التسلسلات الطويلة تبدو أتمتة لأنظمة مكافحة الغش."));
        }
        if (total_wait > 5000) {
            out.push_back(make_issue(Severity::Warning, "macro.duration",
                                     "Macro '" + m.id + "' runs longer than 5 s",
                                     "الماكرو '" + m.id + "' أطول من 5 ثواني",
                                     "Shorten it.", "قصّره."));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Serialisation
// ---------------------------------------------------------------------------
json::Value to_json(const Profile& p) {
    json::Value root = json::Value::object();
    root["schema"] = json::Value("eum.profile");
    root["schema_version"] = json::Value(p.schema_version);
    root["name"] = json::Value(p.name);
    root["game"] = json::Value(p.game);
    root["author"] = json::Value(p.author);
    root["note"] = json::Value(p.note);

    json::Value look = json::Value::object();
    look["look_scale"] = json::Value(p.look_scale);
    look["dpi"] = json::Value(p.dpi);
    look["invert_y"] = json::Value(p.invert_y);
    look["raw_input"] = json::Value(p.raw_input);
    look["lock_cursor"] = json::Value(p.lock_cursor);
    look["gyro_enabled"] = json::Value(p.gyro_enabled);
    look["gyro_gain"] = json::Value(p.gyro_gain);
    look["stick_deadzone"] = json::Value(p.stick_deadzone);
    look["hotkey_release_cursor"] = json::Value(p.hotkey_release_cursor);
    look["hotkey_toggle_mode"] = json::Value(p.hotkey_toggle_mode);
    root["look"] = look;
    root["sensitivity"] = sensitivity_json(p);

    json::Value arr = json::Value::array();
    for (const auto& b : p.bindings) {
        json::Value j = json::Value::object();
        j["id"] = json::Value(b.id);
        j["label_en"] = json::Value(b.label_en);
        j["label_ar"] = json::Value(b.label_ar);
        j["key"] = json::Value(b.key);
        j["action"] = json::Value(action_key(b.kind));
        j["rect"] = rect_json(b.rect);
        j["hold_ms"] = json::Value(b.hold_ms);
        j["scope"] = json::Value(scope_key(b.scope));
        j["combat"] = json::Value(b.combat);
        j["enabled"] = json::Value(b.enabled);
        arr.push(j);
    }
    root["bindings"] = arr;

    json::Value macros = json::Value::array();
    for (const auto& m : p.macros) {
        json::Value jm = json::Value::object();
        jm["id"] = json::Value(m.id);
        jm["name_en"] = json::Value(m.name_en);
        jm["name_ar"] = json::Value(m.name_ar);
        jm["hotkey"] = json::Value(m.hotkey);
        json::Value steps = json::Value::array();
        for (const auto& s : m.steps) {
            json::Value js = json::Value::object();
            js["binding"] = json::Value(s.binding_id);
            js["op"] = json::Value(s.op);
            js["wait_ms"] = json::Value(s.wait_ms);
            steps.push(js);
        }
        jm["steps"] = steps;
        macros.push(jm);
    }
    root["macros"] = macros;
    return root;
}

std::optional<Profile> from_json(const json::Value& v, std::vector<Issue>& issues) {
    if (!v.is_object()) {
        issues.push_back(make_issue(Severity::Error, "profile.root", "Profile root must be an object",
                                    "جذر الملف لازم يكون كائن JSON", "Use a file exported by EUM.",
                                    "استخدم ملف مصدّر من التطبيق."));
        return std::nullopt;
    }

    Profile p;
    p.schema_version = v.at("schema_version").as_int(1);
    p.name = v.at("name").as_string();
    p.game = v.at("game").as_string();
    p.author = v.at("author").as_string();
    p.note = v.at("note").as_string();

    const json::Value& look = v.at("look");
    p.look_scale = look.at("look_scale").as_number(p.look_scale);
    p.dpi = look.at("dpi").as_number(p.dpi);
    p.invert_y = look.at("invert_y").as_bool(false);
    p.raw_input = look.at("raw_input").as_bool(true);
    p.lock_cursor = look.at("lock_cursor").as_bool(true);
    p.gyro_enabled = look.at("gyro_enabled").as_bool(false);
    p.gyro_gain = look.at("gyro_gain").as_number(1.0);
    p.stick_deadzone = look.at("stick_deadzone").as_number(0.08);
    p.hotkey_release_cursor = look.at("hotkey_release_cursor").as_string();
    if (p.hotkey_release_cursor.empty()) p.hotkey_release_cursor = "F8";
    p.hotkey_toggle_mode = look.at("hotkey_toggle_mode").as_string();
    if (p.hotkey_toggle_mode.empty()) p.hotkey_toggle_mode = "F9";

    const json::Value& sens = v.at("sensitivity");
    for (const auto& [k, val] : sens.members()) {
        if (auto s = scope_from_key(k)) {
            if (val.is_number()) p.sensitivity[*s] = val.as_number();
        } else {
            issues.push_back(make_issue(Severity::Warning, "sensitivity.unknown_state",
                                        "Unknown sensitivity state '" + k + "' ignored",
                                        "حالة حساسية غير معروفة '" + k + "' تم تجاهلها"));
        }
    }

    const json::Value& bindings = v.at("bindings");
    if (!bindings.is_array()) {
        issues.push_back(make_issue(Severity::Error, "profile.bindings", "Missing 'bindings' array",
                                    "مفيش مصفوفة 'bindings'", "Re-export the profile.",
                                    "أعد تصدير الملف."));
        return std::nullopt;
    }
    for (const auto& jb : bindings.items()) {
        Binding b;
        b.id = jb.at("id").as_string();
        b.label_en = jb.at("label_en").as_string();
        b.label_ar = jb.at("label_ar").as_string();
        b.key = jb.at("key").as_string();
        const auto act = action_from_key(jb.at("action").as_string());
        if (!act) {
            issues.push_back(make_issue(Severity::Error, "binding.action",
                                        "Unknown action '" + jb.at("action").as_string() + "' for '" + b.id + "'",
                                        "نوع حركة غير معروف للزر '" + b.id + "'",
                                        "Use one of move/look/tap/hold/...", "استخدم نوع صحيح."));
            continue;
        }
        b.kind = *act;
        b.rect = rect_from_json(jb.at("rect"));
        b.hold_ms = jb.at("hold_ms").as_int(60);
        if (auto sc = scope_from_key(jb.at("scope").as_string())) b.scope = *sc;
        // Conservative default when the flag is absent: taps/holds could be
        // fire, so treat them as combat unless the file says otherwise.
        const bool default_combat = is_combat_action(b.kind) || b.kind == ActionKind::Tap ||
                                   b.kind == ActionKind::Hold;
        b.combat = jb.at("combat").as_bool(default_combat);
        b.enabled = jb.at("enabled").as_bool(true);
        p.bindings.push_back(std::move(b));
    }

    for (const auto& jm : v.at("macros").items()) {
        Macro m;
        m.id = jm.at("id").as_string();
        m.name_en = jm.at("name_en").as_string();
        m.name_ar = jm.at("name_ar").as_string();
        m.hotkey = jm.at("hotkey").as_string();
        for (const auto& js : jm.at("steps").items()) {
            MacroStep s;
            s.binding_id = js.at("binding").as_string();
            s.op = js.at("op").as_string();
            if (s.op.empty()) s.op = "tap";
            s.wait_ms = js.at("wait_ms").as_int(0);
            m.steps.push_back(std::move(s));
        }
        p.macros.push_back(std::move(m));
    }

    return p;
}

std::optional<Profile> load_profile(const std::string& path, std::vector<Issue>& issues) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        issues.push_back(make_issue(Severity::Error, "profile.io", "Cannot open " + path,
                                    "مش قادر أفتح الملف: " + path, "Check the path and permissions.",
                                    "اتأكد من المسار والأذونات."));
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str();
    const auto parsed = json::parse(text);
    if (!parsed.ok) {
        issues.push_back(make_issue(Severity::Error, "profile.json",
                                    "JSON error at offset " + std::to_string(parsed.offset) + ": " + parsed.error,
                                    "خطأ JSON عند الموضع " + std::to_string(parsed.offset) + ": " + parsed.error));
        return std::nullopt;
    }
    return from_json(parsed.value, issues);
}

bool save_profile(const std::string& path, const Profile& p, std::string& error) {
    // Never write a profile that violates the macro policy: the gate is at the
    // storage boundary, not only in the editor UI.
    const auto issues = audit_macros(p);
    for (const auto& i : issues) {
        if (i.blocking()) {
            error = i.code + ": " + i.message_en;
            return false;
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot open " + path + " for writing";
        return false;
    }
    out << json::dump(to_json(p), true) << '\n';
    if (!out.good()) {
        error = "write failed for " + path;
        return false;
    }
    return true;
}

json::Value sensitivity_json(const Profile& p) {
    json::Value v = json::Value::object();
    for (int i = 0; i < static_cast<int>(ScopeState::Count); ++i) {
        const auto s = static_cast<ScopeState>(i);
        v[scope_key(s)] = json::Value(p.sensitivity_for(s));
    }
    return v;
}

}  // namespace eum
