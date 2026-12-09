// EUM Emulator - first-run wizard: legal notice, then environment checks with
// Arabic step-by-step fixes. No VM starts before all blocking checks pass.
// SPDX-License-Identifier: Apache-2.0
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Dialog {
    id: wizard
    property var backend
    signal accepted()

    modal: true
    closePolicy: Popup.NoAutoClose
    anchors.centerIn: parent
    width: 720
    height: 600
    padding: 0

    property int step: 0
    property bool riskChecked: false

    background: Rectangle {
        color: "#0d1117"
        border.color: "#30363d"
        radius: 10
    }

    contentItem: ColumnLayout {
        spacing: 0

        // Progress
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 16
            spacing: 8
            Repeater {
                model: 3
                delegate: Rectangle {
                    required property int index
                    Layout.fillWidth: true
                    height: 4
                    radius: 2
                    color: index <= wizard.step ? "#3fb950" : "#21262d"
                }
            }
        }

        StackLayout {
            currentIndex: wizard.step
            Layout.fillWidth: true
            Layout.fillHeight: true

            // ---------------------------------------------------- step 0: legal
            ColumnLayout {
                Layout.margins: 24
                spacing: 12
                Label {
                    text: wizard.backend.language === "ar" ? "قبل ما نبدأ" : "Before we start"
                    color: "#f0f6fc"; font.pixelSize: 24; font.bold: true
                }
                Label {
                    Layout.fillWidth: true; wrapMode: Text.WordWrap; color: "#c9d1d9"
                    text: wizard.backend.language === "ar"
                          ? "EUM محاكي أندرويد. هو مش تابع لـ Tencent ولا لـ PUBG Mobile، ومش بيحاول يخفي إنه محاكي.\n\n• PUBG Mobile بتدعم GameLoop رسميًا فقط، وأي محاكي تاني ممكن يتم كشفه وحظر الحساب — والقرار بيد Tencent.\n• مفيش أي ميزة غش هنا: مفيش Aimbot ولا Anti-recoil ولا أي أتمتة للتصويب أو الارتداد.\n• مفيش إعلانات ومفيش تليمتري افتراضي.\n\nالاستخدام على مسؤوليتك."
                          : "EUM is an Android emulator. It is not affiliated with Tencent or PUBG Mobile, and it does not hide that it is an emulator.\n\n• PUBG Mobile officially supports GameLoop only; other emulators may be detected and accounts may be banned — that decision belongs to Tencent.\n• No cheating features exist here: no aimbot, no anti-recoil, no aim automation.\n• No ads and no telemetry by default.\n\nUse at your own risk."
                }
                CheckBox {
                    id: riskBox
                    text: wizard.backend.language === "ar"
                          ? "فهمت المخاطر وأوافق على المتابعة"
                          : "I understand the risk and want to continue"
                    onToggled: wizard.riskChecked = checked
                }
                Item { Layout.fillHeight: true }
            }

            // ----------------------------------------------- step 1: environment
            ColumnLayout {
                Layout.margins: 24
                spacing: 10
                Label {
                    text: wizard.backend.language === "ar" ? "فحص الجهاز" : "Checking your PC"
                    color: "#f0f6fc"; font.pixelSize: 24; font.bold: true
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: wizard.backend.diagnosticsList()
                    delegate: Rectangle {
                        required property var modelData
                        width: ListView.view.width
                        height: row.implicitHeight + 20
                        color: "#161b22"
                        radius: 6
                        RowLayout {
                            id: row
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 10
                            Label {
                                text: modelData.ok ? "✔" : "✖"
                                color: modelData.ok ? "#3fb950" : "#f85149"
                                font.pixelSize: 18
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
                                text: wizard.backend.language === "ar" ? "نسخ" : "Copy"
                                onClicked: {
                                    if (modelData.fix.indexOf("DISM") !== -1) {
                                        backend.copyToClipboard("DISM /Online /Enable-Feature /FeatureName:HypervisorPlatform /All /NoRestart")
                                    } else if (modelData.fix.indexOf("powercfg") !== -1) {
                                        backend.copyToClipboard("powercfg /setactive SCHEME_MIN")
                                    }
                                }
                            }
                        }
                    }
                }
                Button {
                    text: wizard.backend.language === "ar" ? "إعادة الفحص" : "Re-check"
                    onClicked: wizard.backend.runDiagnostics()
                }
            }

            // ---------------------------------------------------- step 2: preset
            ColumnLayout {
                Layout.margins: 24
                spacing: 12
                Label {
                    text: wizard.backend.language === "ar" ? "اختار الأداء" : "Pick a performance profile"
                    color: "#f0f6fc"; font.pixelSize: 24; font.bold: true
                }
                Repeater {
                    model: [
                        { key: "low", ar: "منخفض — لأجهزة 4–8 جيجا", en: "Low — for 4–8 GB machines",
                          arDetail: "دقة 720p، 30 إطار، 2 جيجا ذاكرة. الأنسب للأجهزة الضعيفة.",
                          enDetail: "720p, 30 FPS, 2 GB guest RAM. Best for weak hardware." },
                        { key: "balanced", ar: "متوازن — الموصى به", en: "Balanced — recommended",
                          arDetail: "900p، 60 إطار، 3 جيجا ذاكرة.",
                          enDetail: "900p, 60 FPS, 3 GB guest RAM." },
                        { key: "high", ar: "عالي — أجهزة قوية", en: "High — strong hardware",
                          arDetail: "1080p، 90 إطار، 4 جيجا ذاكرة. محتاج 8 أنوية وذاكرة 16 جيجا+.",
                          enDetail: "1080p, 90 FPS, 4 GB guest RAM. Needs 8 cores and 16 GB+." }
                    ]
                    delegate: RadioButton {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        text: (wizard.backend.language === "ar" ? modelData.ar : modelData.en)
                              + "\n" + (wizard.backend.language === "ar" ? modelData.arDetail : modelData.enDetail)
                        checked: index === 1
                        onToggled: if (checked) wizard.backend.applyPreset(modelData.key)
                    }
                }
                Item { Layout.fillHeight: true }
            }
        }

        // Footer
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 16
            Button {
                text: wizard.backend.language === "ar" ? "رجوع" : "Back"
                enabled: wizard.step > 0
                onClicked: wizard.step--
            }
            Item { Layout.fillWidth: true }
            Button {
                text: wizard.step < 2
                      ? (wizard.backend.language === "ar" ? "التالي" : "Next")
                      : (wizard.backend.language === "ar" ? "ابدأ" : "Start")
                highlighted: true
                enabled: (wizard.step !== 0 || wizard.riskChecked)
                         && (wizard.step !== 1 || wizard.backend.ready)
                onClicked: {
                    if (wizard.step < 2) { wizard.step++ }
                    else { wizard.close(); wizard.accepted() }
                }
            }
        }
    }
}
