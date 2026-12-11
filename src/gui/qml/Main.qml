import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: window

    required property ChatBridge chat // set by main.cpp
    required property TelemetryController telemetry // set by main.cpp

    property bool chatOpen: false

    width: 1280
    height: 800
    minimumWidth: 1024
    minimumHeight: 640
    visible: true
    title: qsTr("F1Pulse")
    color: Theme.window

    Material.theme: Material.Dark
    Material.accent: Theme.driverA

    RowLayout {
        anchors.fill: parent
        spacing: 0

        LeftPanel {
            Layout.preferredWidth: 280
            Layout.fillHeight: true
            telemetry: window.telemetry
            chatOpen: window.chatOpen
            onChatToggled: window.chatOpen = !window.chatOpen
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.fillHeight: true
            color: Theme.divider
        }

        ChartsPanel {
            Layout.fillWidth: true
            Layout.fillHeight: true
            telemetry: window.telemetry
        }

        // The chat panel takes its width from the charts while open; nothing overlaps.
        Rectangle {
            visible: window.chatOpen
            Layout.preferredWidth: 1
            Layout.fillHeight: true
            color: Theme.divider
        }

        ChatPanel {
            visible: window.chatOpen
            Layout.preferredWidth: 320
            Layout.fillHeight: true
            telemetry: window.telemetry
        }
    }

    // Missing or invalid data and model files are reported here, never by exiting silently.
    component ErrorDialog: Dialog {
        id: dialog

        property string message

        anchors.centerIn: parent
        width: Math.min(560, window.width - 64)
        modal: true
        standardButtons: Dialog.Ok

        Label {
            width: dialog.availableWidth
            text: dialog.message
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            color: Theme.textPrimary
        }
    }

    ErrorDialog {
        id: raceErrorDialog
        title: qsTr("Cannot load the race data")
        message: window.telemetry.errorText
    }

    ErrorDialog {
        id: modelErrorDialog
        title: qsTr("Cannot load the model")
        message: window.chat.statusText + "\n\n"
                 + qsTr("Place Llama-3.2-3B-Instruct-Q4_K_M.gguf in the model folder of the repository, or start the app with a GGUF path: f1_pulse_gui <model.gguf>. Race data and charts still work without a model.")
    }

    function checkRace() {
        if (telemetry.state === TelemetryController.RaceError)
            raceErrorDialog.open()
    }

    function checkModel() {
        if (chat.state === ChatBridge.Failed)
            modelErrorDialog.open()
    }

    Connections {
        target: window.telemetry
        function onStateChanged() { window.checkRace() }
    }

    Connections {
        target: window.chat
        function onStateChanged() { window.checkModel() }
    }

    Component.onCompleted: {
        checkRace()
        checkModel()
    }
}
