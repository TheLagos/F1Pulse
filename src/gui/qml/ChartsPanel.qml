import QtQuick
import QtQuick.Controls

// Speed, throttle and brake along the lap distance with one shared cursor (TASK-007 §4.3).
Item {
    id: root

    required property TelemetryController telemetry

    // Lap distance in metres under the pointer, -1 when not hovering. Set by any chart, drawn by all.
    property real cursorDistance: -1
    readonly property real axisHeight: 26

    component Chart: TraceChart {
        id: chart

        width: parent.width
        driverA: root.telemetry.driverA
        driverB: root.telemetry.driverB
        distanceMax: root.telemetry.lapDistance ?? 0
        cursorDistance: root.cursorDistance
        axisHeight: root.axisHeight
        colorA: Theme.driverA
        colorB: Theme.driverB
        gridColor: Theme.grid
        textColor: Theme.textPrimary
        secondaryTextColor: Theme.textSecondary
        cursorColor: Theme.cursor
        badgeColor: Theme.userBubble

        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.NoButton
            onPositionChanged: mouse => root.cursorDistance = chart.distanceAt(mouse.x)
            onExited: root.cursorDistance = -1
        }
    }

    Column {
        id: charts

        // Speed 50 %, throttle 30 %, brake 20 % of the plot height; the brake chart also carries the axis.
        readonly property real plotHeight: Math.max(0, height - root.axisHeight)

        anchors.fill: parent
        anchors.margins: 12
        spacing: 0

        Chart {
            height: charts.plotHeight * 0.5
            kind: TraceChart.Speed
            title: qsTr("Speed")
            series: root.telemetry.speedSeries
        }
        Chart {
            height: charts.plotHeight * 0.3
            kind: TraceChart.Throttle
            title: qsTr("Throttle")
            series: root.telemetry.throttleSeries
        }
        Chart {
            height: charts.plotHeight * 0.2 + root.axisHeight
            kind: TraceChart.Brake
            title: qsTr("Brake")
            series: root.telemetry.brakeSeries
            showAxis: true
        }
    }
}
