import QtQuick
import QtQuick.Controls

// A text button for chat cards and the context sheet. Primary: light fill with dark text; otherwise `raised`.
AbstractButton {
    id: control

    property bool primary: false

    implicitWidth: label.implicitWidth + 2 * Theme.space12
    implicitHeight: 32
    hoverEnabled: true
    opacity: enabled ? 1.0 : Theme.disabledOpacity
    Accessible.role: Accessible.Button
    Accessible.name: text

    background: Rectangle {
        radius: Theme.radiusBlock
        color: control.primary ? (control.hovered ? Theme.textSecondary : Theme.textPrimary)
                               : (control.hovered || control.visualFocus ? Theme.hover : Theme.raised)
        border.width: control.primary ? 0 : 1
        border.color: Theme.divider
    }

    contentItem: Label {
        id: label

        text: control.text
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        color: control.primary ? Theme.window : Theme.textPrimary
        font.pixelSize: Theme.fontBody
        font.weight: Theme.weightMedium
    }
}
