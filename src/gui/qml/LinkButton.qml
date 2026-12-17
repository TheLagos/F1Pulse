import QtQuick
import QtQuick.Controls

// A text-only button for secondary actions in the chat ("What the model sees", Copy, Show raw text).
AbstractButton {
    id: control

    property int pixelSize: Theme.fontSecondary
    property bool underline: false
    property bool highlighted: false

    implicitWidth: label.implicitWidth
    implicitHeight: label.implicitHeight + 4
    hoverEnabled: true
    focusPolicy: Qt.TabFocus
    Accessible.role: Accessible.Button
    Accessible.name: text

    HoverHandler { cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor }

    background: null
    contentItem: Label {
        id: label

        text: control.text
        verticalAlignment: Text.AlignVCenter
        color: !control.enabled ? Theme.withAlpha(Theme.textSecondary, Theme.disabledOpacity)
               : control.hovered || control.visualFocus || control.highlighted ? Theme.textPrimary
               : Theme.textSecondary
        font.pixelSize: control.pixelSize
        font.underline: control.underline || control.visualFocus
    }
}
