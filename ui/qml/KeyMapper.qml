// EUM Emulator - drag & drop key mapping overlay editor.
// The canvas is a 16:9 preview; every binding is a handle the user can drag,
// resize and bind. Right panel = sensitivities per optic state.
// SPDX-License-Identifier: Apache-2.0
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    property var backend
    property string selectedId: ""

    readonly property bool rtl: Qt.application.layoutDirection === Qt.RightToLeft

    RowLayout {
        anchors.fill: parent
        spacing: 12

        // ---------------------------------------------------------------- canvas
        Rectangle {
            id: canvasFrame
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: "#0d1117"
            border.color: "#30363d"
            radius: 8

            Item {
                id: canvas
                // Keep a stable 16:9 game viewport; all rects are normalised.
                readonly property real vw: Math.min(parent.width - 24, (parent.height - 24) * 16 / 9)
                readonly property real vh: vw * 9 / 16
                width: vw
                height: vh
                anchors.centerIn: parent

                Rectangle {
                    anchors.fill: parent
                    color: "#111820"
                    border.color: "#21262d"
                    // Placeholder for the live screenshot / frozen frame.
                    Text {
                        anchors.centerIn: parent
                        text: root.rtl ? "معاينة اللعبة" : "Game preview"
                        color: "#30363d"
                        font.pixelSize: 18
                    }
                }

                Repeater {
                    model: root.backend ? root.backend.bindings() : []

                    delegate: Rectangle {
                        required property var modelData
                        id: handle
                        x: modelData.x * canvas.width
                        y: modelData.y * canvas.height
                        width: modelData.w * canvas.width
                        height: modelData.h * canvas.height
                        radius: 8
                        color: modelData.combat ? "#7f1d1d" : "#1e3a5f"
                        border.color: root.selectedId === modelData.id ? "#f0b429"
                                                                       : (modelData.combat ? "#dc2626" : "#3b82f6")
                        border.width: root.selectedId === modelData.id ? 3 : 1
                        opacity: modelData.enabled ? 0.92 : 0.35

                        Column {
                            anchors.centerIn: parent
                            spacing: 2
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: modelData.label
                                color: "white"
                                font.pixelSize: 11
                                font.bold: true
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: modelData.key
                                color: "#cbd5e1"
                                font.pixelSize: 10
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            drag.target: handle
                            drag.minimumX: 0
                            drag.minimumY: 0
                            drag.maximumX: canvas.width - handle.width
                            drag.maximumY: canvas.height - handle.height
                            onClicked: root.selectedId = modelData.id
                            onReleased: {
                                // Persist the drop: the core clamps and validates.
                                root.backend.moveBinding(modelData.id,
                                                         (handle.x + handle.width / 2) / canvas.width,
                                                         (handle.y + handle.height / 2) / canvas.height)
                            }
                        }

                        // Resize grip (bottom-right).
                        Rectangle {
                            width: 14
                            height: 14
                            radius: 3
                            color: "#f0b429"
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: -4
                            visible: root.selectedId === modelData.id
                            MouseArea {
                                anchors.fill: parent
                                property real startW
                                property real startH
                                onPressed: { startW = handle.width; startH = handle.height }
                                onPositionChanged: {
                                    handle.width = Math.max(24, startW + mouse.x)
                                    handle.height = Math.max(24, startH + mouse.y)
                                }
                            }
                        }
                    }
                }
            }

            // Empty-state hint
            Text {
                visible: root.backend && root.backend.bindings().length === 0
                anchors.centerIn: parent
                color: "#8b949e"
                text: root.rtl ? "اسحب زر جديد من القائمة على اليسار" : "Drag a control from the left panel"
            }
        }

        // --------------------------------------------------------------- side panel
        Rectangle {
            Layout.preferredWidth: 340
            Layout.fillHeight: true
            color: "#0d1117"
            border.color: "#30363d"
            radius: 8

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                spacing: 8

                Label {
                    text: root.rtl ? "الحساسية لكل سكوب" : "Sensitivity per optic"
                    color: "#f0f6fc"
                    font.bold: true
                    font.pixelSize: 14
                }

                Repeater {
                    model: root.backend ? root.backend.sensibilities() : []
                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        Label {
                            text: modelData.scope
                            color: "#8b949e"
                            Layout.preferredWidth: 44
                        }
                        Slider {
                            Layout.fillWidth: true
                            from: 0.05
                            to: 2.0
                            stepSize: 0.01
                            value: modelData.value
                            onMoved: root.backend.setSensitivity(modelData.scope, value)
                        }
                        Label {
                            text: Number(modelData.value).toFixed(2)
                            color: "#f0f6fc"
                            Layout.preferredWidth: 34
                        }
                        Label {
                            text: Number(modelData.cm360).toFixed(1) + "cm"
                            color: "#6e7681"
                            Layout.preferredWidth: 52
                        }
                    }
                }

                Rectangle { Layout.fillWidth: true; height: 1; color: "#21262d" }

                Label {
                    text: root.rtl ? "خصّص مفتاح" : "Assign key"
                    color: "#f0f6fc"
                    font.bold: true
                }
                ComboBox {
                    id: keyBox
                    Layout.fillWidth: true
                    model: ["Mouse1", "Mouse2", "Mouse3", "Mouse4", "Mouse5",
                            "Space", "R", "F", "G", "C", "Z", "Tab", "M", "1", "2", "Q", "E"]
                }
                Button {
                    Layout.fillWidth: true
                    enabled: root.selectedId !== ""
                    text: root.rtl ? "تطبيق على الزر المحدد" : "Apply to selected"
                    onClicked: root.backend.assignKey(root.selectedId, keyBox.currentText)
                }

                Rectangle { Layout.fillWidth: true; height: 1; color: "#21262d" }

                Label {
                    text: root.rtl ? "فحص البروفايل" : "Profile validation"
                    color: "#f0f6fc"
                    font.bold: true
                }
                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    TextArea {
                        readOnly: true
                        wrapMode: TextArea.Wrap
                        color: "#e6edf3"
                        text: root.backend ? root.backend.validationIssues().join("\n") : ""
                        font.pixelSize: 11
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Button {
                        text: root.rtl ? "حفظ" : "Save"
                        onClicked: fileDialog.mode = "save"
                        // The real build opens a QFileDialog through the backend.
                    }
                    Button {
                        text: root.rtl ? "استيراد" : "Import"
                        onClicked: fileDialog.mode = "load"
                    }
                }
            }
        }
    }

    // Placeholder: native dialogs are provided by the backend in the real build.
    QtObject { id: fileDialog; property string mode: "" }
}
