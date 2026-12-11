import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Selectors, timing with A-B deltas, telemetry summary and data warnings (TASK-007 §4.2).
// Every value is a string formatted by TelemetryController; nothing is computed here.
Rectangle {
    id: root

    required property TelemetryController telemetry

    readonly property bool raceLoaded: telemetry.drivers.length > 0
    readonly property bool hasView: telemetry.state === TelemetryController.Ready

    color: Theme.panel

    component SectionTitle: Label {
        color: Theme.textSecondary
        font.pixelSize: 11
        font.letterSpacing: 1.2
        font.capitalization: Font.AllUppercase
    }

    component Cell: Label {
        Layout.preferredWidth: 60
        Layout.fillWidth: true
        horizontalAlignment: Text.AlignRight
        color: Theme.textPrimary
        font.pixelSize: 13
        font.features: { "tnum": 1 }
        elide: Text.ElideRight
    }

    component RowLabel: Label {
        Layout.preferredWidth: 84
        color: Theme.textSecondary
        font.pixelSize: 13
    }

    component Selector: ComboBox {
        id: selector

        property var selected // the controller's current value
        signal picked(var value)

        Layout.fillWidth: true
        enabled: root.raceLoaded
        currentIndex: model ? model.indexOf(selected) : -1
        font.features: { "tnum": 1 }
        onActivated: index => {
            const value = model[index]
            // Activation assigns currentIndex; restore the binding so the controller stays the source of truth.
            currentIndex = Qt.binding(() => model ? model.indexOf(selected) : -1)
            picked(value)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 14

        // ---- selectors -----------------------------------------------------------------
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 10
            rowSpacing: 2

            Label { text: qsTr("Driver A"); color: Theme.driverA; font.pixelSize: 13 }
            Selector {
                model: root.telemetry.drivers
                selected: root.telemetry.driverA
                onPicked: value => root.telemetry.select(value, root.telemetry.driverB, root.telemetry.lap)
            }

            Label { text: qsTr("Driver B"); color: Theme.driverB; font.pixelSize: 13 }
            Selector {
                model: root.telemetry.drivers
                selected: root.telemetry.driverB
                onPicked: value => root.telemetry.select(root.telemetry.driverA, value, root.telemetry.lap)
            }

            Label { text: qsTr("Lap"); color: Theme.textPrimary; font.pixelSize: 13 }
            Selector {
                model: root.telemetry.laps
                selected: root.telemetry.lap
                displayText: root.telemetry.lap > 0 ? qsTr("Lap %1").arg(root.telemetry.lap) : ""
                onPicked: value => root.telemetry.select(root.telemetry.driverA, root.telemetry.driverB, value)
            }
        }

        Label {
            Layout.fillWidth: true
            text: root.telemetry.sourceLine
            color: Theme.textSecondary
            font.pixelSize: 11
            elide: Text.ElideRight
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // ---- states without values -----------------------------------------------------
        Label {
            Layout.fillWidth: true
            visible: !root.hasView
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            font.pixelSize: 13
            color: root.telemetry.state === TelemetryController.RaceError
                   || root.telemetry.state === TelemetryController.LapError ? Theme.deltaLoss : Theme.textSecondary
            text: {
                switch (root.telemetry.state) {
                case TelemetryController.LoadingRace: return qsTr("Loading race…")
                case TelemetryController.LoadingLap: return qsTr("Loading lap…")
                case TelemetryController.Closed: return ""
                default: return root.telemetry.errorText
                }
            }
        }

        // ---- timing --------------------------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            visible: root.hasView
            spacing: 6

            SectionTitle { text: qsTr("Timing") }

            RowLayout {
                Layout.fillWidth: true
                RowLabel { text: "" }
                Cell { text: root.telemetry.driverA; color: Theme.driverA; font.pixelSize: 11 }
                Cell { text: root.telemetry.driverB; color: Theme.driverB; font.pixelSize: 11 }
                Cell { text: qsTr("Δ (A−B)"); color: Theme.textSecondary; font.pixelSize: 11 }
            }

            Repeater {
                model: root.telemetry.timingRows

                RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    RowLabel { text: modelData.label }
                    Cell { text: modelData.a }
                    Cell { text: modelData.b }
                    Cell {
                        text: modelData.delta
                        color: modelData.sign < 0 ? Theme.deltaGain
                             : modelData.sign > 0 ? Theme.deltaLoss : Theme.textPrimary
                    }
                }
            }
        }

        // ---- telemetry summary ---------------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            visible: root.hasView
            spacing: 6

            SectionTitle { text: qsTr("Telemetry summary") }

            RowLayout {
                Layout.fillWidth: true
                RowLabel { text: "" }
                Cell { text: root.telemetry.driverA; color: Theme.driverA; font.pixelSize: 11 }
                Cell { text: root.telemetry.driverB; color: Theme.driverB; font.pixelSize: 11 }
            }

            Repeater {
                model: root.telemetry.summaryRows

                RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    RowLabel {
                        text: modelData.label
                        HoverHandler { id: hint }
                        ToolTip.visible: hint.hovered && modelData.hint.length > 0
                        ToolTip.text: modelData.hint
                    }
                    Cell { text: modelData.a }
                    Cell { text: modelData.b }
                }
            }
        }

        // ---- data warnings: one compact badge, details on hover ------------------------------
        Rectangle {
            visible: root.hasView && root.telemetry.warnings.length > 0
            Layout.preferredWidth: badgeText.implicitWidth + 16
            Layout.preferredHeight: badgeText.implicitHeight + 8
            radius: 4
            readonly property color amber: Material.color(Material.Amber)
            color: Qt.rgba(amber.r, amber.g, amber.b, 0.15)
            border.color: Material.color(Material.Amber)

            Label {
                id: badgeText
                anchors.centerIn: parent
                text: root.telemetry.warnings.length === 1 ? qsTr("⚠ 1 data warning")
                                                           : qsTr("⚠ %1 data warnings").arg(root.telemetry.warnings.length)
                color: Material.color(Material.Amber)
                font.pixelSize: 12
                font.features: { "tnum": 1 }
            }

            HoverHandler { id: warningHover }
            ToolTip.visible: warningHover.hovered
            ToolTip.text: root.telemetry.warnings.join("\n")
        }

        Item { Layout.fillHeight: true }
    }
}
