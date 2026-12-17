pragma Singleton

import QtQuick

// The only place that defines colours, type and sizes (UI-SPEC §1, STATES S07). Everything else refers to Theme.*.
QtObject {
    // ---- colour ------------------------------------------------------------------------------
    readonly property color window: "#0F1115"        // window and chart background
    readonly property color panel: "#161920"         // left panel, drawer
    readonly property color raised: "#1E232D"        // blocks, inputs, user bubbles, active icon button, lane track
    readonly property color hover: "#232935"         // hover on buttons and list rows, popups
    readonly property color divider: "#252A34"       // 1 px lines, row separators, selector borders
    readonly property color grid: "#1E232D"          // chart grid lines
    readonly property color textPrimary: "#E6EDF3"
    readonly property color textSecondary: "#8B949E" // section labels, axis text, hints, missing values
    readonly property color driverA: "#00D2BE"       // driver A only
    readonly property color driverB: "#FF6B4A"       // driver B only
    readonly property color deltaGain: "#3FB950"     // A faster; model ready
    readonly property color deltaLoss: "#F85149"     // A slower; errors
    readonly property color brand: "#E10600"         // 2 px active bar under an icon button; nowhere else
    readonly property color warning: "#D29922"       // data warnings, model loading
    readonly property color trackLine: "#C9D1D9"     // circuit outline (STATES S07)
    readonly property color trackDim: "#3A404B"      // circuit sectors outside the focused one (STATES S07)
    // Lap-list event chips: race-wide events only. Pit chips use the driver colour.
    readonly property color eventStart: "#A3E635"    // START: lime, apart from deltaGain's green
    readonly property color eventRain: "#3B82F6"     // RAIN: blue, apart from driverA's teal
    readonly property color eventFinish: "#F5F7FA"   // FINISH: neutral white with a chequered mark; never red

    readonly property color cursor: withAlpha(textPrimary, 0.40)      // chart cursor line
    readonly property color focusDim: withAlpha(window, 0.60)        // chart area outside the focused sector
    readonly property color scrollThumb: withAlpha(textSecondary, 0.45)
    readonly property color warningFill: withAlpha(warning, 0.10)    // warning badge and gap band fill
    readonly property color warningOutline: withAlpha(warning, 0.45) // warning badge and gap band outline
    readonly property color scrim: withAlpha(window, 0.70)           // closing and blocking states
    readonly property color errorFill: withAlpha(deltaLoss, 0.08)     // inline error cards in the chat
    readonly property color errorOutline: withAlpha(deltaLoss, 0.45)  // their outline

    readonly property real traceFillAlpha: 0.12 // area under the speed trace, in the driver colour
    readonly property real brakeBarAlpha: 0.85  // brake lane bars, in the driver colour
    readonly property real disabledOpacity: 0.40

    function withAlpha(base, alpha) {
        return Qt.rgba(base.r, base.g, base.b, alpha)
    }

    // ---- type (Inter, loaded by main.cpp) --------------------------------------------------------
    readonly property int fontTitle: 15     // top bar title, weight 600
    readonly property int fontLapTime: 20   // timing cards, 700 for the faster lap, else 500
    readonly property int fontBrand: 16     // "F1Pulse", weight 700
    readonly property int fontBody: 13      // table values, chat text, selectors
    readonly property string monoFamily: Qt.platform.os === "windows" ? "Consolas" : "monospace" // S19 detail block
    readonly property int fontSecondary: 12 // captions, chart titles (600), readouts
    readonly property int fontSection: 12  // section labels, weight 700, all caps
    readonly property int fontSmall: 11     // column heads, axis and lane labels
    readonly property real sectionLetterSpacing: fontSection * 0.08

    readonly property int weightRegular: Font.Normal  // 400
    readonly property int weightMedium: Font.Medium   // 500
    readonly property int weightSemiBold: Font.DemiBold // 600
    readonly property int weightBold: Font.Bold       // 700

    // ---- spacing, shape and layout -----------------------------------------------------------------
    readonly property int space4: 4
    readonly property int space6: 6
    readonly property int space8: 8
    readonly property int space12: 12
    readonly property int space16: 16
    readonly property int space20: 20
    readonly property int space24: 24

    readonly property int radiusBlock: 6   // blocks and inputs
    readonly property int radiusButton: 8  // icon buttons
    readonly property int radiusBubble: 10 // chat bubbles
    readonly property int radiusChip: 999  // chips and pills

    readonly property int windowWidth: 1280
    readonly property int windowHeight: 800
    readonly property int windowMinWidth: 1100
    readonly property int windowMinHeight: 680
    readonly property int leftPanelWidth: 280
    readonly property int topBarHeight: 52
    readonly property int drawerWidth: 380
    readonly property int iconButtonSize: 36
    readonly property int iconSize: 20
    readonly property int selectorHeight: 34
    readonly property int swapButtonWidth: 24 // the A ⇄ B swap beside the driver selectors
}
