import QtQuick
import QtQuick.Layouts

// A "charcoal" block in the left panel (UI-SPEC §3): raised fill, radius 6, content padded inside.
Rectangle {
    id: block

    property int padX: Theme.space12
    property int padY: 10
    default property alias content: column.data
    property alias spacing: column.spacing

    Layout.fillWidth: true
    implicitHeight: column.implicitHeight + 2 * padY
    radius: Theme.radiusBlock
    color: Theme.raised

    ColumnLayout {
        id: column
        x: block.padX
        y: block.padY
        width: block.width - 2 * block.padX
        spacing: 0
    }
}
