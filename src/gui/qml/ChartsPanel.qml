pragma ComponentBehavior: Bound

import QtQuick

// Speed, throttle and brake along the lap distance with the sector bar and one shared, sticky cursor (UI-SPEC §6,
// STATES S02, S05-S07). The charts do every distance-to-pixel mapping; this file only routes values and pointer events.
Item {
    id: root

    required property TelemetryController telemetry

    // Lap distance in metres under the last hover, -1 before the first one. It stays when the pointer leaves (S06).
    property real cursorDistance: -1
    // Whether the pointer is over a chart: gap band labels show only then (the cursor itself stays, S06).
    property bool pointerOver: false
    // The focused sector (0-2), -1 for none. Click a segment to focus it, click it again or press Esc to clear.
    property int focusedSector: -1

    readonly property int sectorBarHeight: 36 // the 28 px bar and its 8 px gap
    readonly property int axisHeight: 22
    readonly property int chartSpacing: Theme.space8

    function clearFocus() { focusedSector = -1 }

    Connections {
        target: root.telemetry
        function onViewChanged() { root.focusedSector = -1 }
    }

    Column {
        id: charts

        // Speed 55 %, throttle 30 %, brake 15 % of what is left after the sector bar, the axis and the gaps.
        readonly property real plotHeight: Math.max(0, height - root.sectorBarHeight - root.axisHeight
                                                    - 2 * root.chartSpacing)

        anchors.fill: parent
        anchors.topMargin: Theme.space4
        anchors.rightMargin: Theme.space20
        anchors.bottomMargin: Theme.space12
        anchors.leftMargin: Theme.space8
        spacing: root.chartSpacing

        // The speed chart also carries the sector bar, the brake chart the distance axis. The model holds constants
        // only, so a resize changes each chart's height without the Repeater building the charts again.
        Repeater {
            model: [
                { kind: TraceChart.Speed, title: "Speed", hint: "Hover the charts to read values", sectorBar: true,
                  share: 0.55 },
                { kind: TraceChart.Throttle, title: "Throttle", share: 0.30 },
                { kind: TraceChart.Brake, title: "Brake", share: 0.15 }
            ]

            TraceChart {
                id: chart

                required property var modelData

                width: charts.width
                height: charts.plotHeight * chart.modelData.share
                        + (chart.modelData.sectorBar ? root.sectorBarHeight : 0)
                        + (chart.modelData.kind === TraceChart.Brake ? root.axisHeight : 0)
                kind: chart.modelData.kind
                title: chart.modelData.title
                hint: chart.modelData.hint ?? ""
                sectorBarHeight: chart.modelData.sectorBar ? root.sectorBarHeight : 0
                showGapLabels: chart.modelData.kind === TraceChart.Speed
                showAxis: chart.modelData.kind === TraceChart.Brake
                series: chart.modelData.kind === TraceChart.Speed ? root.telemetry.speedSeries
                      : chart.modelData.kind === TraceChart.Throttle ? root.telemetry.throttleSeries
                      : root.telemetry.brakeSeries
                driverA: root.telemetry.driverA
                driverB: root.telemetry.driverB
                lapDistance: root.telemetry.lapDistance
                cursorDistance: root.cursorDistance
                sectorBar: root.telemetry.sectorBar
                focusedSector: root.focusedSector
                gapSpans: root.telemetry.gapSpans
                gapHoverDistance: root.pointerOver ? root.cursorDistance : -1
                axisHeight: root.axisHeight
                colorA: Theme.driverA
                colorB: Theme.driverB
                gridColor: Theme.grid
                textColor: Theme.textPrimary
                secondaryTextColor: Theme.textSecondary
                cursorColor: Theme.cursor
                raisedColor: Theme.raised
                backgroundColor: Theme.window
                dividerColor: Theme.divider
                focusDimColor: Theme.focusDim
                gainColor: Theme.deltaGain
                lossColor: Theme.deltaLoss
                warningColor: Theme.warning
                warningFillColor: Theme.warningFill
                warningOutlineColor: Theme.warningOutline
                traceFillAlpha: Theme.traceFillAlpha
                brakeBarAlpha: Theme.brakeBarAlpha

                MouseArea {
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton
                    onContainsMouseChanged: root.pointerOver = containsMouse
                    onPositionChanged: mouse => {
                        const distance = chart.distanceAt(mouse.x)
                        if (distance >= 0)
                            root.cursorDistance = distance
                    }
                    onClicked: mouse => {
                        const sector = chart.sectorAt(mouse.x, mouse.y)
                        if (sector >= 0)
                            root.focusedSector = root.focusedSector === sector ? -1 : sector
                    }
                }
            }
        }
    }
}
