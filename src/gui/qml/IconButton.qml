import QtQuick
import QtQuick.Controls
import QtQuick.Effects

// 36 px icon-only button (UI-SPEC §5): rest, hover, active (its drawer view is open) and disabled, a tooltip that
// names the shortcut after 500 ms, and an optional 7 px status dot (STATES Δ2).
AbstractButton {
    id: control

    property url iconSource // a white-on-transparent SVG, tinted with iconColor
    property color iconColor: Theme.textPrimary
    property string toolTipText
    property bool active
    property color dotColor: "transparent"
    property bool showDot: false

    implicitWidth: Theme.iconButtonSize
    implicitHeight: Theme.iconButtonSize
    hoverEnabled: true
    focusPolicy: Qt.TabFocus
    opacity: enabled ? 1.0 : Theme.disabledOpacity
    Accessible.role: Accessible.Button
    Accessible.name: toolTipText

    ToolTip.visible: hovered && toolTipText.length > 0
    ToolTip.delay: 500
    ToolTip.text: toolTipText

    background: Rectangle {
        radius: Theme.radiusButton
        color: control.active ? Theme.raised : control.hovered || control.visualFocus ? Theme.hover : "transparent"

        Rectangle { // active bar: brand red, inset 9 px, 3 px from the bottom
            visible: control.active
            x: 9
            width: parent.width - 18
            height: 2
            y: parent.height - 3 - height
            color: Theme.brand
        }
    }

    contentItem: Item {
        Image {
            id: icon
            anchors.centerIn: parent
            width: Theme.iconSize
            height: Theme.iconSize
            source: control.iconSource
            sourceSize: Qt.size(Theme.iconSize, Theme.iconSize)
            fillMode: Image.PreserveAspectFit
            smooth: true
            visible: false // drawn through the tint below
        }
        MultiEffect {
            anchors.fill: icon
            source: icon
            colorization: 1.0
            colorizationColor: control.iconColor
        }
    }

    Rectangle { // status dot, top right of the icon
        visible: control.showDot
        width: 7
        height: 7
        radius: 3.5
        x: parent.width - 9 - width / 2
        y: 7
        color: control.dotColor
        border.width: 1
        border.color: Theme.window
    }
}
