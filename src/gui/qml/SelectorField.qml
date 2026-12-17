import QtQuick
import QtQuick.Controls

// The closed selector (UI-SPEC §3.2): 34 px, raised, 1 px divider border, radius 6, the value in 13 px tabular
// figures and a chevron in textSecondary. Clicking it, or Space/Enter/↓ with focus, opens `popup`.
AbstractButton {
    id: control

    property Popup popup
    property alias valueText: value.text
    property color valueColor: Theme.textPrimary

    implicitHeight: Theme.selectorHeight
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    opacity: enabled ? 1.0 : Theme.disabledOpacity
    Accessible.role: Accessible.ComboBox
    Accessible.name: value.text

    onClicked: if (popup) popup.opened ? popup.close() : popup.open()
    Keys.onDownPressed: if (popup) popup.open()

    background: Rectangle {
        radius: Theme.radiusBlock
        color: control.hovered ? Theme.hover : Theme.raised
        border.width: 1
        border.color: control.visualFocus || (control.popup && control.popup.opened) ? Theme.textSecondary
                                                                                      : Theme.divider
    }

    contentItem: Item {
        Label {
            id: value
            anchors.left: parent.left
            anchors.leftMargin: Theme.space12
            anchors.right: chevron.left
            anchors.rightMargin: Theme.space8
            anchors.verticalCenter: parent.verticalCenter
            color: control.valueColor
            font.pixelSize: Theme.fontBody
            font.features: { "tnum": 1 }
            elide: Text.ElideRight
        }
        Label {
            id: chevron
            anchors.right: parent.right
            anchors.rightMargin: Theme.space12
            anchors.verticalCenter: parent.verticalCenter
            text: "⌄"
            color: Theme.textSecondary
            font.pixelSize: Theme.fontBody
            topPadding: -4 // the glyph sits low in its box
        }
    }
}
