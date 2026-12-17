import QtQuick
import QtQuick.Controls

// A formatted value from the controller. A missing one ("unavailable", null or empty) shows "—" in textSecondary,
// with "unavailable" in its tooltip and accessible name (STATES Δ14). Numbers use tabular figures.
Label {
    id: control

    property var value
    property color valueColor: Theme.textPrimary
    readonly property bool missing: value === undefined || value === null || value === "" || value === "unavailable"

    text: missing ? "—" : value
    color: missing ? Theme.textSecondary : valueColor
    font.pixelSize: Theme.fontBody
    font.features: { "tnum": 1 }
    Accessible.name: missing ? "unavailable" : text

    HoverHandler { id: hover; enabled: control.missing }
    ToolTip.visible: control.missing && hover.hovered
    ToolTip.delay: 500
    ToolTip.text: "unavailable"
}
