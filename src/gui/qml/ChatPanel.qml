import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Chat about the selected lap. Single-turn: each question is sent with the current lap context only; earlier
// questions and answers stay listed here for reading but are never sent to the model.
Rectangle {
    id: root

    required property TelemetryController telemetry
    required property ChatBridge chat

    // A question can be sent: the model is ready and a lap comparison is loaded.
    readonly property bool available: chat.state === ChatBridge.State.Ready && chat.hasContext
    readonly property bool hasSelection: telemetry.driverA.length > 0 && telemetry.driverB.length > 0
                                         && telemetry.lap > 0
    readonly property bool busy: chat.state === ChatBridge.State.Busy

    property int pendingIndex: -1 // the entry the model is answering, -1 when none
    property string sendError

    // Why the input is unavailable, or what the model is doing; empty when ready.
    readonly property string statusLine: {
        switch (chat.state) {
        case ChatBridge.State.Loading: return qsTr("Loading model…")
        case ChatBridge.State.Failed: return chat.statusText
        case ChatBridge.State.Closing: return ""
        }
        if (!chat.hasContext)
            return telemetry.state === TelemetryController.LoadingLap || telemetry.state === TelemetryController.LoadingRace
                   ? qsTr("Loading lap…") : qsTr("Select a valid lap to ask about it.")
        return busy ? qsTr("Thinking…") : ""
    }

    color: Theme.panel

    function send() {
        const question = input.text.trim()
        if (!available || question.length === 0)
            return
        const label = chat.contextLabel
        if (!chat.ask(question)) {
            // Ready, with context and a non-empty question: only the size limit is left.
            sendError = qsTr("The question is too long. Shorten it and try again.")
            return
        }
        sendError = ""
        messages.append({ question: question, label: label, answer: "", note: "", failed: false })
        pendingIndex = messages.count - 1
        input.clear()
    }

    function finishPending(answer, note, failed) {
        if (pendingIndex < 0)
            return
        messages.setProperty(pendingIndex, "answer", answer)
        messages.setProperty(pendingIndex, "note", note)
        messages.setProperty(pendingIndex, "failed", failed)
        pendingIndex = -1
    }

    ListModel { id: messages }

    Connections {
        target: root.chat

        function onLiveAnswerChanged() {
            if (root.pendingIndex >= 0) {
                messages.setProperty(root.pendingIndex, "answer", root.chat.liveAnswer)
                Qt.callLater(messageList.positionViewAtEnd)
            }
        }

        function onAnswerFinished(outcome, detail) {
            switch (outcome) {
            case ChatBridge.Outcome.Done:
                root.finishPending(root.chat.liveAnswer, "", false)
                break
            case ChatBridge.Outcome.ContextOverflow:
                root.finishPending("", qsTr("This question and the lap data are too long for the model."), true)
                break
            case ChatBridge.Outcome.Failed:
                root.finishPending("", qsTr("The model could not answer: %1").arg(detail), true)
                break
            default: // Cancelled: only on shutdown
                root.finishPending(root.chat.liveAnswer, qsTr("Stopped."), false)
            }
            Qt.callLater(messageList.positionViewAtEnd)
        }

        // The bridge cancels a running answer when the lap changes and drops its remaining output.
        function onContextChanged() {
            root.finishPending("", qsTr("Answer discarded: the lap changed."), false)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 12

        // ---- header --------------------------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Label {
                Layout.fillWidth: true
                text: qsTr("Ask about this lap")
                color: Theme.textPrimary
                font.pixelSize: 15
                font.bold: true
                elide: Text.ElideRight
            }

            Label {
                Layout.fillWidth: true
                visible: root.hasSelection
                textFormat: Text.StyledText
                text: "<font color=\"%1\">%2</font> vs <font color=\"%3\">%4</font> · %5"
                      .arg(Theme.driverA).arg(root.telemetry.driverA)
                      .arg(Theme.driverB).arg(root.telemetry.driverB)
                      .arg(qsTr("Lap %1").arg(root.telemetry.lap))
                color: Theme.textSecondary
                font.pixelSize: 13
                elide: Text.ElideRight
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // ---- messages: earlier questions and answers, newest last ---------------------------
        ListView {
            id: messageList

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 16
            model: messages
            onCountChanged: Qt.callLater(positionViewAtEnd)
            ScrollBar.vertical: ScrollBar {}

            delegate: ColumnLayout {
                id: entry

                required property string question
                required property string label
                required property string answer
                required property string note
                required property bool failed

                width: ListView.view.width - 8 // room for the scroll bar
                spacing: 6

                Label {
                    Layout.fillWidth: true
                    text: entry.label
                    color: Theme.textSecondary
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: questionText.implicitHeight + 16
                    radius: 6
                    color: Theme.userBubble

                    TextEdit {
                        id: questionText
                        anchors.fill: parent
                        anchors.margins: 8
                        text: entry.question
                        textFormat: TextEdit.PlainText
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.Wrap
                        color: Theme.textPrimary
                        selectionColor: Theme.driverA
                        font.pixelSize: 13
                    }
                }

                // Model output is shown as plain text, never as markup.
                TextEdit {
                    Layout.fillWidth: true
                    visible: entry.answer.length > 0
                    text: entry.answer
                    textFormat: TextEdit.PlainText
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    color: Theme.textPrimary
                    selectionColor: Theme.driverA
                    font.pixelSize: 13
                }

                Label {
                    Layout.fillWidth: true
                    visible: entry.note.length > 0
                    text: entry.note
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: entry.failed ? Theme.deltaLoss : Theme.textSecondary
                    font.pixelSize: 12
                }
            }
        }

        // ---- status: model loading or failed, lap loading, thinking ----------------------------
        RowLayout {
            Layout.fillWidth: true
            visible: root.statusLine.length > 0 || root.sendError.length > 0
            spacing: 8

            BusyIndicator {
                Layout.preferredWidth: 20
                Layout.preferredHeight: 20
                visible: root.busy || root.chat.state === ChatBridge.State.Loading
                running: visible
            }

            Label {
                Layout.fillWidth: true
                text: root.sendError.length > 0 ? root.sendError : root.statusLine
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: root.sendError.length > 0 || root.chat.state === ChatBridge.State.Failed ? Theme.deltaLoss
                                                                                                 : Theme.textSecondary
                font.pixelSize: 12
            }
        }

        // ---- input: Enter sends, Shift+Enter starts a new line ----------------------------------
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(input.implicitHeight, 96)

                TextArea {
                    id: input

                    enabled: root.chat.hasContext && (root.available || root.busy)
                    placeholderText: qsTr("Ask a question")
                    wrapMode: TextArea.Wrap
                    font.pixelSize: 13
                    onTextChanged: root.sendError = ""
                    Keys.onPressed: event => {
                        if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                && !(event.modifiers & Qt.ShiftModifier)) {
                            event.accepted = true
                            root.send()
                        }
                    }
                }
            }

            Button {
                Layout.alignment: Qt.AlignBottom
                text: qsTr("Send")
                enabled: root.available && input.text.trim().length > 0
                onClicked: root.send()
            }
        }
    }
}
