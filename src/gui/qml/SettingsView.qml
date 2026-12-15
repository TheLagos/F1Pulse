import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The drawer's Settings view. Its groups arrive with U9 (STATES S14-S16); until then it shows only its header.
Item {
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.space16
        spacing: Theme.space12

        Label {
            text: "Settings"
            color: Theme.textPrimary
            font.pixelSize: Theme.fontTitle
            font.weight: Theme.weightSemiBold
        }
        Item { Layout.fillHeight: true }
    }
}
