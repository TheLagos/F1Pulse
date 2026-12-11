pragma Singleton

import QtQuick

// The only place that defines colours (TASK-007 §4.1). Everything else refers to Theme.*.
QtObject {
    readonly property color window: "#0F1115"
    readonly property color panel: "#161920"
    readonly property color userBubble: "#1E232D"
    readonly property color divider: "#252A34"
    readonly property color textPrimary: "#E6EDF3"
    readonly property color textSecondary: "#8B949E"
    readonly property color driverA: "#00D2BE"
    readonly property color driverB: "#FF6B4A"
    readonly property color deltaGain: "#3FB950"
    readonly property color deltaLoss: "#F85149"
    readonly property color grid: "#1E232D"
    readonly property color cursor: Qt.rgba(0.902, 0.929, 0.953, 0.4) // textPrimary at 40% opacity
    readonly property color shadow: Qt.rgba(0, 0, 0, 0.35) // drawer edge shadow
}
