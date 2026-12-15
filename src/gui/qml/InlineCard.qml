import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// An error card in the chat (STATES S17, S17B, S18): a "!" mark, a title, a plain-text body and its actions.
Rectangle {
    id: root

    property string title
    property string body
    default property alias actions: actionRow.data

    implicitHeight: column.implicitHeight + 2 * Theme.space16
    radius: Theme.radiusBubble
    color: Theme.errorFill
    border.width: 1
    border.color: Theme.errorOutline
    Accessible.role: Accessible.AlertMessage
    Accessible.name: title + ". " + body

    ColumnLayout {
        id: column

        anchors.fill: parent
        anchors.margins: Theme.space16
        spacing: Theme.space8

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space8

            Rectangle { // the "!" mark
                Layout.preferredWidth: 18
                Layout.preferredHeight: 18
                Layout.alignment: Qt.AlignTop
                radius: width / 2
                color: "transparent"
                border.width: 1.5
                border.color: Theme.deltaLoss

                Label {
                    anchors.centerIn: parent
                    text: "!"
                    color: Theme.deltaLoss
                    font.pixelSize: Theme.fontSmall
                    font.weight: Theme.weightBold
                }
            }

            Label {
                Layout.fillWidth: true
                text: root.title
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Theme.textPrimary
                font.pixelSize: Theme.fontBody + 1
                font.weight: Theme.weightSemiBold
            }
        }

        Label {
            Layout.fillWidth: true
            visible: root.body.length > 0
            text: root.body
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSecondary
            lineHeight: 1.25
        }

        Flow {
            id: actionRow

            Layout.fillWidth: true
            Layout.topMargin: Theme.space4
            spacing: Theme.space8
            visible: children.length > 0
        }
    }
}
