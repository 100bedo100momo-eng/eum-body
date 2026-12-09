// EUM Emulator - QML <-> core bridge. The UI never re-implements logic; it calls
// the same eum-core functions the CLI and the tests use.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include "eum/config.hpp"
#include "eum/diagnostics.hpp"
#include "eum/keymap.hpp"

namespace eum::ui {

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY statusChanged)
    Q_PROPERTY(int score READ score NOTIFY statusChanged)

public:
    explicit Backend(QObject* parent = nullptr);

    QString language() const { return language_; }
    void setLanguage(const QString& lang);
    QString statusText() const { return status_; }
    bool ready() const { return ready_; }
    int score() const { return score_; }

public slots:
    // Diagnostics -----------------------------------------------------------
    void runDiagnostics();
    QVariantList diagnosticsList() const;   // [{id, ok, severity, title, message, fix}]
    int estimateFps() const;
    QVariantMap estimateMemory() const;

    // VM --------------------------------------------------------------------
    void applyPreset(const QString& key);   // low | balanced | high
    QStringList presetSummary() const;      // human readable lines
    QString qemuPlanText() const;
    bool startVm();
    void stopVm();
    bool vmRunning() const { return vm_running_; }

    // Key mapping -----------------------------------------------------------
    QVariantList bindings() const;          // for the overlay editor
    QVariantList sensibilities() const;     // per scope state
    bool setSensitivity(const QString& scope, double value);
    bool moveBinding(const QString& id, double nx, double ny);
    bool assignKey(const QString& id, const QString& key);
    bool addBinding(const QString& id, const QString& action, const QString& key);
    bool removeBinding(const QString& id);
    QStringList validationIssues() const;
    bool saveProfile(const QString& path);
    bool loadProfile(const QString& path);
    bool exportDefault(const QString& path);

    // Capture / HUD ---------------------------------------------------------
    void setHudVisible(bool visible);

    // Clipboard helper for the "copy this command" buttons in the wizard.
    Q_INVOKABLE void copyToClipboard(const QString& text);
    bool hudVisible() const { return hud_visible_; }
    QVariantMap hudSnapshot() const;        // fps, frame_time_ms, latency_ms, rss_mb

signals:
    void languageChanged();
    void statusChanged();
    void diagnosticsReady();
    void bindingsChanged();
    void vmStateChanged(bool running);
    void toast(const QString& message);

private:
    QString text(const QString& en, const QString& ar) const {
        return language_ == "ar" ? ar : en;
    }

    QString language_ = "ar";
    QString status_;
    bool ready_ = false;
    int score_ = 0;
    bool vm_running_ = false;
    bool hud_visible_ = true;

    eum::HostFacts facts_{};
    eum::VmConfig config_{};
    eum::Profile profile_;
    eum::Report report_;
};

}  // namespace eum::ui
