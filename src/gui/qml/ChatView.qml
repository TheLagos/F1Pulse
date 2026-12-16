pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The drawer's Chat view (UI-SPEC §7, STATES S09-S12, S11B, S17, S17B, S18; TASK-008 D3): one conversation per
// comparison, kept by ChatBridge. Answers are plain text, never Markdown.
Item {
    id: root

    required property TelemetryController telemetry
    required property ChatBridge chat

    signal chooseModel() // the Failed cards' model action: opens the Settings view, which picks the file

    readonly property bool ready: chat.state === ChatBridge.State.Ready
    readonly property bool busy: chat.state === ChatBridge.State.Busy
    readonly property bool canAsk: ready && chat.hasContext
    // A model is loaded and the conversation is shown; it stays shown behind the S20 closing scrim.
    readonly property bool modelUp: ready || busy || (chat.state === ChatBridge.State.Closing && upBeforeClose)
    property bool upBeforeClose: false
    readonly property int messageCount: chat.messages ? messageList.count : 0

    property string lastQuestion   // asked again by the Retry of an Error or Empty card
    property string sendError
    property bool clearedByUser: false
    property bool showClearedNotice: false
    property bool slowLoad: false  // E8: the load runs longer than 30 s

    // The sheet is a Popup, so it lives in the window overlay and does not follow this view: close it when the drawer
    // switches to Settings or closes, which both hide this view.
    onVisibleChanged: if (!visible) sheet.close()

    function focusComposer() {
        composer.forceActiveFocus()
    }

    // Why ChatBridge.ask() did not take the question, in words for the line under the composer.
    function askError(result) {
        switch (result) {
        case ChatBridge.AskResult.TooLong:
            return "The question is too long. Shorten it and try again."
        case ChatBridge.AskResult.QueueFull:
            return "Earlier answers are still stopping. Wait a moment and try again."
        case ChatBridge.AskResult.ServiceClosed:
            return "The model no longer takes questions. Reload it in Settings."
        default:
            return "The chat cannot take a question right now."
        }
    }

    function ask(question) {
        const text = question.trim()
        if (!canAsk || text.length === 0)
            return false
        const result = chat.ask(text)
        if (result !== ChatBridge.AskResult.Sent) {
            sendError = askError(result)
            return false
        }
        lastQuestion = text
        sendError = ""
        showClearedNotice = false
        messageList.toBottom()
        return true
    }

    function send() {
        if (ask(composer.text))
            composer.clear()
    }

    function newChat() {
        clearedByUser = true
        chat.newChat()
        clearedByUser = false
        showClearedNotice = false
        sendError = ""
        focusComposer()
    }

    function seconds(value) {
        return value.toFixed(1) + " s"
    }

    Connections {
        target: root.chat

        // New chat, or a new comparison (D3): only the second shows the one-line notice.
        function onChatCleared() {
            root.showClearedNotice = !root.clearedByUser
            root.lastQuestion = ""
        }

        function onStateChanged() {
            const state = root.chat.state
            if (state !== ChatBridge.State.Closing)
                root.upBeforeClose = state === ChatBridge.State.Ready || state === ChatBridge.State.Busy
            root.slowLoad = false
            if (root.chat.state === ChatBridge.State.Loading)
                slowTimer.restart()
            else
                slowTimer.stop()
        }
    }

    Timer {
        id: slowTimer

        interval: 30000
        running: root.chat.state === ChatBridge.State.Loading
        onTriggered: root.slowLoad = true
    }

    Clipboard { id: clipboard }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- header: title, model status (Δ3), new chat ---------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space12
            Layout.topMargin: Theme.space12
            Layout.bottomMargin: Theme.space12
            spacing: Theme.space8

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Label {
                    text: "Race engineer"
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontTitle
                    font.weight: Theme.weightSemiBold
                }

                RowLayout {
                    id: status

                    readonly property string word: {
                        switch (root.chat.state) {
                        case ChatBridge.State.Loading: return "Loading model"
                        case ChatBridge.State.Ready: return "Ready"
                        case ChatBridge.State.Busy: return "Generating"
                        case ChatBridge.State.Failed: return "Failed"
                        }
                        return "Closing…"
                    }
                    // After the word: the model's name, or on Failed what went wrong in words (item 11).
                    readonly property string detail: {
                        if (root.chat.state !== ChatBridge.State.Failed)
                            return root.chat.modelName
                        switch (root.chat.errorKind) {
                        case ChatBridge.ErrorKind.ModelNotFound: return "Model file not found"
                        case ChatBridge.ErrorKind.UnsupportedModel: return "Model not supported"
                        case ChatBridge.ErrorKind.NotEnoughMemory: return "Not enough memory"
                        }
                        return "Model could not load"
                    }

                    Layout.fillWidth: true
                    spacing: Theme.space6
                    Accessible.role: Accessible.StaticText
                    Accessible.name: "Model status: " + word + (detail.length > 0 ? ", " + detail : "")

                    Rectangle {
                        Layout.preferredWidth: 7
                        Layout.preferredHeight: 7
                        radius: 3.5
                        color: {
                            switch (root.chat.state) {
                            case ChatBridge.State.Loading: return Theme.warning
                            case ChatBridge.State.Failed: return Theme.deltaLoss
                            case ChatBridge.State.Closing: return Theme.textSecondary
                            }
                            return Theme.deltaGain
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        text: status.word + (status.detail.length > 0 ? " · " + status.detail : "")
                        elide: Text.ElideRight
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSecondary
                    }
                }
            }

            IconButton {
                visible: root.modelUp
                enabled: root.messageCount > 0 || root.busy
                toolTipText: "New chat"
                onClicked: root.newChat()

                Label {
                    anchors.centerIn: parent
                    text: "+"
                    color: Theme.textPrimary
                    font.pixelSize: 22
                    font.weight: Theme.weightRegular
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // ---- context row: what the answers are about, and the way into "What the model sees" ----------
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            spacing: Theme.space4

            Label {
                text: "Context"
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSecondary + 1
            }
            Label {
                Layout.fillWidth: true
                visible: root.chat.hasContext
                textFormat: Text.StyledText
                text: root.telemetry.solo || root.telemetry.bMissingTelemetry
                      ? "<font color=\"%1\">%2</font> · Lap %3".arg(Theme.driverA).arg(root.telemetry.driverA)
                        .arg(root.telemetry.lap)
                      : "<font color=\"%1\">%2</font> <font color=\"%3\">vs</font> <font color=\"%4\">%5</font> · Lap %6"
                        .arg(Theme.driverA).arg(root.telemetry.driverA).arg(Theme.textSecondary)
                        .arg(Theme.driverB).arg(root.telemetry.driverB).arg(root.telemetry.lap)
                color: Theme.textPrimary
                elide: Text.ElideRight
                font.pixelSize: Theme.fontSecondary + 1
                Accessible.name: "Context: " + root.chat.contextLabel
            }
            Label {
                Layout.fillWidth: true
                visible: !root.chat.hasContext
                text: "—"
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSecondary + 1
                Accessible.name: "Context unavailable"
            }
            LinkButton {
                enabled: root.chat.hasContext
                text: "What the model sees"
                pixelSize: Theme.fontSecondary + 1
                highlighted: sheet.visible
                onClicked: sheet.visible ? sheet.close() : sheet.open()
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // ---- body: messages, or the model's loading and failure states ---------------------------
        Item {
            id: body

            Layout.fillWidth: true
            Layout.fillHeight: true

            // S09: the load cannot be interrupted or measured, so the bar runs without a value.
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 2 * Theme.space24
                visible: root.chat.state === ChatBridge.State.Loading
                spacing: Theme.space8

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: "Loading the model"
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody + 2
                    font.weight: Theme.weightSemiBold
                }
                Rectangle {
                    id: track

                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 160
                    Layout.preferredHeight: 3
                    radius: 1.5
                    color: Theme.raised
                    clip: true

                    Rectangle {
                        width: track.width * 0.4
                        height: track.height
                        radius: 1.5
                        color: Theme.textSecondary

                        NumberAnimation on x {
                            from: -track.width * 0.4
                            to: track.width
                            duration: 1400
                            loops: Animation.Infinite
                            running: root.chat.state === ChatBridge.State.Loading
                        }
                    }
                }
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: root.chat.modelName + (root.slowLoad ? " · still loading…" : " · usually 5–15 s.")
                          + "\nTelemetry stays usable meanwhile."
                    wrapMode: Text.Wrap
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSecondary
                    lineHeight: 1.25
                }
            }

            // S17 / S17B: the load failed. One card; the chat comes back after a successful reload.
            InlineCard {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Theme.space16
                visible: root.chat.state === ChatBridge.State.Failed
                         && root.chat.errorKind === ChatBridge.ErrorKind.NotEnoughMemory
                title: "Not enough memory for this model"
                body: root.chat.modelName + " needs about " + (root.chat.requiredRam ?? "—")
                      + " of free RAM, including a safety reserve; "
                      + (root.chat.availableRam ?? "—") + " is free. Close other apps, or choose a smaller file "
                      + "(fewer parameters or a lower quantization such as Q4)."

                TextButton {
                    primary: true
                    text: "Choose another model…"
                    onClicked: root.chooseModel()
                }
            }

            InlineCard {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Theme.space16
                visible: root.chat.state === ChatBridge.State.Failed
                         && root.chat.errorKind !== ChatBridge.ErrorKind.NotEnoughMemory
                // E6 by error kind: a missing file names the full path it looked at; the "regular GGUF, not a link"
                // advice stays with the unreadable-file failure that produces it.
                title: root.chat.errorKind === ChatBridge.ErrorKind.ModelNotFound ? "Model file not found"
                     : root.chat.errorKind === ChatBridge.ErrorKind.UnsupportedModel ? "This model is not supported"
                     : "Cannot load the model"
                body: (root.chat.errorKind === ChatBridge.ErrorKind.ModelNotFound
                       ? "No file at " + root.chat.errorDetail + "."
                       : root.chat.errorDetail.length > 0 ? root.chat.errorDetail : root.chat.statusText)
                      + "\nRace data and charts still work without a model."

                TextButton {
                    primary: true
                    text: "Retry"
                    onClicked: root.chat.reloadModel()
                }
                TextButton {
                    text: "Choose model…"
                    onClicked: root.chooseModel()
                }
            }

            // S10: nothing asked yet.
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 2 * Theme.space24
                visible: root.modelUp && root.messageCount === 0
                spacing: Theme.space8

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.showClearedNotice
                    text: "New comparison: chat cleared"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSecondary
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: root.showClearedNotice ? Theme.space12 : 0
                    text: "Ask about this lap"
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBody + 2
                    font.weight: Theme.weightSemiBold
                }
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: root.chat.hasContext
                          ? "The engineer sees the timing, gap and telemetry summary of " + root.chat.contextLabel
                            + ". It does not see tyres, fuel or radio."
                          : "Select a lap to ask about it."
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                    lineHeight: 1.3
                }
            }

            ListView {
                id: messageList

                // S11B: follow the bottom while the user is there; stay put once they scroll up.
                property bool stickToBottom: true
                property bool newBelow: false

                property bool autoScrolling: false

                function follow() {
                    autoScrolling = true
                    positionViewAtEnd()
                    autoScrolling = false
                }

                function toBottom() {
                    stickToBottom = true
                    newBelow = false
                    follow()
                }

                anchors.fill: parent
                anchors.topMargin: Theme.space12
                anchors.bottomMargin: Theme.space12
                visible: root.modelUp && count > 0
                clip: true
                spacing: Theme.space16
                model: root.chat.messages
                boundsBehavior: Flickable.StopAtBounds

                // Only the user moves contentY; growing text changes contentHeight and is followed below.
                onContentYChanged: {
                    if (autoScrolling)
                        return
                    stickToBottom = atYEnd
                    if (atYEnd)
                        newBelow = false
                }
                onContentHeightChanged: {
                    if (stickToBottom)
                        Qt.callLater(follow)
                    else if (root.busy)
                        newBelow = true
                }
                onCountChanged: if (count === 0) toBottom()

                ScrollBar.vertical: ScrollBar {
                    id: bar

                    width: hovered || pressed ? 8 : 4
                    policy: ScrollBar.AsNeeded
                    contentItem: Rectangle {
                        implicitWidth: 4
                        radius: width / 2
                        color: Theme.scrollThumb
                        opacity: bar.active ? 1 : 0.6
                    }
                    background: null
                }

                delegate: Item {
                    id: message

                    required property int index
                    required property int role
                    required property string text
                    required property bool streaming
                    required property bool stopped
                    required property var duration
                    required property int errorKind
                    required property string errorDetail

                    readonly property bool isUser: role === ChatMessageModel.Role.User
                    readonly property bool isLast: index === messageList.count - 1
                    readonly property int pad: Theme.space16

                    width: ListView.view.width
                    implicitHeight: isUser ? bubble.height
                                    : errorKind !== ChatMessageModel.ErrorKind.None ? card.implicitHeight
                                    : answer.implicitHeight

                    // The user's question: a raised bubble on the right.
                    Rectangle {
                        id: bubble

                        visible: message.isUser
                        anchors.right: parent.right
                        anchors.rightMargin: message.pad
                        width: Math.min(questionText.implicitWidth + 2 * Theme.space16,
                                        message.width * 0.85)
                        height: questionText.implicitHeight + 2 * Theme.space8 + 2
                        radius: Theme.radiusBubble
                        color: Theme.raised

                        TextEdit {
                            id: questionText

                            anchors.fill: parent
                            anchors.leftMargin: Theme.space16
                            anchors.rightMargin: Theme.space16
                            anchors.topMargin: Theme.space8 + 1
                            text: message.text
                            textFormat: TextEdit.PlainText
                            readOnly: true
                            selectByMouse: true
                            wrapMode: TextEdit.Wrap
                            color: Theme.textPrimary
                            selectionColor: Theme.hover
                            font.pixelSize: Theme.fontBody
                        }
                    }

                    // The answer: plain text on the left with a 2 px driver-A bar, then Copy and its duration.
                    ColumnLayout {
                        id: answer

                        visible: !message.isUser && message.errorKind === ChatMessageModel.ErrorKind.None
                        x: message.pad
                        width: message.width - 2 * message.pad
                        spacing: Theme.space6

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space12

                            Rectangle {
                                Layout.fillHeight: true
                                Layout.preferredWidth: 2
                                color: Theme.driverA
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space6

                                TextEdit {
                                    Layout.fillWidth: true
                                    text: message.text.length > 0 ? message.text + (message.streaming ? " ▍" : "")
                                                                  : message.streaming ? "…" : ""
                                    textFormat: TextEdit.PlainText
                                    readOnly: true
                                    selectByMouse: true
                                    wrapMode: TextEdit.Wrap
                                    color: Theme.textPrimary
                                    selectionColor: Theme.hover
                                    font.pixelSize: Theme.fontBody
                                }

                                RowLayout {
                                    visible: !message.streaming
                                    spacing: Theme.space12

                                    LinkButton {
                                        text: "Copy"
                                        Accessible.name: "Copy answer"
                                        onClicked: clipboard.copy(message.text)
                                    }
                                    Label {
                                        text: message.stopped ? "stopped"
                                              : message.duration !== null && message.duration !== undefined
                                                ? root.seconds(message.duration) : ""
                                        color: Theme.textSecondary
                                        font.pixelSize: Theme.fontSecondary
                                        font.features: { "tnum": 1 }
                                    }
                                }
                            }
                        }
                    }

                    // E9, E10, E12: an answer that ended without text (STATES S18 pattern).
                    InlineCard {
                        id: card

                        visible: !message.isUser && message.errorKind !== ChatMessageModel.ErrorKind.None
                        x: message.pad
                        width: message.width - 2 * message.pad
                        title: {
                            switch (message.errorKind) {
                            case ChatMessageModel.ErrorKind.Overflow: return "This chat is too long for the model"
                            case ChatMessageModel.ErrorKind.Empty: return "No answer; try rephrasing"
                            }
                            return "The model could not answer"
                        }
                        body: {
                            switch (message.errorKind) {
                            case ChatMessageModel.ErrorKind.Overflow:
                                return "The last answer did not fit the model's context. Start a new chat for "
                                       + "this lap; the telemetry context is kept."
                            case ChatMessageModel.ErrorKind.Empty:
                                return "The model returned no text for this question."
                            }
                            return message.errorDetail
                        }

                        TextButton {
                            visible: message.errorKind === ChatMessageModel.ErrorKind.Overflow
                            primary: true
                            text: "+ New chat"
                            onClicked: root.newChat()
                        }
                        TextButton {
                            visible: message.errorKind === ChatMessageModel.ErrorKind.Overflow
                            enabled: message.isLast && root.ready
                            text: "Retry without older messages"
                            onClicked: {
                                messageList.stickToBottom = true
                                root.chat.retryWithoutOlder()
                            }
                        }
                        TextButton {
                            visible: message.errorKind !== ChatMessageModel.ErrorKind.Overflow
                            enabled: message.isLast && root.canAsk && root.lastQuestion.length > 0
                            text: "Retry"
                            onClicked: root.ask(root.lastQuestion)
                        }
                    }
                }
            }

            // S11B: shown while scrolled up and new text arrives.
            AbstractButton {
                id: pill

                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Theme.space12
                visible: messageList.visible && messageList.newBelow
                implicitWidth: pillLabel.implicitWidth + 2 * Theme.space16
                implicitHeight: 30
                hoverEnabled: true
                Accessible.role: Accessible.Button
                Accessible.name: "New text below"
                onClicked: messageList.toBottom()

                background: Rectangle {
                    radius: Theme.radiusChip
                    color: pill.hovered ? Theme.hover : Theme.raised
                    border.width: 1
                    border.color: Theme.divider
                }
                contentItem: Label {
                    id: pillLabel

                    text: "↓  New text below"
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSecondary + 1
                }
            }

            ContextSheet {
                id: sheet

                chat: root.chat
                x: Theme.space12
                width: body.width - 2 * Theme.space12
                height: Math.min(body.height - Theme.space24, 560)
                y: body.height - height - Theme.space12
            }
        }

        // ---- quick prompts (S10) ------------------------------------------------------------------
        Flow {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            Layout.bottomMargin: Theme.space12
            visible: root.canAsk && root.messageCount === 0
            spacing: Theme.space8

            Repeater {
                model: ["Compare sectors", "Where is the braking different?", "What data is missing?"]

                delegate: AbstractButton {
                    id: chip

                    required property string modelData

                    text: modelData
                    implicitWidth: chipLabel.implicitWidth + 2 * Theme.space12
                    implicitHeight: 30
                    hoverEnabled: true
                    Accessible.role: Accessible.Button
                    Accessible.name: "Ask: " + modelData
                    onClicked: root.ask(modelData)

                    background: Rectangle {
                        radius: Theme.radiusChip
                        color: chip.hovered ? Theme.hover : "transparent"
                        border.width: 1
                        border.color: Theme.divider
                    }
                    contentItem: Label {
                        id: chipLabel

                        text: chip.text
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontBody
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // ---- composer: Enter sends, Shift+Enter adds a line, Esc stops; Send turns into Stop -----------
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space12
            Layout.rightMargin: Theme.space12
            Layout.topMargin: Theme.space12
            implicitHeight: Math.max(48, Math.min(composer.implicitHeight, 132) + 2 * Theme.space8)
            radius: Theme.radiusBubble
            color: Theme.raised
            border.width: 1
            border.color: composer.activeFocus ? Theme.textSecondary : Theme.divider

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.space12
                anchors.rightMargin: Theme.space8
                spacing: Theme.space8

                ScrollView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(composer.implicitHeight, 132)
                    Layout.alignment: Qt.AlignVCenter
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    TextArea {
                        id: composer

                        enabled: root.chat.hasContext && (root.ready || root.busy)
                        placeholderText: {
                            switch (root.chat.state) {
                            case ChatBridge.State.Loading: return "Model is loading…"
                            case ChatBridge.State.Failed: return "No model loaded"
                            case ChatBridge.State.Closing: return ""
                            }
                            return root.chat.hasContext ? "Ask about this lap…" : "Select a lap to ask about it"
                        }
                        wrapMode: TextArea.Wrap
                        textFormat: TextEdit.PlainText
                        color: Theme.textPrimary
                        placeholderTextColor: Theme.textSecondary
                        selectionColor: Theme.hover
                        font.pixelSize: Theme.fontBody
                        leftPadding: 0
                        rightPadding: 0
                        background: null
                        Accessible.name: "Question"
                        onTextChanged: root.sendError = ""

                        Keys.onPressed: event => {
                            if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                    && !(event.modifiers & Qt.ShiftModifier)) {
                                event.accepted = true
                                if (!root.busy)
                                    root.send()
                            } else if (event.key === Qt.Key_Escape && root.busy) {
                                event.accepted = true // stop first; the next Esc closes the drawer
                                root.chat.stop()
                            }
                        }
                    }
                }

                AbstractButton {
                    id: sendButton

                    Layout.preferredWidth: 32
                    Layout.preferredHeight: 32
                    Layout.alignment: Qt.AlignVCenter
                    enabled: root.busy || (root.canAsk && composer.text.trim().length > 0)
                    hoverEnabled: true
                    Accessible.role: Accessible.Button
                    Accessible.name: root.busy ? "Stop (Esc)" : "Send (Enter)"
                    ToolTip.visible: hovered
                    ToolTip.delay: 500
                    ToolTip.text: Accessible.name
                    onClicked: root.busy ? root.chat.stop() : root.send()

                    background: Rectangle {
                        radius: Theme.radiusButton
                        color: !sendButton.enabled ? "transparent"
                               : sendButton.hovered ? Theme.textSecondary : Theme.textPrimary
                    }
                    contentItem: Item {
                        Rectangle { // Stop: a square
                            anchors.centerIn: parent
                            visible: root.busy
                            width: 10
                            height: 10
                            radius: 2
                            color: Theme.window
                        }
                        Label { // Send: an arrow
                            anchors.centerIn: parent
                            visible: !root.busy
                            text: "↑"
                            color: sendButton.enabled ? Theme.window : Theme.textSecondary
                            font.pixelSize: 18
                            font.weight: Theme.weightSemiBold
                        }
                    }
                }
            }
        }

        // ---- hint line, or why the question was refused ------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space12
            Layout.rightMargin: Theme.space12
            Layout.topMargin: Theme.space6
            Layout.bottomMargin: Theme.space8
            spacing: Theme.space12

            // Empty in the usual case, where it only pushes the key hint to the right. "Answers use only this
            // lap's data" lives in the context sheet's footer, where it has room.
            Label {
                Layout.fillWidth: true
                text: root.sendError.length > 0 ? root.sendError
                      : root.chat.state === ChatBridge.State.Failed ? "Chat is unavailable until a model loads"
                      : ""
                wrapMode: root.sendError.length > 0 ? Text.Wrap : Text.NoWrap
                elide: Text.ElideRight
                color: root.sendError.length > 0 ? Theme.deltaLoss : Theme.textSecondary
                font.pixelSize: Theme.fontSmall
            }
            Label {
                Layout.minimumWidth: implicitWidth // never elided, whatever the row holds
                visible: root.sendError.length === 0 && root.modelUp
                text: root.busy ? "Esc to stop" : "Enter to send · Shift+Enter new line"
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
            }
        }
    }
}
