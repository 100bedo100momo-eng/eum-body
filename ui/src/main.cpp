// EUM Emulator - Qt entry point.
// SPDX-License-Identifier: Apache-2.0
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>

#include "backend.hpp"

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("EUM");
    app.setApplicationVersion("0.1.0-prototype");
    app.setOrganizationName("EUM");

    // Arabic is the default UI language; QML mirrors layouts through
    // Qt.application.layoutDirection.
    QGuiApplication::setLayoutDirection(Qt::RightToLeft);
    QQuickStyle::setStyle("Basic");

    eum::ui::Backend backend;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("backend", &backend);

    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
        []() { QCoreApplication::exit(-1); }, Qt::QueuedConnection);

    engine.loadFromModule("Eum", "Main");
    if (engine.rootObjects().isEmpty()) return -1;
    return app.exec();
}
