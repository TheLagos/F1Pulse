pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A selector's list (STATES S03, S03B, S04): a filter line that takes the typing, an optional header, and a list
// that shows `visibleRows` rows and scrolls. ↑/↓ move over enabled rows, Enter picks, Esc closes.
// `rows` holds plain objects; each needs `enabled`, `text` (what the filter matches) and is drawn by `delegate`.
Popup {
    id: popup

    property var rows: []
    property Component delegate
    property Component header: null
    property int rowHeight: 32
    property int visibleRows: 8
    property int currentRow: -1 // the selected row, highlighted with a ✓ by the delegate
    signal picked(var row)

    property string filter
    readonly property var shown: rows.filter(row => row.separator || row.always
                                               || row.text.toLowerCase().indexOf(filter.toLowerCase()) >= 0)

    padding: 1
    topPadding: Theme.space4
    bottomPadding: Theme.space4
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

    function step(direction) {
        let index = list.currentIndex
        for (let i = 0; i < shown.length; ++i) {
            index = (index + direction + shown.length) % shown.length
            if (shown[index].enabled && !shown[index].separator) {
                list.currentIndex = index
                return
            }
        }
    }

    onAboutToShow: {
        filter = ""
        list.currentIndex = Math.max(0, shown.findIndex(row => row.selected))
        list.positionViewAtIndex(list.currentIndex, ListView.Contain)
        filterInput.forceActiveFocus()
    }

    background: Rectangle {
        radius: Theme.radiusBlock
        color: Theme.hover
        border.width: 1
        border.color: Theme.divider
    }

    contentItem: ColumnLayout {
        spacing: 0

        // Typing filters the list; the line is visible only once something was typed.
        TextField {
            id: filterInput

            Layout.fillWidth: true
            Layout.leftMargin: Theme.space8
            Layout.rightMargin: Theme.space8
            Layout.preferredHeight: text.length > 0 ? implicitHeight : 0
            opacity: text.length > 0 ? 1.0 : 0.0 // stays visible so it keeps the focus and takes the typing
            clip: true
            text: popup.filter
            onTextEdited: {
                popup.filter = text
                list.currentIndex = -1
                popup.step(1)
            }
            placeholderText: "Filter"
            font.pixelSize: Theme.fontSecondary
            color: Theme.textPrimary
            background: null
            Keys.onUpPressed: popup.step(-1)
            Keys.onDownPressed: popup.step(1)
            Keys.onReturnPressed: list.pickCurrent()
            Keys.onEnterPressed: list.pickCurrent()
        }

        Loader {
            Layout.fillWidth: true
            sourceComponent: popup.header
            active: popup.header !== null
            visible: active
        }

        ListView {
            id: list

            function pickCurrent() {
                const row = popup.shown[currentIndex]
                if (row && row.enabled && !row.separator)
                    popup.picked(row)
            }

            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(popup.shown.length, popup.visibleRows) * popup.rowHeight
            clip: true
            model: popup.shown
            boundsBehavior: Flickable.StopAtBounds
            highlightMoveDuration: 0
            ScrollBar.vertical: ScrollBar {
                id: bar
                policy: ScrollBar.AsNeeded
                contentItem: Rectangle {
                    implicitWidth: bar.hovered || bar.pressed ? 8 : 4
                    radius: 2
                    color: Theme.scrollThumb
                    opacity: bar.size < 1.0 ? 1.0 : 0.0
                }
            }

            delegate: ItemDelegate {
                id: item

                required property var modelData
                required property int index

                width: ListView.view.width
                height: modelData.separator === true ? 9 : popup.rowHeight
                enabled: modelData.enabled === true && modelData.separator !== true
                hoverEnabled: true
                padding: 0
                Accessible.name: modelData.text + (modelData.reason ? ", " + modelData.reason : "")
                background: Rectangle {
                    color: item.ListView.isCurrentItem || item.hovered ? Theme.raised : "transparent"
                    visible: !item.modelData.separator
                }
                contentItem: Item {
                    Rectangle { // separator between None and the drivers (S03B)
                        visible: item.modelData.separator === true
                        anchors.centerIn: parent
                        width: parent.width - 2 * Theme.space8
                        height: 1
                        color: Theme.divider
                    }
                    Loader { // the delegate's root declares `property var row`
                        id: rowLoader
                        anchors.fill: parent
                        active: !item.modelData.separator
                        sourceComponent: popup.delegate
                        opacity: item.modelData.enabled ? 1.0 : Theme.disabledOpacity
                        onLoaded: rowLoader.item.row = Qt.binding(() => item.modelData)
                    }
                }
                onClicked: popup.picked(modelData)
            }
        }
    }
}
