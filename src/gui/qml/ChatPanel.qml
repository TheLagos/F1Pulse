import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Chat about the selected lap: header, message area, input row. Not connected to the model yet: while
// `available` is false the input and Send are disabled and a hint says so. Connecting ChatBridge later sets
// `available`, fills the message area and sends from the input; the layout stays as it is.
Rectangle {
    id: root

    required property TelemetryController telemetry
    property bool available: false

    readonly property bool hasSelection: telemetry.driverA.length > 0 && telemetry.driverB.length > 0
                                         && telemetry.lap > 0

    color: Theme.panel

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

        // ---- messages: empty until the chat is connected --------------------------------
        Item {
            id: messageArea
            Layout.fillWidth: true
            Layout.fillHeight: true
        }

        // ---- input ---------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            TextField {
                id: input
                Layout.fillWidth: true
                enabled: root.available
                placeholderText: qsTr("Ask a question")
                font.pixelSize: 13
            }

            Button {
                text: qsTr("Send")
                enabled: root.available && input.text.trim().length > 0
            }
        }

        Label {
            Layout.fillWidth: true
            visible: !root.available
            text: qsTr("Chat coming soon")
            color: Theme.textSecondary
            font.pixelSize: 12
            horizontalAlignment: Text.AlignHCenter
        }
    }
}
