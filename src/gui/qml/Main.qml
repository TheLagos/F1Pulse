import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: window

    required property ChatBridge chat // set by main.cpp
    required property TelemetryController telemetry // set by main.cpp

    width: Theme.windowWidth
    height: Theme.windowHeight
    minimumWidth: Theme.windowMinWidth
    minimumHeight: Theme.windowMinHeight
    visible: true
    title: qsTr("F1Pulse")
    color: Theme.window

    // Basic style: controls take their colours from this palette, popups and tooltips included.
    palette.window: Theme.panel
    palette.windowText: Theme.textPrimary
    palette.base: Theme.raised
    palette.alternateBase: Theme.hover
    palette.text: Theme.textPrimary
    palette.button: Theme.raised
    palette.buttonText: Theme.textPrimary
    palette.brightText: Theme.textPrimary
    palette.highlight: Theme.hover
    palette.highlightedText: Theme.textPrimary
    palette.light: Theme.hover
    palette.midlight: Theme.hover
    palette.mid: Theme.divider
    palette.dark: Theme.divider
    palette.shadow: Theme.window
    palette.toolTipBase: Theme.hover
    palette.toolTipText: Theme.textPrimary
    palette.placeholderText: Theme.textSecondary
    font.pixelSize: Theme.fontBody

    RowLayout {
        anchors.fill: parent
        spacing: 0

        LeftPanel {
            Layout.preferredWidth: Theme.leftPanelWidth
            Layout.fillHeight: true
            telemetry: window.telemetry
            cursorDistance: charts.cursorDistance
            focusedSector: charts.focusedSector
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            TopBar {
                id: topBar

                Layout.fillWidth: true
                telemetry: window.telemetry
                chat: window.chat
                openView: drawer.visible ? drawer.view : ""
                onChatClicked: window.showView("chat")
                onSettingsClicked: window.showView("settings")
            }

            ChartsPanel {
                id: charts

                Layout.fillWidth: true
                Layout.fillHeight: true
                telemetry: window.telemetry
            }
        }
    }

    // UI-SPEC §5/§7: the other button switches the drawer's view; the active one closes the drawer.
    function showView(view) {
        if (view === "chat" && telemetry.state === TelemetryController.LoadingRace)
            return
        if (drawer.visible && drawer.view === view) {
            drawer.close()
            return
        }
        drawer.view = view
        drawer.open()
    }

    // Esc order (STATES §3): an open popup or the drawer take it first; then it clears the focused sector.
    Shortcut {
        sequence: "Esc"
        enabled: charts.focusedSector >= 0 && !drawer.visible
        onActivated: charts.clearFocus()
    }

    Shortcut {
        sequence: "Ctrl+K"
        context: Qt.ApplicationShortcut
        onActivated: window.showView("chat")
    }

    Shortcut {
        sequence: "Ctrl+,"
        context: Qt.ApplicationShortcut
        onActivated: window.showView("settings")
    }

    // The drawer (UI-SPEC §7, STATES S09-S16): 380 px below the top bar, over the charts, non-modal, so the charts it
    // does not cover stay usable. One view at a time: Chat or Settings. Esc closes it once no popup is open.
    Drawer {
        id: drawer

        property string view: "chat"

        edge: Qt.RightEdge
        y: Theme.topBarHeight
        width: Theme.drawerWidth
        height: window.height - Theme.topBarHeight
        modal: false
        dim: false
        interactive: false // opened and closed by the buttons and Esc only, never by a swipe
        closePolicy: Popup.CloseOnEscape
        focus: true
        padding: 0

        background: Rectangle {
            color: Theme.panel

            Rectangle { // 1 px divider on the left
                width: 1
                height: parent.height
                color: Theme.divider
            }

            // Takes hover, presses and wheel under the drawer so the charts beneath do not react.
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.AllButtons
                onWheel: wheel => wheel.accepted = true
            }
        }

        contentItem: StackLayout {
            currentIndex: drawer.view === "settings" ? 1 : 0

            ChatPanel {
                color: "transparent" // the drawer background supplies the panel colour
                telemetry: window.telemetry
                chat: window.chat
            }

            SettingsView {}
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
        if (chat.state === ChatBridge.State.Failed)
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
