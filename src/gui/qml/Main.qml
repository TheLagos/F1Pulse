import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: window

    required property ChatBridge chat // set by main.cpp
    required property TelemetryController telemetry // set by main.cpp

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
            chatOpen: chatDrawer.visible
            onChatToggled: chatDrawer.visible ? chatDrawer.close() : chatDrawer.open()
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
    }

    // Chat slides in over the charts; the layout never resizes. Non-modal: the uncovered charts stay
    // interactive. Closed by the chat toggle or Esc, not by clicks outside.
    Drawer {
        id: chatDrawer

        edge: Qt.RightEdge
        width: 320
        height: window.height
        modal: false
        dim: false
        dragMargin: 0 // no accidental swipe-open from the charts' right edge
        closePolicy: Popup.CloseOnEscape
        focus: true
        padding: 0

        background: Item {
            // Soft shadow along the left edge, outside the panel.
            Rectangle {
                anchors.right: parent.left
                width: 12
                height: parent.height
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0.0; color: "transparent" }
                    GradientStop { position: 1.0; color: Theme.shadow }
                }
            }

            Rectangle {
                anchors.fill: parent
                color: Qt.rgba(Theme.panel.r, Theme.panel.g, Theme.panel.b, 0.95)
            }

            // Takes hover, presses and wheel under the drawer so the charts beneath do not react.
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.AllButtons
                onWheel: wheel => wheel.accepted = true
            }
        }

        contentItem: ChatPanel {
            color: "transparent" // the drawer background supplies the panel colour
            telemetry: window.telemetry
            chat: window.chat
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
