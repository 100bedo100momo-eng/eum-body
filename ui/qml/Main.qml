// EUM Emulator - main window shell (sidebar + pages + HUD overlay).
// SPDX-License-Identifier: Apache-2.0
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

ApplicationWindow {
    id: win
    width: 1280
    height: 800
    visible: true
    title: "EUM"
    color: "#010409"
    // Arabic first: layoutDirection drives every mirrored component below.
    LayoutMirroring.enabled: backend.language === "ar"
    LayoutMirroring.childrenInherit: true

    property int page: 0

    // The legal notice is not dismissible once: the user must accept it.
    property bool acceptedRisk: false

    Component.onCompleted: {
        if (!acceptedRisk) firstRun.open()
    }

    header: ToolBar {
        background: Rectangle { color: "#0d1117" }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 12

            Label {
                text: "EUM"
                color: "#f0f6fc"
                font.pixelSize: 20
                font.bold: true
            }
            Label {
                text: backend.statusText
                color: backend.ready ? "#3fb950" : "#f85149"
                font.pixelSize: 12
                Layout.leftMargin: 8
            }
            Item { Layout.fillWidth: true }

            Label {
                text: Math.round(backend.score) + "/100"
                color: "#8b949e"
            }
            Button {
                text: backend.language === "ar" ? "EN" : "ع"
                onClicked: backend.language = backend.language === "ar" ? "en" : "ar"
                implicitWidth: 42
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // ------------------------------------------------------------- sidebar
        Rectangle {
            Layout.preferredWidth: 210
            Layout.fillHeight: true
            color: "#0d1117"

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 6

                Repeater {
                    model: [
                        { en: "Play", ar: "تشغيل" },
                        { en: "Key mapping", ar: "تخصيص الأزرار" },
                        { en: "Settings", ar: "الإعدادات" },
                        { en: "Diagnostics", ar: "التشخيص" },
                        { en: "About", ar: "حول" }
                    ]
                    delegate: Button {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        text: backend.language === "ar" ? modelData.ar : modelData.en
                        checkable: true
                        checked: win.page === index
                        onClicked: win.page = index
                    }
                }

                Item { Layout.fillHeight: true }

                // FPS/latency HUD toggle (optional overlay, off by default in game)
                CheckBox {
                    text: backend.language === "ar" ? "عرض FPS/الزمن" : "Show FPS/latency"
                    checked: backend.hudVisible
                    onToggled: backend.setHudVisible(checked)
                }
                Label {
                    text: backend.language === "ar"
                          ? "مفيش إعلانات. مفيش تليمتري."
                          : "No ads. No telemetry."
                    color: "#3fb950"
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }

        StackLayout {
            currentIndex: win.page
            Layout.fillWidth: true
            Layout.fillHeight: true

            // 0 - Play ---------------------------------------------------------
            Page {
                background: Rectangle { color: "#010409" }
                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 80, 760)
                    spacing: 14

                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: backend.language === "ar" ? "جاهز للعب" : "Ready to play"
                        color: "#f0f6fc"
                        font.pixelSize: 26
                        font.bold: true
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 160
                        color: "#0d1117"
                        radius: 10
                        border.color: "#30363d"
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 16
                            Repeater {
                                model: backend.presetSummary()
                                delegate: Label {
                                    required property string modelData
                                    text: modelData
                                    color: "#c9d1d9"
                                    font.family: "Consolas"
                                }
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Button {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 48
                            text: backend.language === "ar" ? "تشغيل سريع" : "Quick start"
                            highlighted: true
                            enabled: !backend.vmRunning
                            onClicked: backend.startVm()
                        }
                        Button {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 48
                            text: backend.language === "ar" ? "إيقاف" : "Stop"
                            enabled: backend.vmRunning
                            onClicked: backend.stopVm()
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: "#f0883e"
                        font.pixelSize: 11
                        text: backend.language === "ar"
                              ? "⚠ PUBG Mobile بتكتشف المحاكيات وTencent بتدعم GameLoop رسميًا فقط. الحظر ممكن وممكن يكون نهائي، والقرار بيدهم. التطبيق مش بيحاول إخفاء إنه محاكي."
                              : "⚠ PUBG Mobile can detect emulators; Tencent officially supports GameLoop only. Bans are possible and may be permanent. EUM never tries to hide that it is an emulator."
                    }
                }
            }

            // 1 - Key mapper
            KeyMapper { backend: backend }

            // 2 - Settings
            SettingsPage { backend: backend }

            // 3 - Diagnostics
            DiagnosticsPage { backend: backend }

            // 4 - About
            Page {
                background: Rectangle { color: "#010409" }
                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 80, 720)
                    spacing: 8
                    Label {
                        text: "EUM 0.1.0-prototype"
                        color: "#f0f6fc"; font.pixelSize: 20; font.bold: true
                    }
                    Label {
                        Layout.fillWidth: true; wrapMode: Text.WordWrap; color: "#8b949e"
                        text: backend.language === "ar"
                              ? "مبني على QEMU (GPLv2) وAOSP (Apache-2.0) وgfxstream وANGLE. المصدر متاح، التراخيص في THIRD_PARTY_LICENSES.md. مفيش أي ميزة غش: مفيش Aimbot ولا Anti-recoil ولا أي أتمتة للتصويب."
                              : "Built on QEMU (GPLv2), AOSP (Apache-2.0), gfxstream and ANGLE. Sources and licenses ship with the app. No cheating features: no aimbot, no anti-recoil, no aim automation."
                    }
                    Label {
                        Layout.fillWidth: true; wrapMode: Text.WordWrap; color: "#8b949e"
                        text: "PUBG Mobile is a trademark of Tencent. EUM is not affiliated with or endorsed by Tencent."
                    }
                }
            }
        }
    }

    // ---------------------------------------------------------------- HUD overlay
    Rectangle {
        visible: backend.hudVisible && backend.vmRunning
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 12
        width: hudText.implicitWidth + 16
        height: hudText.implicitHeight + 10
        color: "#aa0d1117"
        radius: 6
        Text {
            id: hudText
            anchors.centerIn: parent
            color: "#3fb950"
            font.family: "Consolas"
            font.pixelSize: 12
            text: {
                var h = backend.hudSnapshot()
                return "FPS " + h.fps + "  |  " + Number(h.frame_ms).toFixed(2) + " ms\n"
                     + "input " + Number(h.latency_ms).toFixed(2) + " ms  |  " + h.rss_mb + " MB"
            }
        }
    }

    FirstRun {
        id: firstRun
        backend: backend
        onAccepted: win.acceptedRisk = true
    }
}
