import QtQuick
import QtQuick.Controls

// TIMING, GAP, TELEMETRY SUMMARY, CIRCUIT: 12/700, all caps, 0.08 em letter spacing (UI-SPEC §1.2).
Label {
    color: Theme.textSecondary
    font.pixelSize: Theme.fontSection
    font.weight: Theme.weightBold
    font.capitalization: Font.AllUppercase
    font.letterSpacing: Theme.sectionLetterSpacing
    Accessible.role: Accessible.Heading
}
