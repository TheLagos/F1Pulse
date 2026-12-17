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
    property real cursorDistance: -1 // the charts' cursor, for the map's driver dots
    property int focusedSector: -1   // the charts' focused sector, highlighted on the map

    // Where `driver` was at the chart cursor; `outline` is passed only so the binding follows a new view.
    function dotAt(driver, distance, outline) {
        return driver.length > 0 && distance >= 0 && outline.length > 0 ? telemetry.positionAt(driver, distance) : null
    }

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

            // 1. Brand row: the Duel logo (28 px, owner's artwork), "F1Pulse" and the version pill.
            RowLayout {
                Layout.topMargin: 14 // panel padding
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: 18
                Layout.preferredHeight: 36
                spacing: Theme.space8

                Image {
                    Layout.preferredWidth: 28
                    Layout.preferredHeight: 28
                    source: "assets/logo.svg"
                    sourceSize: Qt.size(28, 28)
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    Accessible.ignored: true
                }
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

            // 2. Selectors (S03, S03B, S04), with the A ⇄ B swap beside the two driver selectors.
            ColumnLayout {
                Layout.leftMargin: Theme.space16
                Layout.rightMargin: 18
                spacing: Theme.space6

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space6

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space6

                        SelectorRow {
                            label: "Driver A"
                            labelColor: Theme.driverA

                            SelectorField {
                                id: driverAField
                                Layout.fillWidth: true
                                enabled: root.raceLoaded
                                valueText: root.telemetry.driverA
                                popup: driverAPopup
                            }
                        }
                        SelectorRow {
                            label: "Driver B"
                            labelColor: Theme.driverB

                            SelectorField {
                                id: driverBField
                                Layout.fillWidth: true
                                enabled: root.raceLoaded
                                // S18B: B stays selected and is marked when it has no telemetry on this lap.
                                valueText: root.telemetry.solo ? "None"
                                         : root.telemetry.driverB + (root.telemetry.bMissingTelemetry ? " ⚠" : "")
                                valueColor: root.telemetry.solo ? Theme.textSecondary : Theme.textPrimary
                                popup: driverBPopup
                            }
                        }
                    }

                    // Swaps A and B on the same lap. Off in solo mode, where driver A has no None, and while B has
                    // no telemetry on this lap: B as driver A would have no lap to show.
                    AbstractButton {
                        id: swapButton

                        Layout.preferredWidth: Theme.swapButtonWidth
                        Layout.fillHeight: true
                        enabled: root.raceLoaded && !root.telemetry.solo && !root.telemetry.bMissingTelemetry
                        hoverEnabled: true
                        focusPolicy: Qt.TabFocus
                        opacity: enabled ? 1.0 : Theme.disabledOpacity
                        Accessible.role: Accessible.Button
                        Accessible.name: "Swap Driver A and Driver B"
                        ToolTip.visible: hovered
                        ToolTip.delay: 500
                        ToolTip.text: "Swap A and B"
                        onClicked: root.telemetry.select(root.telemetry.driverB, root.telemetry.driverA,
                                                         root.telemetry.lap)

                        background: Rectangle {
                            radius: Theme.radiusBlock
                            color: swapButton.hovered || swapButton.visualFocus ? Theme.hover : "transparent"
                        }
                        contentItem: Label {
                            text: "⇄"
                            rotation: 90 // the drivers sit one above the other
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            color: swapButton.hovered ? Theme.textPrimary : Theme.textSecondary
                            font.pixelSize: Theme.iconSize
                            font.weight: Theme.weightBold
                        }
                    }
                }
                SelectorRow {
                    Layout.rightMargin: Theme.swapButtonWidth + Theme.space6 // fields line up with the driver fields
                    label: "Lap"
                    labelColor: Theme.textPrimary

                    SelectorField {
                        id: lapField
                        Layout.fillWidth: true
                        enabled: root.raceLoaded
                        valueText: root.telemetry.lap > 0 ? "Lap " + root.telemetry.lap : ""
                        popup: lapPopup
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
                color: root.telemetry.state === TelemetryController.LapError ? Theme.deltaLoss : Theme.textSecondary
                text: {
                    switch (root.telemetry.state) {
                    case TelemetryController.LoadingRace: return "Loading telemetry…"
                    case TelemetryController.LoadingLap: return "Loading lap " + root.telemetry.lap + "…"
                    case TelemetryController.Ready:
                    case TelemetryController.RaceError: // S19: the card in the chart column says it
                    case TelemetryController.Closed: return ""
                    default: return root.telemetry.errorText
                    }
                }
            }

            // S01: skeleton blocks while the race loads.
            Repeater {
                model: root.telemetry.state === TelemetryController.LoadingRace
                       || root.telemetry.state === TelemetryController.RaceError ? [120, 96, 132] : []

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
                    id: badge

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

                    // S18B: to the right of the badge, the warnings grouped under each driver, in words.
                    ToolTip {
                        id: warningTip

                        readonly property real maxTextWidth: 300

                        parent: badge
                        x: badge.width + Theme.space8
                        y: 0
                        visible: warningHover.hovered
                        delay: 300
                        padding: 10
                        background: Rectangle {
                            radius: Theme.radiusBlock
                            color: Theme.hover
                            border.width: 1
                            border.color: Theme.divider
                        }
                        contentItem: ColumnLayout {
                            spacing: Theme.space8

                            Repeater {
                                model: root.telemetry.warningGroups

                                ColumnLayout {
                                    id: group

                                    required property var modelData

                                    spacing: 2

                                    Label {
                                        text: group.modelData.driver
                                        color: group.modelData.driver === root.telemetry.driverA ? Theme.driverA
                                                                                                 : Theme.driverB
                                        font.pixelSize: Theme.fontSecondary
                                        font.weight: Theme.weightBold
                                    }
                                    Repeater {
                                        model: group.modelData.items

                                        Label {
                                            required property string modelData

                                            Layout.maximumWidth: warningTip.maxTextWidth
                                            text: "· " + modelData
                                            wrapMode: Text.Wrap
                                            textFormat: Text.PlainText
                                            color: Theme.textPrimary
                                            font.pixelSize: Theme.fontSecondary
                                            font.features: { "tnum": 1 }
                                        }
                                    }
                                }
                            }
                        }
                    }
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

                    // Drawn from A's positions; passive (D4). Hidden when the lap has no positions.
                    TrackMap {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(190, width)
                        visible: root.telemetry.trackOutline.length > 0
                        outline: root.telemetry.trackOutline
                        ticks: root.telemetry.sectorTicks
                        focusedSector: root.focusedSector
                        dotA: root.dotAt(root.telemetry.driverA, root.cursorDistance, root.telemetry.trackOutline)
                        dotB: root.single ? null
                                          : root.dotAt(root.telemetry.driverB, root.cursorDistance,
                                                       root.telemetry.trackOutline)
                        lineColor: Theme.trackLine
                        dimColor: Theme.trackDim
                        focusColor: Theme.textPrimary
                        chipColor: Theme.hover
                        chipTextColor: Theme.textSecondary
                        backgroundColor: Theme.raised
                        colorA: Theme.driverA
                        colorB: Theme.driverB
                        Accessible.role: Accessible.Graphic
                        Accessible.name: "Circuit map"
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

    // ---- selector lists ---------------------------------------------------------------------------------------------

    function unavailableReason(code) {
        const found = telemetry.unavailableDrivers.find(entry => entry.code === code)
        return found ? found.reason : ""
    }

    function driverRows(forB) {
        const names = telemetry.driverNames
        const other = forB ? telemetry.driverA : telemetry.driverB
        const current = forB ? telemetry.driverB : telemetry.driverA
        const rows = telemetry.drivers.map(code => {
            const reason = unavailableReason(code)
                           || (code === other ? (forB ? "is Driver A" : "is Driver B") : "")
            return { code: code, name: names[code] ?? "", text: code + " " + (names[code] ?? ""),
                     enabled: reason.length === 0, reason: reason, selected: code === current }
        })
        if (!forB)
            return rows
        return [{ code: "", name: "", text: "None: show Driver A only", always: true, enabled: true, reason: "",
                  selected: telemetry.solo, none: true },
                { separator: true, enabled: false, text: "" }].concat(rows)
    }

    // The driver lists grow past their box only to fit the longest "✓ CODE Name reason" row.
    FontMetrics { id: nameMetrics; font.pixelSize: Theme.fontBody }
    FontMetrics { id: reasonMetrics; font.pixelSize: Theme.fontSmall }
    readonly property real driverListWidth: {
        let name = 0
        let reason = 0
        for (const code of telemetry.drivers) {
            name = Math.max(name, nameMetrics.advanceWidth(telemetry.driverNames[code] ?? ""))
            reason = Math.max(reason, reasonMetrics.advanceWidth(unavailableReason(code) || "is Driver B"))
        }
        // check 8+12, code 8+34, name 8, reason 8 + 12, popup border and scroll bar 2+8
        return Math.ceil(20 + 42 + name + 8 + reason + 20 + 10)
    }

    component DriverRow: RowLayout {
        property var row: ({})
        property color accent

        spacing: Theme.space8

        Label {
            Layout.leftMargin: Theme.space8
            Layout.preferredWidth: 12
            text: parent.row.selected ? "✓" : ""
            color: parent.accent
            font.pixelSize: Theme.fontSecondary
        }
        Label {
            visible: !parent.row.none
            Layout.preferredWidth: 34
            text: parent.row.code ?? ""
            color: Theme.textPrimary
            font.pixelSize: Theme.fontBody
            font.weight: Theme.weightSemiBold
        }
        Label {
            Layout.fillWidth: true
            // The surname comes from the race's drivers.json as it stands: plain text, never markup.
            textFormat: Text.PlainText
            text: parent.row.none ? parent.row.text : parent.row.name ?? ""
            color: parent.row.none ? Theme.textPrimary : Theme.textSecondary
            font.pixelSize: Theme.fontBody
            elide: Text.ElideRight
        }
        Label {
            Layout.rightMargin: Theme.space12
            visible: text.length > 0
            text: parent.row.reason ?? ""
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSmall
        }
    }

    ListPopup {
        id: driverAPopup

        parent: driverAField
        y: driverAField.height + Theme.space4
        width: Math.max(driverAField.width, root.driverListWidth)
        rows: root.driverRows(false)
        delegate: DriverRow { accent: Theme.driverA }
        onPicked: row => {
            close()
            root.telemetry.select(row.code, root.telemetry.driverB, root.telemetry.lap)
        }
    }

    ListPopup {
        id: driverBPopup

        parent: driverBField
        y: driverBField.height + Theme.space4
        width: Math.max(driverBField.width, root.driverListWidth)
        rows: root.driverRows(true)
        delegate: DriverRow { accent: Theme.driverB }
        onPicked: row => {
            close()
            root.telemetry.select(root.telemetry.driverA, row.code, root.telemetry.lap)
        }
    }

    // S04: 330 px, Lap / Events / Δ. Each row renders from its own fields: a lap where B has no trace hides B only
    // on that row (mixed shape). The Δ column exists only when driver B is selected.
    ListPopup {
        id: lapPopup

        readonly property bool pair: !root.telemetry.solo

        parent: lapField
        y: lapField.height + Theme.space4
        width: Math.max(lapField.width, 330) // S04: room for Lap, Events and Δ
        rowHeight: 30
        visibleRows: 10
        rows: root.telemetry.lapRows.map(lapRow => ({ lap: lapRow.lap, events: lapRow.events, delta: lapRow.delta,
                                                      sign: lapRow.sign, warnings: lapRow.warnings,
                                                      text: String(lapRow.lap), enabled: true,
                                                      selected: lapRow.lap === root.telemetry.lap }))
        header: RowLayout {
            spacing: Theme.space8
            height: 26

            Label {
                Layout.leftMargin: Theme.space12
                Layout.preferredWidth: 36
                text: "Lap"
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
            }
            Label {
                Layout.fillWidth: true
                text: "Events"
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
            }
            Label {
                visible: lapPopup.pair
                Layout.rightMargin: Theme.space12
                Layout.preferredWidth: 72
                horizontalAlignment: Text.AlignRight
                text: "Δ " + root.telemetry.driverA + "−" + root.telemetry.driverB
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSmall
            }
        }
        delegate: LapRow {}
        onPicked: row => {
            close()
            root.telemetry.select(root.telemetry.driverA, root.telemetry.driverB, row.lap)
        }
    }

    component Tag: Rectangle {
        id: tag

        property alias text: tagText.text
        property color tint: Theme.textSecondary
        property bool chequered: false // FINISH: a small chequered mark before the text

        implicitWidth: tagRow.implicitWidth + 2 * Theme.space4
        implicitHeight: 18
        radius: 4
        color: Theme.withAlpha(tint, 0.12)

        Row {
            id: tagRow
            anchors.centerIn: parent
            spacing: 3

            Grid { // 3 x 3 chequered flag, 2 px squares
                visible: tag.chequered
                anchors.verticalCenter: parent.verticalCenter
                columns: 3

                Repeater {
                    model: 9
                    Rectangle {
                        required property int index
                        width: 2
                        height: 2
                        color: index % 2 === 0 ? tag.tint : "transparent"
                    }
                }
            }
            Label {
                id: tagText
                color: tag.tint
                font.pixelSize: 10
                font.weight: Theme.weightSemiBold
                font.features: { "tnum": 1 }
            }
        }
    }

    // One event chip's text and colour: race-wide events by kind, pit events in their driver's colour.
    readonly property var eventLabels: ({ Start: "START", Finish: "FINISH", Rain: "RAIN", PitIn: "PIT IN",
                                          PitOut: "PIT OUT" })
    function eventText(event) {
        const label = eventLabels[event.kind] ?? event.kind
        return event.driver === null || event.driver === undefined ? label : event.driver + " " + label
    }
    function eventTint(event) {
        if (event.driver !== null && event.driver !== undefined)
            return event.driver === telemetry.driverA ? Theme.driverA : Theme.driverB
        return event.kind === "Start" ? Theme.eventStart : event.kind === "Rain" ? Theme.eventRain
             : event.kind === "Finish" ? Theme.eventFinish : Theme.textSecondary
    }

    component LapRow: RowLayout {
        id: lapRow

        property var row: ({})
        readonly property var events: row.events ?? []
        readonly property int maxChips: 2 // then one "+N" chip; the tooltip lists them all

        spacing: Theme.space8

        Label {
            Layout.leftMargin: Theme.space12
            Layout.preferredWidth: 36
            text: lapRow.row.lap ?? ""
            color: Theme.textPrimary
            font.pixelSize: Theme.fontBody
            font.weight: lapRow.row.selected ? Theme.weightBold : Theme.weightRegular
            font.features: { "tnum": 1 }
        }
        Row { // one line of chips, vertically centred in the fixed-height row
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: Theme.space4
            clip: true

            Repeater {
                model: lapRow.events.slice(0, lapRow.maxChips)

                Tag {
                    required property var modelData
                    text: root.eventText(modelData)
                    tint: root.eventTint(modelData)
                    chequered: modelData.kind === "Finish"
                }
            }
            Tag {
                visible: lapRow.events.length > lapRow.maxChips
                text: "+" + (lapRow.events.length - lapRow.maxChips)
            }
            Tag {
                visible: (lapRow.row.warnings ?? 0) > 0
                text: "⚠ " + lapRow.row.warnings
                tint: Theme.warning
            }

            HoverHandler { id: eventsHover }
            ToolTip.visible: eventsHover.hovered && lapRow.events.length > lapRow.maxChips
            ToolTip.delay: 300
            ToolTip.text: lapRow.events.map(event => root.eventText(event)).join("\n")
        }
        ValueText {
            visible: lapPopup.pair
            Layout.rightMargin: Theme.space12
            Layout.preferredWidth: 72
            horizontalAlignment: Text.AlignRight
            value: lapRow.row.delta
            valueColor: lapRow.row.sign < 0 ? Theme.deltaGain : lapRow.row.sign > 0 ? Theme.deltaLoss : Theme.textPrimary
        }
    }
}
