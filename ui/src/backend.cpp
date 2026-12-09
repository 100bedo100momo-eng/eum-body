// EUM Emulator - QML <-> core bridge implementation.
// SPDX-License-Identifier: Apache-2.0
#include "backend.hpp"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>

#include <algorithm>

#include "eum/diagnostics.hpp"
#include "eum/input.hpp"
#include "eum/vmm.hpp"

namespace eum::ui {

Backend::Backend(QObject* parent) : QObject(parent) {
    facts_ = probe_host();
    config_ = make_config(facts_, Preset::Balanced);
    profile_ = default_shooter_profile();
    report_ = run_diagnostics(facts_, config_);
    ready_ = report_.ready;
    score_ = report_.score;
    status_ = text("Ready", "جاهز");
}

void Backend::setLanguage(const QString& lang) {
    if (lang == language_) return;
    language_ = lang;
    emit languageChanged();
    emit statusChanged();
    emit diagnosticsReady();
}

void Backend::runDiagnostics() {
    facts_ = probe_host();
    config_ = make_config(facts_, config_.preset);
    report_ = run_diagnostics(facts_, config_);
    ready_ = report_.ready;
    score_ = report_.score;
    status_ = ready_ ? text("Ready to start", "جاهز للتشغيل")
                     : text("Blocking issues found - see Diagnostics",
                            "في مشاكل مانعة - راجع التشخيص");
    emit diagnosticsReady();
    emit statusChanged();
}

QVariantList Backend::diagnosticsList() const {
    QVariantList out;
    for (const auto& c : report_.checks) {
        QVariantMap m;
        m["id"] = QString::fromStdString(c.id);
        m["ok"] = c.ok;
        m["severity"] = QString::fromLatin1(severity_key(c.detail.severity));
        m["title"] = text(QString::fromStdString(c.title_en), QString::fromStdString(c.title_ar));
        m["message"] = text(QString::fromStdString(c.detail.message_en),
                            QString::fromStdString(c.detail.message_ar));
        m["fix"] = text(QString::fromStdString(c.detail.fix_en),
                        QString::fromStdString(c.detail.fix_ar));
        out.append(m);
    }
    return out;
}

int Backend::estimateFps() const { return estimate_fps_ceiling(config_, facts_); }

QVariantMap Backend::estimateMemory() const {
    QVariantMap m;
    m["guest_mb"] = config_.ram_mb;
    m["total_mb"] = static_cast<qulonglong>(estimate_total_mb(config_));
    m["host_mb"] = static_cast<qulonglong>(facts_.ram_total_mb);
    return m;
}

void Backend::applyPreset(const QString& key) {
    config_ = make_config(facts_, preset_from_key(key.toStdString()));
    profile_ = profile_;  // unchanged; preset only touches the VM
    emit diagnosticsReady();
    emit statusChanged();
    emit toast(text("Preset applied", "تم تطبيق الإعداد"));
}

QStringList Backend::presetSummary() const {
    const QemuPlan plan = build_plan(config_, facts_);
    const LatencyBudget budget;
    QStringList lines;
    lines << text(QString("vCPU: %1   RAM: %2 MB").arg(config_.cores).arg(config_.ram_mb),
                  QString("أنوية: %1   ذاكرة: %2 ميجا").arg(config_.cores).arg(config_.ram_mb));
    QString gfx = QString::fromLatin1(gfx_api_key(config_.gfx_api)).toUpper();
    lines << text(QString("GPU: %1 + %2   FPS cap: %3")
                      .arg(config_.display == DisplayBackend::Gfxstream ? "gfxstream" : "virgl", gfx)
                      .arg(config_.fps_cap),
                  QString("الرسم: gfxstream + %1   سقف: %2 إطار").arg(gfx).arg(config_.fps_cap));
    lines << text(QString("Accel: %1   Input path: %2 us")
                      .arg(QString::fromLatin1(accel_key(plan.accel)))
                      .arg(budget.input_to_guest_us()),
                  QString("التسريع: %1   مسار الإدخال: %2 ميكروثانية")
                      .arg(QString::fromLatin1(accel_key(plan.accel)))
                      .arg(budget.input_to_guest_us()));
    lines << text(QString("Resolution: %1x%2 @ %3 DPI")
                      .arg(config_.width).arg(config_.height).arg(config_.dpi),
                  QString("الدقة: %1x%2 @ %3").arg(config_.width).arg(config_.height).arg(config_.dpi));
    return lines;
}

QString Backend::qemuPlanText() const {
    return QString::fromStdString(build_plan(config_, facts_).command_line());
}

bool Backend::startVm() {
    const auto issues = validate_config(config_, facts_);
    if (has_blocking(issues)) {
        emit toast(text("Cannot start: fix the blocking issues first",
                        "مش ممكن التشغيل: صلّح المشاكل المانعة الأول"));
        return false;
    }
    // Real implementation: win::launch_vm(build_plan(...)) + QMP handshake.
    vm_running_ = true;
    emit vmStateChanged(true);
    emit toast(text("Starting VM…", "بنشغّل الـ VM…"));
    return true;
}

void Backend::stopVm() {
    vm_running_ = false;
    emit vmStateChanged(false);
}

QVariantList Backend::bindings() const {
    QVariantList out;
    for (const auto& b : profile_.bindings) {
        QVariantMap m;
        m["id"] = QString::fromStdString(b.id);
        m["key"] = QString::fromStdString(b.key);
        m["action"] = QString::fromLatin1(action_key(b.kind));
        m["label"] = text(QString::fromStdString(b.label_en), QString::fromStdString(b.label_ar));
        m["x"] = b.rect.x;
        m["y"] = b.rect.y;
        m["w"] = b.rect.w;
        m["h"] = b.rect.h;
        m["combat"] = b.combat;
        m["enabled"] = b.enabled;
        out.append(m);
    }
    return out;
}

QVariantList Backend::sensibilities() const {
    QVariantList out;
    SensitivityModel model(profile_);
    for (int i = 0; i < static_cast<int>(ScopeState::Count); ++i) {
        const auto s = static_cast<ScopeState>(i);
        QVariantMap m;
        m["scope"] = QString::fromLatin1(scope_key(s));
        m["value"] = profile_.sensitivity_for(s);
        m["cm360"] = model.cm_per_360(s);
        out.append(m);
    }
    return out;
}

bool Backend::setSensitivity(const QString& scope, double value) {
    auto s = scope_from_key(scope.toStdString());
    if (!s || value <= 0.0 || value > 10.0) return false;
    profile_.sensitivity[*s] = value;
    emit bindingsChanged();
    return true;
}

bool Backend::moveBinding(const QString& id, double nx, double ny) {
    for (auto& b : profile_.bindings) {
        if (b.id != id.toStdString()) continue;
        Rect r = b.rect;
        // nx/ny are the new centre in the editor canvas; keep the size.
        r.x = nx - r.w * 0.5;
        r.y = ny - r.h * 0.5;
        b.rect = r.clamped();
        emit bindingsChanged();
        return true;
    }
    return false;
}

bool Backend::assignKey(const QString& id, const QString& key) {
    for (auto& b : profile_.bindings) {
        if (b.id != id.toStdString()) continue;
        b.key = key.toStdString();
        // Reject silently overriding another binding on the same key: the
        // editor asks before calling, and validation reports it afterwards.
        emit bindingsChanged();
        return true;
    }
    return false;
}

bool Backend::addBinding(const QString& id, const QString& action, const QString& key) {
    const auto act = action_from_key(action.toStdString());
    if (!act) return false;
    Binding b;
    b.id = id.toStdString();
    b.key = key.toStdString();
    b.kind = *act;
    b.label_en = id.toStdString();
    b.label_ar = id.toStdString();
    b.rect = Rect{0.45, 0.45, 0.08, 0.08};
    b.combat = is_combat_action(*act);
    profile_.bindings.push_back(b);
    emit bindingsChanged();
    return true;
}

bool Backend::removeBinding(const QString& id) {
    auto& v = profile_.bindings;
    const auto it = std::find_if(v.begin(), v.end(), [&](const Binding& b) {
        return b.id == id.toStdString();
    });
    if (it == v.end()) return false;
    v.erase(it);
    emit bindingsChanged();
    return true;
}

QStringList Backend::validationIssues() const {
    QStringList out;
    for (const auto& i : validate(profile_)) {
        out << QString("[%1] %2").arg(QString::fromLatin1(severity_key(i.severity)),
                                      text(QString::fromStdString(i.message_en),
                                           QString::fromStdString(i.message_ar)));
    }
    return out;
}

bool Backend::saveProfile(const QString& path) {
    std::string err;
    if (!eum::save_profile(path.toStdString(), profile_, err)) {
        emit toast(QString::fromStdString(err));
        return false;
    }
    emit toast(text("Profile saved", "تم حفظ البروفايل"));
    return true;
}

bool Backend::loadProfile(const QString& path) {
    std::vector<Issue> issues;
    auto p = eum::load_profile(path.toStdString(), issues);
    if (!p || has_blocking(validate(*p))) {
        emit toast(text("Profile rejected - see validation", "البروفايل مرفوض - راجع التحقق"));
        return false;
    }
    profile_ = *p;
    emit bindingsChanged();
    return true;
}

bool Backend::exportDefault(const QString& path) {
    std::string err;
    return eum::save_profile(path.toStdString(), default_shooter_profile(), err);
}

void Backend::copyToClipboard(const QString& text) {
    if (auto* cb = QGuiApplication::clipboard()) cb->setText(text);
    emit toast(text);
}

void Backend::setHudVisible(bool visible) {
    hud_visible_ = visible;
    emit statusChanged();
}

QVariantMap Backend::hudSnapshot() const {
    QVariantMap m;
    // Filled by the render loop in the real build.
    m["fps"] = 0;
    m["frame_ms"] = 0.0;
    m["latency_ms"] = 0.0;
    m["rss_mb"] = 0;
    return m;
}

}  // namespace eum::ui
