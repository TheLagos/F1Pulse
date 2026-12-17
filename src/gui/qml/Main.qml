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

    // S19 (E1): the race data could not be loaded. The card covers the chart column; the left panel keeps its
    // placeholders. D-f: no Retry and no Open folder in v0.2; the user places the files and restarts.
    Rectangle {
        x: Theme.leftPanelWidth
        y: Theme.topBarHeight
        width: window.width - Theme.leftPanelWidth
        height: window.height - Theme.topBarHeight
        visible: window.telemetry.state === TelemetryController.RaceError
        color: Theme.window

        MouseArea { anchors.fill: parent; hoverEnabled: true } // the charts beneath do not react

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(640, parent.width - 2 * Theme.space24)
            implicitHeight: errorColumn.implicitHeight + 2 * Theme.space24
            radius: Theme.radiusBlock
            color: Theme.panel
            border.width: 1
            border.color: Theme.divider

            ColumnLayout {
                id: errorColumn

                anchors.fill: parent
                anchors.margins: Theme.space24
                spacing: Theme.space12

                RowLayout {
                    spacing: Theme.space12

                    Rectangle { // the "!" mark, drawn: no icon font
                        Layout.preferredWidth: 22
                        Layout.preferredHeight: 22
                        radius: 11
                        color: "transparent"
                        border.width: 2
                        border.color: Theme.deltaLoss

                        Label {
                            anchors.centerIn: parent
                            text: "!"
                            color: Theme.deltaLoss
                            font.pixelSize: Theme.fontBody
                            font.weight: Theme.weightBold
                        }
                    }
                    Label {
                        text: "Telemetry data not found"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontTitle
                        font.weight: Theme.weightSemiBold
                        Accessible.role: Accessible.Heading
                    }
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "F1Pulse needs the 2024 British GP race files. Nothing was loaded, so charts and chat are off."
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontBody
                }
                Rectangle { // the loader's own words: the folder it looked in and what was missing
                    Layout.fillWidth: true
                    implicitHeight: detail.implicitHeight + 2 * Theme.space12
                    radius: Theme.radiusBlock
                    color: Theme.window

                    Label {
                        id: detail

                        anchors.fill: parent
                        anchors.margins: Theme.space12
                        wrapMode: Text.WrapAnywhere
                        textFormat: Text.PlainText
                        text: window.telemetry.errorText
                        color: Theme.textSecondary
                        font.family: Theme.monoFamily
                        font.pixelSize: Theme.fontSecondary
                    }
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "Place the race files in that folder and restart F1Pulse."
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSecondary
                }
            }
        }
    }

    // Exit (STATES S20, S20B; E15, E16). The first close request is refused while ChatBridge stops the answer or
    // waits for the model load; closeReady() then quits. A second close while closing does nothing.
    // aboutToQuit -> shutdown() in main.cpp stays as the fallback.
    property bool closing: false
    property bool closeDone: false
    property bool closeWaitsForLoad: false

    onClosing: close => {
        if (closeDone)
            return
        close.accepted = false
        if (closing)
            return
        closing = true
        closeWaitsForLoad = chat.state === ChatBridge.State.Loading
        closeScrim.open()
        // Let the scrim paint first: stopping an answer joins the worker on this thread.
        closeDelay.start()
    }

    Timer {
        id: closeDelay
        interval: 50
        onTriggered: window.chat.requestClose()
    }

    Connections {
        target: window.chat
        function onCloseReady() {
            window.closeDone = true
            Qt.quit()
        }
    }

    // A modal popup, so it also covers the drawer and blocks every input.
    Popup {
        id: closeScrim

        anchors.centerIn: Overlay.overlay
        modal: true
        dim: true
        closePolicy: Popup.NoAutoClose
        padding: Theme.space24
        width: Math.min(window.closeWaitsForLoad ? 520 : 420, window.width - 64)
        Overlay.modal: Rectangle { color: Theme.scrim }

        background: Rectangle {
            radius: Theme.radiusBlock
            color: Theme.panel
            border.width: 1
            border.color: Theme.divider
        }

        contentItem: ColumnLayout {
            spacing: Theme.space8

            Label {
                Layout.alignment: Qt.AlignHCenter
                text: "Closing…"
                color: Theme.textPrimary
                font.pixelSize: Theme.fontTitle
                font.weight: Theme.weightSemiBold
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: window.closeWaitsForLoad
                      ? "Waiting for the model to finish loading before it can be unloaded. This can take up to 15 s."
                      : "Stopping the answer and unloading the model"
                color: Theme.textSecondary
                font.pixelSize: Theme.fontBody
            }
        }
    }
}
