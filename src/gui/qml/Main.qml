import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: window

    required property ChatBridge chat // set by main.cpp
    required property TelemetryController telemetry // set by main.cpp
    required property AppSettings settings // set by main.cpp

    width: Theme.windowWidth
    height: Theme.windowHeight
    minimumWidth: Theme.windowMinWidth
    minimumHeight: Theme.windowMinHeight
    visibility: Window.Maximized // width and height are the restored size
    title: "F1Pulse"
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
        if (view === "chat")
            chatView.focusComposer()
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

            ChatView {
                id: chatView

                telemetry: window.telemetry
                chat: window.chat
                onChooseModel: window.showView("settings")
            }

            SettingsView {
                settings: window.settings
                chat: window.chat
                telemetry: window.telemetry
                onReloadStarted: toast.reloading = true
            }
        }
    }

    // S16 and E13: one toast at the bottom of the chart column. While a reload from Settings runs it says the chat is
    // paused; a settings file that was reset on startup shows "Settings reset" for a few seconds.
    Rectangle {
        id: toast

        property bool reloading: false
        property string notice

        readonly property string text: reloading && window.chat.state === ChatBridge.State.Loading
                                       ? "Loading " + window.chat.modelName + "… chat is paused, telemetry stays usable"
                                       : notice

        x: Theme.leftPanelWidth + (window.width - Theme.leftPanelWidth - width) / 2
        y: window.height - height - Theme.space24
        z: 10
        visible: text.length > 0
        width: toastRow.implicitWidth + 2 * Theme.space16
        height: 40
        radius: Theme.radiusBlock
        color: Theme.hover
        border.width: 1
        border.color: Theme.divider
        Accessible.role: Accessible.AlertMessage
        Accessible.name: text

        RowLayout {
            id: toastRow

            anchors.centerIn: parent
            spacing: Theme.space8

            Rectangle {
                visible: toast.reloading
                Layout.preferredWidth: 7
                Layout.preferredHeight: 7
                radius: 3.5
                color: Theme.warning
            }
            Label {
                text: toast.text
                color: Theme.textPrimary
                font.pixelSize: Theme.fontBody
            }
        }

        Timer {
            id: noticeTimer
            interval: 4000
            onTriggered: toast.notice = ""
        }
        Connections {
            target: window.chat
            function onStateChanged() {
                if (window.chat.state !== ChatBridge.State.Loading)
                    toast.reloading = false
            }
        }
        Connections {
            target: window.settings
            function onSettingsReset() {
                toast.notice = "Settings reset"
                noticeTimer.restart()
            }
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
        title: "Cannot load the race data"
        message: window.telemetry.errorText
    }

    function checkRace() {
        if (telemetry.state === TelemetryController.RaceError)
            raceErrorDialog.open()
    }

    Connections {
        target: window.telemetry
        function onStateChanged() { window.checkRace() }
    }

    Component.onCompleted: {
        checkRace()
    }
}
