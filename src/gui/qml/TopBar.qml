import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// 52 px bar over the chart column (UI-SPEC §4, STATES Δ15): the comparison title in driver colours and the chat
// and settings buttons. No gap chip.
Rectangle {
    id: root

    required property TelemetryController telemetry
    required property ChatBridge chat
    property string openView // "", "chat" or "settings": the drawer view that is open

    signal chatClicked()
    signal settingsClicked()

    readonly property bool hasSelection: telemetry.driverA.length > 0 && telemetry.lap > 0

    implicitHeight: Theme.topBarHeight
    color: Theme.window

    component TitlePart: Label {
        font.pixelSize: Theme.fontTitle
        font.weight: Theme.weightSemiBold
        font.features: { "tnum": 1 }
        color: Theme.textPrimary
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.space20
        anchors.rightMargin: Theme.space12
        spacing: 0

        // "HAM vs VER · Lap 3", "HAM · Lap 3" solo, "HAM  VER: no telemetry on this lap  · Lap 27" on E3 (S18B).
        RowLayout {
            id: title

            Layout.fillWidth: true
            visible: root.hasSelection
            spacing: 0
            Accessible.role: Accessible.Heading
            Accessible.name: root.telemetry.bMissingTelemetry
                             ? root.telemetry.driverA + ", " + root.telemetry.driverB
                               + ": no telemetry on this lap, Lap " + root.telemetry.lap
                             : root.telemetry.solo ? root.telemetry.driverA + ", Lap " + root.telemetry.lap
                             : root.telemetry.driverA + " versus " + root.telemetry.driverB + ", Lap "
                               + root.telemetry.lap

            TitlePart { text: root.telemetry.driverA; color: Theme.driverA }
            TitlePart {
                visible: !root.telemetry.solo && !root.telemetry.bMissingTelemetry
                text: " vs "
                color: Theme.textSecondary
                font.weight: Theme.weightRegular
            }
            TitlePart {
                visible: !root.telemetry.solo
                Layout.leftMargin: root.telemetry.bMissingTelemetry ? Theme.space8 : 0
                text: root.telemetry.bMissingTelemetry ? root.telemetry.driverB + ": no telemetry on this lap"
                                                       : root.telemetry.driverB
                color: Theme.driverB
            }
            TitlePart {
                Layout.leftMargin: root.telemetry.bMissingTelemetry ? Theme.space8 : 0
                text: " · Lap " + root.telemetry.lap
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
        Item { Layout.fillWidth: true; visible: !title.visible }

        RowLayout {
            spacing: Theme.space4

            IconButton {
                id: chatButton

                iconSource: "assets/chat.svg"
                toolTipText: "Chat (Ctrl+K)"
                active: root.openView === "chat"
                // S01: no chat until the race has loaded; settings stays available.
                enabled: root.telemetry.state !== TelemetryController.LoadingRace
                showDot: root.chat.state === ChatBridge.State.Loading || root.chat.state === ChatBridge.State.Failed
                dotColor: root.chat.state === ChatBridge.State.Failed ? Theme.deltaLoss : Theme.warning
                onClicked: root.chatClicked()
            }
            IconButton {
                iconSource: "assets/settings.svg"
                toolTipText: "Settings (Ctrl+,)"
                active: root.openView === "settings"
                onClicked: root.settingsClicked()
            }
        }
    }

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: Theme.divider
    }
}
