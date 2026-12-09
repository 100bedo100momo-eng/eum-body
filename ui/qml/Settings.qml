// EUM Emulator - settings page. Simple by default; advanced knobs live behind
// the "Advanced" switch (the brief's requirement: normal users see presets).
// SPDX-License-Identifier: Apache-2.0
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Page {
    id: page
    property var backend
    property bool advanced: false

    background: Rectangle { color: "#010409" }

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth

        ColumnLayout {
            width: Math.min(page.width - 48, 820)
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 14

            Label {
                text: page.backend.language === "ar" ? "الإعدادات" : "Settings"
                color: "#f0f6fc"; font.pixelSize: 24; font.bold: true
                Layout.topMargin: 18
            }

            // ---------------------------------------------------------- presets
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: presets.implicitHeight + 24
                color: "#0d1117"; radius: 8; border.color: "#30363d"
                ColumnLayout {
                    id: presets
                    anchors.fill: parent; anchors.margins: 12
                    Label {
                        text: page.backend.language === "ar" ? "الأداء" : "Performance"
                        color: "#f0f6fc"; font.bold: true
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Repeater {
                            model: [{ k: "low", t: "Low" }, { k: "balanced", t: "Balanced" }, { k: "high", t: "High" }]
                            delegate: Button {
                                required property var modelData
                                Layout.fillWidth: true
                                text: modelData.t
                                onClicked: page.backend.applyPreset(modelData.k)
                            }
                        }
                    }
                    Repeater {
                        model: page.backend.presetSummary()
                        delegate: Label {
                            required property string modelData
                            text: modelData; color: "#8b949e"; font.pixelSize: 11
                            font.family: "Consolas"
                        }
                    }
                }
            }

            // ------------------------------------------------------------ audio
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 92
                color: "#0d1117"; radius: 8; border.color: "#30363d"
                ColumnLayout {
                    anchors.fill: parent; anchors.margins: 12
                    Label {
                        text: page.backend.language === "ar" ? "الصوت" : "Audio"
                        color: "#f0f6fc"; font.bold: true
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Label { text: "WASAPI"; color: "#8b949e" }
                        Item { Layout.fillWidth: true }
                        CheckBox {
                            text: page.backend.language === "ar" ? "حصري (exclusive)" : "Exclusive mode"
                        }
                    }
                    Label {
                        Layout.fillWidth: true; wrapMode: Text.WordWrap
                        color: "#6e7681"; font.pixelSize: 10
                        text: page.backend.language === "ar"
                              ? "الوضع الحصري بيقلل التأخير لكنه بيمنع التطبيقات التانية من الصوت أثناء اللعب."
                              : "Exclusive mode lowers latency but blocks other apps from using the device while playing."
                    }
                }
            }

            // -------------------------------------------------------- advanced
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: adv.implicitHeight + 24
                color: "#0d1117"; radius: 8; border.color: "#30363d"
                ColumnLayout {
                    id: adv
                    anchors.fill: parent; anchors.margins: 12
                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            text: page.backend.language === "ar" ? "متقدم" : "Advanced"
                            color: "#f0f6fc"; font.bold: true
                        }
                        Item { Layout.fillWidth: true }
                        Switch {
                            checked: page.advanced
                            onToggled: page.advanced = checked
                        }
                    }

                    ColumnLayout {
                        visible: page.advanced
                        Layout.fillWidth: true
                        spacing: 8

                        RowLayout {
                            Label { text: "vCPU"; color: "#8b949e"; Layout.preferredWidth: 120 }
                            SpinBox { from: 1; to: 16; value: 4; Layout.fillWidth: true }
                        }
                        RowLayout {
                            Label { text: "RAM (MB)"; color: "#8b949e"; Layout.preferredWidth: 120 }
                            SpinBox { from: 1024; to: 16384; stepSize: 512; value: 3072; Layout.fillWidth: true }
                        }
                        RowLayout {
                            Label { text: page.backend.language === "ar" ? "واجهة الرسوم" : "Graphics API"
                                    color: "#8b949e"; Layout.preferredWidth: 120 }
                            ComboBox { model: ["Auto", "DirectX 11", "Vulkan", "OpenGL"]; Layout.fillWidth: true }
                        }
                        RowLayout {
                            Label { text: "FPS cap"; color: "#8b949e"; Layout.preferredWidth: 120 }
                            ComboBox { model: ["30", "60", "90", "120"]; currentIndex: 1; Layout.fillWidth: true }
                        }
                        CheckBox { text: page.backend.language === "ar" ? "VSync" : "VSync" }
                        CheckBox {
                            checked: true
                            text: page.backend.language === "ar" ? "إقلاع سريع (Snapshot)" : "Quick Boot (snapshot)"
                        }
                        CheckBox {
                            text: page.backend.language === "ar" ? "أولوية عملية عالية أثناء اللعب" : "High process priority while playing"
                        }
                        Rectangle { Layout.fillWidth: true; height: 1; color: "#21262d" }
                        Label {
                            Layout.fillWidth: true; wrapMode: Text.WordWrap
                            color: "#6e7681"; font.pixelSize: 10
                            text: page.backend.language === "ar"
                                  ? "تحذير: تغيير عدد الأنوية أو الذاكرة بيلغي الـ Quick Boot snapshot (لأن حالة الذاكرة اتغيرت)."
                                  : "Changing vCPU or RAM invalidates the Quick Boot snapshot (the saved memory state no longer matches)."
                        }
                    }
                }
            }

            // -------------------------------------------------------- privacy
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 120
                color: "#0d1117"; radius: 8; border.color: "#30363d"
                ColumnLayout {
                    anchors.fill: parent; anchors.margins: 12
                    Label {
                        text: page.backend.language === "ar" ? "الخصوصية" : "Privacy"
                        color: "#f0f6fc"; font.bold: true
                    }
                    CheckBox {
                        text: page.backend.language === "ar"
                              ? "إرسال تقارير أعطال (بدون بيانات شخصية) — مقفول افتراضيًا"
                              : "Send crash reports (no personal data) — off by default"
                    }
                    CheckBox {
                        text: page.backend.language === "ar" ? "تحديثات تلقائية" : "Automatic updates"
                    }
                    Label {
                        Layout.fillWidth: true; wrapMode: Text.WordWrap; color: "#6e7681"; font.pixelSize: 10
                        text: page.backend.language === "ar"
                              ? "مفيش تحليلات ولا تتبع. التقرير بيتبعت بس بموافقتك وبعد ما تشوف محتواه."
                              : "No analytics, no tracking. Reports are only sent after you see and approve their content."
                    }
                }
            }
            Item { Layout.preferredHeight: 24 }
        }
    }
}
