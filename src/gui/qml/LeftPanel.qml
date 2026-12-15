pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Left panel (UI-SPEC §3, STATES S02/S03C/S05/S07/S18B): brand row, selectors, TIMING, GAP, TELEMETRY SUMMARY, data
// warnings and CIRCUIT, all in one vertical scroll. Every value is a string formatted by TelemetryController; nothing
// is computed here. A view without driver B (solo, or B has no telemetry on the lap) shows A only.
Rectangle {
    id: root

    required property TelemetryController telemetry

    readonly property bool raceLoaded: telemetry.drivers.length > 0
    readonly property bool hasView: telemetry.state === TelemetryController.Ready
    readonly property bool single: telemetry.solo || telemetry.bMissingTelemetry
    readonly property var rows: telemetry.timingRows // Lap, S1, S2, S3
    // Summary value columns fit the widest value the controller formats ("310.0 km/h"); the label column takes the
    // rest. UI-SPEC's 96 px label column leaves two value columns too narrow for it at 280 px.
    readonly property real summaryValueWidth: Math.ceil(widestValue.advanceWidth)

    TextMetrics {
        id: widestValue
        font.pixelSize: Theme.fontBody
        font.features: { "tnum": 1 }
        text: "000.0 km/h"
    }

    color: Theme.panel

    Rectangle { // 1 px divider on the right
        anchors.right: parent.right
        width: 1
        height: parent.height
        color: Theme.divider
    }

    // ---- building blocks ----------------------------------------------------------------------------------------

    component SmallLabel: Label {
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSmall
    }

    component Divider: Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        color: Theme.divider
    }

    component Selector: ComboBox {
        id: selector

        property var selected // the controller's current value
        signal picked(var value)

        Layout.fillWidth: true
        implicitHeight: Theme.selectorHeight
        topInset: 0
        bottomInset: 0
        currentIndex: model ? model.indexOf(selected) : -1
        font.pixelSize: Theme.fontBody
        font.features: { "tnum": 1 }
        background: Rectangle {
            radius: Theme.radiusBlock
            color: selector.hovered ? Theme.hover : Theme.raised
            border.width: 1
            border.color: selector.visualFocus || selector.popup.visible ? Theme.textSecondary : Theme.divider
        }
        onActivated: index => {
            const value = model[index]
            // Activation assigns currentIndex; restore the binding so the controller stays the source of truth.
            currentIndex = Qt.binding(() => model ? model.indexOf(selected) : -1)
            picked(value)
        }
    }

    // The selector itself is the row's second child, declared where the row is used.
    component SelectorRow: RowLayout {
        property alias label: rowLabel.text
        property alias labelColor: rowLabel.color

        Layout.fillWidth: true
        spacing: 0

        Label {
            id: rowLabel
            Layout.preferredWidth: 62
            font.pixelSize: Theme.fontSecondary
        }
    }

    // One driver's lap and sector times; the faster lap time is 700, the faster sector 600.
    component TimingCard: Block {
        id: card

        property string code
        property color accent
        property bool isA
        property var rows: [] // timingRows: Lap, S1, S2, S3

        function value(row) { return row ? (card.isA ? row.a : row.b) : null }
        function faster(row) { return row ? row.sign === (card.isA ? -1 : 1) : false }

        padX: 10
        padY: Theme.space8
        spacing: 2

        Label {
            text: card.code
            color: card.accent
            font.pixelSize: Theme.fontSecondary
            font.weight: Theme.weightBold
        }
        ValueText {
            value: card.value(card.rows[0])
            font.pixelSize: Theme.fontLapTime
            font.weight: card.faster(card.rows[0]) ? Theme.weightBold : Theme.weightMedium
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space6

            Repeater {
                model: 3

                RowLayout {
                    id: sector

                    required property int index
                    readonly property var row: card.rows[index + 1]

                    Layout.fillWidth: true
                    Layout.preferredWidth: 1 // equal thirds
                    spacing: Theme.space4

                    SmallLabel { text: "S" + (sector.index + 1) }
                    ValueText {
                        Layout.fillWidth: true
                        value: card.value(sector.row)
                        font.weight: card.faster(sector.row) ? Theme.weightSemiBold : Theme.weightRegular
                        elide: Text.ElideRight
                    }
                }
            }
        }
    }

    // ---- content -------------------------------------------------------------------------------------------------

    ScrollView {
        id: scroll

        anchors.fill: parent
        anchors.rightMargin: 1 // keep the divider visible
        contentWidth: availableWidth
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical: ScrollBar {
            id: bar

            parent: scroll
            x: scroll.width - width - 3
            y: scroll.topPadding
            height: scroll.availableHeight
            policy: ScrollBar.AsNeeded
            hoverEnabled: true
            padding: 0
            contentItem: Rectangle {
                implicitWidth: bar.hovered || bar.pressed ? 8 : 4
                radius: 2
                color: Theme.scrollThumb
                opacity: bar.size < 1.0 ? 1.0 : 0.0
            }
            background: null
        }

        ColumnLayout {
            id: content

            width: scroll.availableWidth
            spacing: Theme.space20

            // 1. Brand row: "F1Pulse" and the version pill (Δ1, no logo).
            RowLayout {
                Layout.topMargin: 14 // panel padding
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: 18
                Layout.preferredHeight: 36
                spacing: Theme.space8

                Label {
                    text: "F1Pulse"
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontBrand
                    font.weight: Theme.weightBold
                }
                Rectangle {
                    implicitWidth: pill.implicitWidth + 2 * Theme.space6
                    implicitHeight: pill.implicitHeight + 2
                    radius: Theme.radiusChip
                    color: "transparent"
                    border.width: 1
                    border.color: Theme.divider

                    Label {
                        id: pill
                        anchors.centerIn: parent
                        text: "v0.2"
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSmall
                        font.features: { "tnum": 1 }
                    }
                }
                Item { Layout.fillWidth: true }
            }

            // 2. Selectors.
            ColumnLayout {
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: 18
                spacing: Theme.space6

                SelectorRow {
                    label: "Driver A"
                    labelColor: Theme.driverA

                    Selector {
                        enabled: root.raceLoaded
                        model: root.telemetry.drivers
                        selected: root.telemetry.driverA
                        onPicked: value => root.telemetry.select(value, root.telemetry.driverB, root.telemetry.lap)
                    }
                }
                SelectorRow {
                    label: "Driver B"
                    labelColor: Theme.driverB

                    Selector {
                        enabled: root.raceLoaded
                        model: root.telemetry.drivers
                        selected: root.telemetry.driverB
                        onPicked: value => root.telemetry.select(root.telemetry.driverA, value, root.telemetry.lap)
                    }
                }
                SelectorRow {
                    label: "Lap"
                    labelColor: Theme.textPrimary

                    Selector {
                        enabled: root.raceLoaded
                        model: root.telemetry.laps
                        selected: root.telemetry.lap
                        displayText: root.telemetry.lap > 0 ? "Lap " + root.telemetry.lap : ""
                        onPicked: value => root.telemetry.select(root.telemetry.driverA, root.telemetry.driverB, value)
                    }
                }
            }

            // States without values: loading, an invalid selection or a lap that failed to load.
            Label {
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: 18
                Layout.fillWidth: true
                visible: !root.hasView && text.length > 0
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontBody
                color: root.telemetry.state === TelemetryController.LapError
                       || root.telemetry.state === TelemetryController.RaceError ? Theme.deltaLoss
                                                                                 : Theme.textSecondary
                text: {
                    switch (root.telemetry.state) {
                    case TelemetryController.LoadingRace: return "Loading telemetry…"
                    case TelemetryController.LoadingLap: return "Loading lap " + root.telemetry.lap + "…"
                    case TelemetryController.Ready:
                    case TelemetryController.Closed: return ""
                    default: return root.telemetry.errorText
                    }
                }
            }

            // S01: skeleton blocks while the race loads.
            Repeater {
                model: root.telemetry.state === TelemetryController.LoadingRace ? [120, 96, 132] : []

                Rectangle {
                    id: skeleton

                    required property int modelData
                    Layout.leftMargin: Theme.space16
                    Layout.rightMargin: 18
                    Layout.fillWidth: true
                    Layout.preferredHeight: skeleton.modelData
                    radius: Theme.radiusBlock
                    color: Theme.raised
                    opacity: 0.6
                }
            }

            // 3. TIMING: one card per shown driver.
            ColumnLayout {
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: 18
                visible: root.hasView
                spacing: Theme.space8

                SectionLabel { text: "Timing" }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space6

                    TimingCard { code: root.telemetry.driverA; accent: Theme.driverA; isA: true; rows: root.rows }
                    TimingCard {
                        visible: !root.single
                        code: root.telemetry.driverB
                        accent: Theme.driverB
                        isA: false
                        rows: root.rows
                    }
                }
            }

            // 4. GAP: signed A − B per lap and sector; not shown without driver B.
            ColumnLayout {
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: 18
                visible: root.hasView && !root.single
                spacing: Theme.space8

                SectionLabel { text: "Gap" }

                Block {
                    padY: 10

                    SmallLabel {
                        Layout.bottomMargin: Theme.space4
                        text: "Δ " + root.telemetry.driverA + " − " + root.telemetry.driverB + ", s"
                    }
                    Repeater {
                        model: root.rows

                        ColumnLayout {
                            id: gapRow

                            required property var modelData
                            required property int index

                            Layout.fillWidth: true
                            spacing: 0

                            Divider { visible: gapRow.index > 0 }
                            RowLayout {
                                Layout.fillWidth: true
                                Layout.topMargin: Theme.space4
                                Layout.bottomMargin: Theme.space4

                                Label {
                                    Layout.fillWidth: true
                                    text: gapRow.modelData.label
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontBody
                                }
                                ValueText {
                                    value: gapRow.modelData.delta
                                    font.weight: Theme.weightSemiBold
                                    valueColor: gapRow.modelData.sign < 0 ? Theme.deltaGain
                                              : gapRow.modelData.sign > 0 ? Theme.deltaLoss : Theme.textPrimary
                                }
                            }
                        }
                    }
                }
            }

            // 5. TELEMETRY SUMMARY, then 6. the data-warnings badge right under it.
            ColumnLayout {
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: 18
                visible: root.hasView
                spacing: Theme.space8

                SectionLabel { text: "Telemetry summary" }

                Block {
                    padX: 10
                    padY: 10

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.bottomMargin: Theme.space4
                        spacing: Theme.space4

                        Item { Layout.fillWidth: true }
                        Label {
                            Layout.preferredWidth: root.summaryValueWidth
                            horizontalAlignment: Text.AlignRight
                            text: root.telemetry.driverA
                            color: Theme.driverA
                            font.pixelSize: Theme.fontSmall
                            font.weight: Theme.weightBold
                        }
                        Label {
                            visible: !root.single
                            Layout.preferredWidth: root.summaryValueWidth
                            horizontalAlignment: Text.AlignRight
                            text: root.telemetry.driverB
                            color: Theme.driverB
                            font.pixelSize: Theme.fontSmall
                            font.weight: Theme.weightBold
                        }
                    }
                    Repeater {
                        model: root.telemetry.summaryRows

                        ColumnLayout {
                            id: summaryRow

                            required property var modelData
                            required property int index

                            Layout.fillWidth: true
                            spacing: 0

                            Divider { visible: summaryRow.index > 0 }
                            RowLayout {
                                Layout.fillWidth: true
                                Layout.topMargin: Theme.space4
                                Layout.bottomMargin: Theme.space4
                                spacing: Theme.space4

                                Label {
                                    Layout.fillWidth: true
                                    text: summaryRow.modelData.label
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSecondary // 12 px: "Avg Throttle" fits beside two values
                                    elide: Text.ElideRight

                                    HoverHandler { id: hint }
                                    ToolTip.visible: hint.hovered && summaryRow.modelData.hint.length > 0
                                    ToolTip.delay: 500
                                    ToolTip.text: summaryRow.modelData.hint
                                }
                                ValueText {
                                    Layout.preferredWidth: root.summaryValueWidth
                                    horizontalAlignment: Text.AlignRight
                                    value: summaryRow.modelData.a
                                }
                                ValueText {
                                    visible: !root.single
                                    Layout.preferredWidth: root.summaryValueWidth
                                    horizontalAlignment: Text.AlignRight
                                    value: summaryRow.modelData.b
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    visible: root.telemetry.warnings.length > 0
                    implicitWidth: badgeText.implicitWidth + 2 * Theme.space8
                    implicitHeight: badgeText.implicitHeight + Theme.space8
                    radius: Theme.radiusChip
                    color: Theme.warningFill
                    border.width: 1
                    border.color: Theme.warningOutline
                    Accessible.role: Accessible.StaticText
                    Accessible.name: badgeText.text + ": " + root.telemetry.warnings.join(". ")

                    Label {
                        id: badgeText
                        anchors.centerIn: parent
                        text: "⚠ " + root.telemetry.warnings.length
                              + (root.telemetry.warnings.length === 1 ? " data warning" : " data warnings")
                        color: Theme.warning
                        font.pixelSize: Theme.fontSecondary
                        font.features: { "tnum": 1 }
                    }

                    HoverHandler { id: warningHover }
                    ToolTip.visible: warningHover.hovered
                    ToolTip.text: root.telemetry.warnings.join("\n")
                }
            }

            // 7. CIRCUIT: the map (drawn from data in U6) and the race caption, 16 px apart (Δ7).
            ColumnLayout {
                Layout.bottomMargin: 14 // panel padding
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: 18
                visible: root.hasView
                spacing: Theme.space8

                SectionLabel { text: "Circuit" }

                Block {
                    padX: Theme.space12
                    padY: Theme.space12
                    spacing: Theme.space16

                    Image {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(190, width * sourceSize.height / Math.max(1, sourceSize.width))
                        source: "assets/track_silverstone_light.png"
                        fillMode: Image.PreserveAspectFit
                        opacity: 0.85
                        smooth: true
                        mipmap: true
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: root.telemetry.raceTitle
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSecondary
                        elide: Text.ElideRight
                    }
                }
            }
        }
    }
}
