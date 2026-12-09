// EUM Emulator - diagnostics page: every check with its fix, one click to copy
// the exact command. Same report as `eum doctor` in the CLI.
// SPDX-License-Identifier: Apache-2.0
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Page {
    id: page
    property var backend

    background: Rectangle { color: "#010409" }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 20
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            Label {
                text: page.backend.language === "ar" ? "التشخيص" : "Diagnostics"
                color: "#f0f6fc"; font.pixelSize: 24; font.bold: true
            }
            Item { Layout.fillWidth: true }
            Label {
                text: page.backend.language === "ar" ? "النتيجة: " : "Score: "
                color: "#8b949e"
            }
            Label {
                text: page.backend.score + "/100"
                color: page.backend.score >= 80 ? "#3fb950"
                     : page.backend.score >= 50 ? "#f0b429" : "#f85149"
                font.bold: true
            }
            Button {
                text: page.backend.language === "ar" ? "إعادة الفحص" : "Re-run"
                onClicked: page.backend.runDiagnostics()
            }
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 3
            rowSpacing: 8
            columnSpacing: 8
            Repeater {
                model: [
                    { t_en: "Estimated footprint", t_ar: "الذاكرة المتوقعة",
                      v: page.backend.estimateMemory().total_mb + " MB" },
                    { t_en: "Estimated FPS", t_ar: "الـ FPS المتوقع",
                      v: page.backend.estimateFps() },
                    { t_en: "Input path", t_ar: "مسار الإدخال", v: "~1.6 ms" }
                ]
                delegate: Rectangle {
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: 64
                    color: "#0d1117"; radius: 8; border.color: "#30363d"
                    ColumnLayout {
                        anchors.centerIn: parent
                        Label {
                            text: page.backend.language === "ar" ? modelData.t_ar : modelData.t_en
                            color: "#8b949e"; font.pixelSize: 11
                        }
                        Label { text: modelData.v; color: "#f0f6fc"; font.pixelSize: 18; font.bold: true }
                    }
                }
            }
        }

        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 8
            model: page.backend.diagnosticsList()
            delegate: Rectangle {
                required property var modelData
                width: ListView.view.width
                height: Math.max(64, body.implicitHeight + 24)
                color: "#0d1117"
                radius: 8
                border.color: modelData.ok ? "#238636" : "#8b2c2c"
                RowLayout {
                    id: body
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 12
                    Label {
                        text: modelData.ok ? "✔" : "✖"
                        color: modelData.ok ? "#3fb950" : "#f85149"
                        font.pixelSize: 20
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        Label { text: modelData.title; color: "#f0f6fc"; font.bold: true }
                        Label {
                            Layout.fillWidth: true; wrapMode: Text.WordWrap
                            text: modelData.message; color: "#8b949e"; font.pixelSize: 11
                        }
                        Label {
                            visible: !modelData.ok && modelData.fix !== ""
                            Layout.fillWidth: true; wrapMode: Text.WordWrap
                            text: "→ " + modelData.fix; color: "#f0b429"; font.pixelSize: 11
                        }
                    }
                    Button {
                        visible: !modelData.ok && modelData.fix !== ""
                        text: page.backend.language === "ar" ? "نسخ الأمر" : "Copy command"
                        onClicked: {
                            var f = modelData.fix
                            var cmd = f.indexOf("DISM") !== -1
                                ? "DISM /Online /Enable-Feature /FeatureName:HypervisorPlatform /All /NoRestart"
                                : f
                            page.backend.copyToClipboard(cmd)
                        }
                    }
                }
            }
        }

        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: "#6e7681"; font.pixelSize: 10
            text: page.backend.language === "ar"
                  ? "بعد تفعيل WHPX أو تعديل الـ BIOS لازم إعادة تشغيل الويندوز، وبعدها اضغط إعادة الفحص."
                  : "Enabling WHPX or changing firmware settings requires a Windows restart before re-checking."
        }
    }
}
