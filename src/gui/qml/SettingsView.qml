pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

// The drawer's Settings view (STATES S14-S16, E13, E14; UI-SPEC §7). Header and footer stay; the body scrolls.
// Answer settings apply to the next question at once. Model settings (file, context, threads) apply only through
// "Apply and reload model", which ChatBridge refuses while an answer is generated or a stopped one still finishes.
Item {
    id: root

    required property AppSettings settings
    required property ChatBridge chat
    required property TelemetryController telemetry

    signal reloadStarted() // Main shows the S16 toast while the new model loads

    // Not while a stopped answer still returns from the engine: the reload would wait for it on the GUI thread.
    readonly property bool canApply: settings.pendingModelChange && !chat.answerFinishing
                                     && (chat.state === ChatBridge.State.Ready || chat.state === ChatBridge.State.Failed)
    property string fileError // E14: the picked file was refused; nothing changed

    function fileName(path) {
        const parts = path.split(/[\\/]/)
        return parts[parts.length - 1]
    }

    function apply() {
        if (chat.reloadModel())
            reloadStarted()
    }

    // ---- building blocks ----------------------------------------------------------------------------------------

    component FieldLabel: Label {
        color: Theme.textPrimary
        font.pixelSize: Theme.fontBody
    }

    component Hint: Label {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSecondary
    }

    component Group: ColumnLayout {
        property alias title: groupTitle.text

        Layout.fillWidth: true
        Layout.leftMargin: Theme.space16
        Layout.rightMargin: Theme.space16
        spacing: Theme.space8

        SectionLabel { id: groupTitle; Layout.topMargin: Theme.space16 }
    }

    // Three or more mutually exclusive options in one rounded track (S14 Language and Detail).
    component Segmented: Rectangle {
        id: segmented

        property var options: []  // [{text, value}]
        property var current
        signal chosen(var value)

        Layout.fillWidth: true
        implicitHeight: Theme.selectorHeight
        radius: Theme.radiusBlock
        color: Theme.window
        border.width: 1
        border.color: Theme.divider

        RowLayout {
            anchors.fill: parent
            anchors.margins: 3
            spacing: 0

            Repeater {
                model: segmented.options

                AbstractButton {
                    id: option

                    required property var modelData
                    readonly property bool selected: modelData.value === segmented.current

                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredWidth: 1
                    hoverEnabled: true
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: modelData.text
                    Accessible.checked: selected
                    onClicked: segmented.chosen(modelData.value)

                    background: Rectangle {
                        radius: Theme.radiusBlock - 1
                        color: option.selected ? Theme.raised : option.hovered ? Theme.hover : "transparent"
                    }
                    contentItem: Label {
                        text: option.modelData.text
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        color: option.selected ? Theme.textPrimary : Theme.textSecondary
                        font.pixelSize: Theme.fontBody
                        font.weight: option.selected ? Theme.weightSemiBold : Theme.weightRegular
                    }
                }
            }
        }
    }

    // A labelled slider with its value on the right (S14 max answer length, temperature, top-p).
    component SliderRow: ColumnLayout {
        id: sliderRow

        property alias label: sliderLabel.text
        property alias from: slider.from
        property alias to: slider.to
        property alias stepSize: slider.stepSize
        property real value
        property int decimals: 0
        signal moved(real value)

        Layout.fillWidth: true
        spacing: 2

        FieldLabel { id: sliderLabel }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space12

            Slider {
                id: slider

                Layout.fillWidth: true
                snapMode: Slider.SnapAlways
                value: sliderRow.value
                Accessible.name: sliderRow.label
                onMoved: sliderRow.moved(value)

                background: Rectangle {
                    x: slider.leftPadding
                    y: slider.topPadding + slider.availableHeight / 2 - height / 2
                    width: slider.availableWidth
                    height: 4
                    radius: 2
                    color: Theme.raised

                    Rectangle {
                        width: slider.visualPosition * parent.width
                        height: parent.height
                        radius: 2
                        color: Theme.textPrimary
                    }
                }
                handle: Rectangle {
                    x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
                    y: slider.topPadding + slider.availableHeight / 2 - height / 2
                    implicitWidth: 16
                    implicitHeight: 16
                    radius: 8
                    color: Theme.textPrimary
                    border.width: slider.visualFocus ? 2 : 0
                    border.color: Theme.textSecondary
                }
            }
            Label {
                Layout.preferredWidth: 40
                horizontalAlignment: Text.AlignRight
                text: sliderRow.value.toFixed(sliderRow.decimals)
                color: Theme.textPrimary
                font.pixelSize: Theme.fontBody
                font.features: { "tnum": 1 }
            }
        }
    }

    // A full-width row with the label on the left and a 60 % control on the right (S14 Δ11).
    component FormRow: RowLayout {
        property alias label: rowLabel.text

        Layout.fillWidth: true
        spacing: Theme.space12

        FieldLabel { id: rowLabel; Layout.fillWidth: true }
    }

    component StepButton: AbstractButton {
        id: stepButton

        Layout.preferredWidth: Theme.selectorHeight
        Layout.fillHeight: true
        hoverEnabled: true
        opacity: enabled ? 1.0 : Theme.disabledOpacity
        Accessible.role: Accessible.Button
        background: Rectangle {
            radius: Theme.radiusBlock
            color: stepButton.hovered ? Theme.hover : "transparent"
        }
        contentItem: Label {
            text: stepButton.text
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            color: Theme.textPrimary
            font.pixelSize: Theme.fontTitle
        }
    }

    // A minus / value / plus stepper (S14 CPU threads); 0 shows as "Automatic".
    component Stepper: Rectangle {
        id: stepper

        property int value
        property int from
        property int to
        property string zeroText
        signal changed(int value)

        Layout.preferredWidth: parent.width * 0.6
        implicitHeight: Theme.selectorHeight
        radius: Theme.radiusBlock
        color: Theme.raised
        border.width: 1
        border.color: Theme.divider

        RowLayout {
            anchors.fill: parent
            spacing: 0

            StepButton {
                text: "−"
                Accessible.name: "Fewer threads"
                enabled: stepper.value > stepper.from
                onClicked: stepper.changed(stepper.value - 1)
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: stepper.value === 0 && stepper.zeroText.length > 0 ? stepper.zeroText : String(stepper.value)
                color: Theme.textPrimary
                font.pixelSize: Theme.fontBody
                font.features: { "tnum": 1 }
            }
            StepButton {
                text: "+"
                Accessible.name: "More threads"
                enabled: stepper.value < stepper.to
                onClicked: stepper.changed(stepper.value + 1)
            }
        }
    }

    // ---- layout ------------------------------------------------------------------------------------------------

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header: fixed.
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 56
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space12
            spacing: Theme.space8

            Label {
                Layout.fillWidth: true
                text: "Settings"
                color: Theme.textPrimary
                font.pixelSize: Theme.fontTitle
                font.weight: Theme.weightSemiBold
            }
            LinkButton {
                text: "Reset to defaults"
                onClicked: {
                    root.fileError = ""
                    root.settings.resetToDefaults()
                }
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // Body: scrolls (Δ13), with a 4 px thumb.
        ScrollView {
            id: body

            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical: ScrollBar {
                id: bar

                parent: body
                x: body.width - width - 3
                y: body.topPadding
                height: body.availableHeight
                policy: ScrollBar.AsNeeded
                padding: 0
                contentItem: Rectangle {
                    implicitWidth: bar.hovered || bar.pressed ? 8 : 4
                    radius: 2
                    color: Theme.scrollThumb
                    opacity: bar.size < 1.0 ? 1.0 : 0.0
                }
                background: null
            }

            ColumnLayout {
                width: body.availableWidth
                spacing: 0

                // S15: the model settings differ from the loaded ones.
                Rectangle {
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.space16
                    Layout.rightMargin: Theme.space16
                    Layout.topMargin: Theme.space12
                    visible: root.settings.pendingModelChange
                    implicitHeight: pendingText.implicitHeight + 2 * Theme.space8
                    radius: Theme.radiusBlock
                    color: Theme.warningFill
                    border.width: 1
                    border.color: Theme.warningOutline

                    Label {
                        id: pendingText

                        anchors.fill: parent
                        anchors.margins: Theme.space8
                        anchors.leftMargin: Theme.space12
                        verticalAlignment: Text.AlignVCenter
                        wrapMode: Text.Wrap
                        text: "Model settings changed. Apply to reload the model; the chat pauses while it loads."
                        color: Theme.warning
                        font.pixelSize: Theme.fontSecondary
                    }
                }

                Group {
                    title: "Language"

                    FieldLabel { text: "Answer language" }
                    Segmented {
                        options: [{ text: "Auto", value: AppSettings.Auto },
                                  { text: "Українська", value: AppSettings.Ukrainian },
                                  { text: "English", value: AppSettings.English }]
                        current: root.settings.answerLanguage
                        onChosen: value => root.settings.answerLanguage = value
                    }
                    Hint { text: "Auto answers in the language of your question. The interface stays in English." }
                }

                Group {
                    title: "Answers"

                    FieldLabel { text: "Detail" }
                    Segmented {
                        options: [{ text: "Brief", value: AppSettings.Brief },
                                  { text: "Balanced", value: AppSettings.Balanced },
                                  { text: "Detailed", value: AppSettings.Detailed }]
                        current: root.settings.detail
                        onChosen: value => root.settings.detail = value
                    }
                    SliderRow {
                        label: "Max answer length, tokens"
                        from: 128
                        to: 1024
                        stepSize: 64
                        value: root.settings.maxAnswerTokens
                        onMoved: value => root.settings.maxAnswerTokens = Math.round(value)
                    }
                    SliderRow {
                        label: "Creativity (temperature)"
                        from: 0
                        to: 1
                        stepSize: 0.05
                        decimals: 2
                        value: root.settings.temperature
                        onMoved: value => root.settings.temperature = Math.round(value * 100) / 100
                    }
                    SliderRow {
                        label: "Top-p"
                        from: 0.5
                        to: 1
                        stepSize: 0.05
                        decimals: 2
                        value: root.settings.topP
                        onMoved: value => root.settings.topP = Math.round(value * 100) / 100
                    }
                    SliderRow {
                        label: "Earlier turns sent with a question"
                        from: 0
                        to: 4
                        stepSize: 1
                        value: root.settings.historyTurns
                        onMoved: value => root.settings.historyTurns = Math.round(value)
                    }
                }

                Group {
                    title: "Model"
                    Layout.bottomMargin: Theme.space16

                    FieldLabel { text: "GGUF file" }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space8

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: Theme.selectorHeight
                            radius: Theme.radiusBlock
                            color: Theme.raised
                            border.width: 1
                            border.color: root.fileError.length > 0 ? Theme.deltaLoss
                                        : root.settings.pendingModelChange ? Theme.warning : Theme.divider

                            Label {
                                anchors.fill: parent
                                anchors.leftMargin: Theme.space12
                                anchors.rightMargin: Theme.space12
                                verticalAlignment: Text.AlignVCenter
                                text: root.fileName(root.settings.modelPath)
                                elide: Text.ElideMiddle
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontBody

                                HoverHandler { id: pathHover }
                                ToolTip.visible: pathHover.hovered
                                ToolTip.delay: 500
                                ToolTip.text: root.settings.modelPath
                            }
                        }
                        TextButton {
                            text: "Change…"
                            onClicked: picker.open()
                        }
                    }
                    Label { // E14: inline, nothing changed
                        Layout.fillWidth: true
                        visible: root.fileError.length > 0
                        text: root.fileError
                        wrapMode: Text.Wrap
                        color: Theme.deltaLoss
                        font.pixelSize: Theme.fontSecondary
                    }
                    Hint { text: "Llama 3.x Instruct only. Applies after reload." }

                    FormRow {
                        Layout.topMargin: Theme.space8
                        label: "Context, tokens"

                        SelectorField {
                            id: contextField

                            Layout.preferredWidth: parent.width * 0.6
                            valueText: root.settings.contextTokens === 0 ? "Automatic"
                                                                         : String(root.settings.contextTokens)
                            popup: contextPopup
                        }
                    }
                    FormRow {
                        label: "CPU threads"

                        Stepper {
                            value: root.settings.cpuThreads
                            from: 0
                            to: root.settings.maxCpuThreads
                            zeroText: "Automatic"
                            onChanged: value => root.settings.cpuThreads = value
                        }
                    }
                    Hint {
                        text: root.settings.detectedCores > 0
                              ? "Detected " + root.settings.detectedCores + " logical cores."
                              : "Logical cores unknown: threads stay automatic."
                    }
                    TextButton {
                        Layout.fillWidth: true
                        Layout.topMargin: Theme.space8
                        primary: root.canApply
                        enabled: root.canApply
                        text: "Apply and reload model"
                        onClicked: root.apply()
                    }
                    Hint {
                        visible: root.settings.pendingModelChange && root.chat.answerFinishing
                                 && root.chat.state !== ChatBridge.State.Busy
                        text: "Waiting for the stopped answer to finish."
                    }
                }
            }
        }

        // Footer: fixed. Version and backend of this build, and the data revision (moved here from the panel).
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16

            Label {
                Layout.fillWidth: true
                text: "F1Pulse " + root.settings.appVersion + " · " + root.settings.backend
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSecondary
            }
            Label {
                text: "Data " + root.telemetry.dataRevision
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSecondary
                font.features: { "tnum": 1 }
            }
        }
    }

    ListPopup {
        id: contextPopup

        parent: contextField
        y: contextField.height + Theme.space4
        width: contextField.width
        rows: root.settings.contextTokenOptions.map(tokens => ({
            value: tokens, text: tokens === 0 ? "Automatic" : String(tokens), enabled: true,
            selected: tokens === root.settings.contextTokens }))
        delegate: Label {
            property var row: ({})
            leftPadding: Theme.space12
            verticalAlignment: Text.AlignVCenter
            text: (row.selected ? "✓  " : "    ") + (row.text ?? "")
            color: Theme.textPrimary
            font.pixelSize: Theme.fontBody
        }
        onPicked: row => {
            close()
            root.settings.contextTokens = row.value
        }
    }

    // E14: a cancelled pick changes nothing; a refused file shows its reason inline and changes nothing.
    FileDialog {
        id: picker

        title: "Choose a Llama 3.x Instruct GGUF file"
        nameFilters: ["GGUF models (*.gguf)", "All files (*)"]
        onAccepted: {
            // file:///D:/x on Windows, file:///home/x elsewhere
            const url = decodeURIComponent(selectedFile.toString())
            const path = Qt.platform.os === "windows" ? url.replace(/^file:\/{3}/, "") : url.replace(/^file:\/{2}/, "")
            const check = root.settings.validateModelFile(path)
            if (!check.ok) {
                root.fileError = check.error
                return
            }
            root.fileError = ""
            root.settings.modelPath = path
        }
    }
}
