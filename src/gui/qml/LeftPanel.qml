import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Chat toggle, selectors, per-driver timing cards with gaps, telemetry summary and data warnings (TASK-007 §4.2).
// Every value is a string formatted by TelemetryController; nothing is computed here.
Rectangle {
    id: root

    required property TelemetryController telemetry
    property bool chatOpen // shown on the chat toggle; the window owns the state
    signal chatToggled()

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
        property color accent // border colour while focused or open
        signal picked(var value)

        Layout.fillWidth: true
        implicitHeight: 36
        topInset: 0
        bottomInset: 0
        enabled: root.raceLoaded
        currentIndex: model ? model.indexOf(selected) : -1
        font.pixelSize: 13
        font.features: { "tnum": 1 }
        background: Rectangle {
            radius: 4
            color: "transparent"
            readonly property bool active: selector.activeFocus || selector.popup.visible
            border.width: active ? 2 : 1
            border.color: active ? selector.accent : Theme.textSecondary
            opacity: selector.enabled ? 1.0 : 0.5
        }
        onActivated: index => {
            const value = model[index]
            // Activation assigns currentIndex; restore the binding so the controller stays the source of truth.
            currentIndex = Qt.binding(() => model ? model.indexOf(selected) : -1)
            picked(value)
        }
    }

    // One sector time: label and value; only the word "unavailable" is ever scaled down, never elided.
    component SectorTime: RowLayout {
        id: sectorTime

        property string label
        property string value
        property bool faster

        Layout.fillWidth: true
        Layout.preferredWidth: 1 // equal thirds
        spacing: 4

        Label {
            text: sectorTime.label
            color: Theme.textSecondary
            font.pixelSize: 11
        }
        Label {
            Layout.fillWidth: true
            text: sectorTime.value
            color: Theme.textPrimary
            font.pixelSize: 13
            font.bold: sectorTime.faster
            font.features: { "tnum": 1 }
            fontSizeMode: Text.HorizontalFit
            minimumPixelSize: 10
        }
    }

    // One driver's recorded lap and sector times; the faster time of each pair is bold.
    component DriverCard: Rectangle {
        id: card

        property string code
        property color accent
        property bool isA // picks the a/b value; A is faster when sign < 0, B when sign > 0
        property var rows: [] // timingRows: Lap, S1, S2, S3

        function value(row) { return row ? (card.isA ? row.a : row.b) : "" }
        function faster(row) { return row ? row.sign === (card.isA ? -1 : 1) : false }

        Layout.fillWidth: true
        implicitHeight: cardContent.implicitHeight + 12
        radius: 6
        color: Theme.userBubble

        ColumnLayout {
            id: cardContent
            anchors.fill: parent
            anchors.margins: 6
            spacing: 2

            Label {
                text: card.code
                color: card.accent
                font.pixelSize: 12
                font.bold: true
            }

            Label {
                text: card.value(card.rows[0])
                color: Theme.textPrimary
                font.pixelSize: 18
                font.bold: card.faster(card.rows[0])
                font.features: { "tnum": 1 }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                SectorTime { label: qsTr("S1"); value: card.value(card.rows[1]); faster: card.faster(card.rows[1]) }
                SectorTime { label: qsTr("S2"); value: card.value(card.rows[2]); faster: card.faster(card.rows[2]) }
                SectorTime { label: qsTr("S3"); value: card.value(card.rows[3]); faster: card.faster(card.rows[3]) }
            }
        }
    }

    // One gap entry: "<faster driver> 0.300" in that driver's colour, "=" when equal, grey when unavailable.
    component GapCell: RowLayout {
        id: gapCell

        property var row // one timingRows entry
        property string codeA
        property string codeB
        readonly property int sign: row ? row.sign : 0
        readonly property string gap: row ? row.gap : ""

        Layout.fillWidth: true
        Layout.preferredWidth: 1 // equal halves
        spacing: 6

        Label {
            Layout.preferredWidth: 26
            text: gapCell.row ? gapCell.row.label : ""
            color: Theme.textSecondary
            font.pixelSize: 12
        }
        Label {
            text: gapCell.sign < 0 ? gapCell.codeA + " " + gapCell.gap
                : gapCell.sign > 0 ? gapCell.codeB + " " + gapCell.gap
                : gapCell.gap
            color: gapCell.sign < 0 ? Theme.driverA
                 : gapCell.sign > 0 ? Theme.driverB
                 : gapCell.gap === "=" ? Theme.textPrimary : Theme.textSecondary
            font.pixelSize: 13
            font.features: { "tnum": 1 }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        anchors.topMargin: 12
        spacing: 8

        // ---- header: panel toggles (room for a settings button beside the chat toggle) -------
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Button {
                id: chatToggle

                flat: true
                topInset: 0
                bottomInset: 0
                implicitHeight: 40
                topPadding: 8
                bottomPadding: 8
                leftPadding: 8
                rightPadding: 14
                text: qsTr("Chat")
                font.pixelSize: 15
                highlighted: root.chatOpen
                onClicked: root.chatToggled()

                // Own content instead of icon.*: the icon is decoded at its displayed size (sourceSize is in
                // logical pixels; Qt multiplies by the device pixel ratio) and stays sharp at any scaling.
                contentItem: RowLayout {
                    spacing: 8

                    Image {
                        Layout.preferredWidth: 24
                        Layout.preferredHeight: 24
                        source: "assets/chat_white_128.png"
                        sourceSize: Qt.size(24, 24)
                        fillMode: Image.PreserveAspectFit
                        smooth: true
                        mipmap: true
                    }

                    Label {
                        text: chatToggle.text
                        font: chatToggle.font
                        color: chatToggle.highlighted ? chatToggle.Material.accentColor : chatToggle.Material.foreground
                    }
                }
            }

            Item { Layout.fillWidth: true }
        }

        // ---- selectors -----------------------------------------------------------------
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 10
            rowSpacing: 4

            Label { text: qsTr("Driver A"); color: Theme.driverA; font.pixelSize: 13 }
            Selector {
                model: root.telemetry.drivers
                selected: root.telemetry.driverA
                accent: Theme.driverA
                onPicked: value => root.telemetry.select(value, root.telemetry.driverB, root.telemetry.lap)
            }

            Label { text: qsTr("Driver B"); color: Theme.driverB; font.pixelSize: 13 }
            Selector {
                model: root.telemetry.drivers
                selected: root.telemetry.driverB
                accent: Theme.driverB
                onPicked: value => root.telemetry.select(root.telemetry.driverA, value, root.telemetry.lap)
            }

            Label { text: qsTr("Lap"); color: Theme.textPrimary; font.pixelSize: 13 }
            Selector {
                model: root.telemetry.laps
                selected: root.telemetry.lap
                accent: Theme.textPrimary
                displayText: root.telemetry.lap > 0 ? qsTr("Lap %1").arg(root.telemetry.lap) : ""
                onPicked: value => root.telemetry.select(root.telemetry.driverA, root.telemetry.driverB, value)
            }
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

            DriverCard {
                code: root.telemetry.driverA
                accent: Theme.driverA
                isA: true
                rows: root.telemetry.timingRows
            }
            DriverCard {
                code: root.telemetry.driverB
                accent: Theme.driverB
                isA: false
                rows: root.telemetry.timingRows
            }
        }

        // ---- gap: the faster driver and the size of the difference, per lap and sector ----------
        ColumnLayout {
            Layout.fillWidth: true
            visible: root.hasView
            spacing: 4

            SectionTitle { text: qsTr("Gap") }

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 10
                rowSpacing: 2

                GapCell { row: root.telemetry.timingRows[0]; codeA: root.telemetry.driverA; codeB: root.telemetry.driverB }
                GapCell { row: root.telemetry.timingRows[1]; codeA: root.telemetry.driverA; codeB: root.telemetry.driverB }
                GapCell { row: root.telemetry.timingRows[2]; codeA: root.telemetry.driverA; codeB: root.telemetry.driverB }
                GapCell { row: root.telemetry.timingRows[3]; codeA: root.telemetry.driverA; codeB: root.telemetry.driverB }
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

        // ---- decorative track outline: only the space left over, hidden below 140 px -----------
        Item {
            id: trackSlot
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.preferredHeight: 0

            Image {
                anchors.fill: parent
                visible: trackSlot.height >= 140
                source: "assets/track_silverstone_light.png"
                // Decoded at the displayed size (aspect ratio kept); reloads only when the slot changes size.
                sourceSize: Qt.size(Math.round(width), Math.round(height))
                fillMode: Image.PreserveAspectFit
                opacity: 0.3
                smooth: true
                mipmap: true
            }
        }

        // ---- race name, pinned to the bottom; the data revision is in the tooltip ---------------
        Label {
            Layout.fillWidth: true
            text: root.telemetry.raceTitle
            color: Theme.textSecondary
            font.pixelSize: 12
            elide: Text.ElideRight

            HoverHandler { id: raceHover }
            ToolTip.visible: raceHover.hovered
            ToolTip.text: root.telemetry.sourceLine
        }
    }
}
