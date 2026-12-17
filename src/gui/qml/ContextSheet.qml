pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// "What the model sees" (STATES S12): the budget meter, the context sections as collapsible groups with counts, and
// the exact text behind "Show raw text". Esc closes it before the drawer (STATES §3).
Popup {
    id: root

    required property ChatBridge chat

    property bool showRaw: false

    // The exact context text: each section's lines, sections separated by an empty line (assistant render()).
    readonly property string rawText: chat.contextSections.map(section => section.lines.join("\n") + "\n").join("\n")

    // The bridge's byte counts are numbers, or an empty QVariant while unknown, which QML reads as undefined (not
    // null): without a loaded model the budget is unknown.
    readonly property bool bytesKnown: typeof chat.contextBytes === "number"
    readonly property bool budgetKnown: typeof chat.contextBudgetBytes === "number" && chat.contextBudgetBytes > 0

    function kilobytes(bytes) {
        return (bytes / 1024).toFixed(1)
    }

    padding: 0
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape
    onClosed: showRaw = false

    background: Rectangle {
        radius: Theme.radiusBubble
        color: Theme.panel
        border.width: 1
        border.color: Theme.divider
    }

    Clipboard { id: clipboard }

    contentItem: ColumnLayout {
        spacing: 0

        // ---- header: title, copy, close --------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.space16
            Layout.bottomMargin: Theme.space8
            spacing: Theme.space8

            Label {
                Layout.fillWidth: true
                text: "What the model sees"
                color: Theme.textPrimary
                font.pixelSize: Theme.fontBody + 1
                font.weight: Theme.weightSemiBold
            }
            TextButton {
                text: "Copy"
                onClicked: clipboard.copy(root.rawText)
            }
            TextButton {
                text: "✕"
                Accessible.name: "Close"
                onClicked: root.close()
            }
        }

        // ---- budget meter: the fixed part of every prompt against what the model's context allows ------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16
            Layout.bottomMargin: Theme.space12
            spacing: Theme.space12

            Rectangle {
                id: meter

                readonly property bool known: root.bytesKnown && root.budgetKnown

                Layout.fillWidth: true
                Layout.preferredHeight: 4
                radius: 2
                color: Theme.raised

                Rectangle {
                    visible: meter.known
                    height: parent.height
                    radius: 2
                    width: meter.known ? parent.width * Math.min(1, root.chat.contextBytes / root.chat.contextBudgetBytes)
                                       : 0
                    color: Theme.textSecondary
                }
            }
            Label {
                text: !root.bytesKnown ? "—"
                      : !root.budgetKnown ? root.kilobytes(root.chat.contextBytes) + " KB"
                      : root.kilobytes(root.chat.contextBytes) + " of " + root.kilobytes(root.chat.contextBudgetBytes)
                        + " KB"
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSecondary
                font.features: { "tnum": 1 }
                ToolTip.visible: meterHover.hovered
                ToolTip.delay: 500
                ToolTip.text: !root.budgetKnown
                              ? "Bytes sent with every question. The budget is unknown until a model is loaded."
                              : "Bytes sent with every question, of what the model's context leaves after the answer."

                HoverHandler { id: meterHover }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // ---- groups, or the raw text ----------------------------------------------------------
        ScrollView {
            id: body

            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            ColumnLayout {
                width: body.availableWidth
                spacing: 0

                TextEdit {
                    Layout.fillWidth: true
                    Layout.margins: Theme.space16
                    visible: root.showRaw
                    text: root.rawText
                    textFormat: TextEdit.PlainText
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    color: Theme.textPrimary
                    selectionColor: Theme.hover
                    font.pixelSize: Theme.fontSecondary
                    font.features: { "tnum": 1 }
                }

                Repeater {
                    model: root.showRaw ? [] : root.chat.contextSections

                    delegate: ColumnLayout {
                        id: group

                        required property var modelData
                        required property int index
                        // The first line repeats the title in capitals; the rest are the values.
                        readonly property var values: modelData.lines.length > 1
                                                      && modelData.lines[0] === modelData.lines[0].toUpperCase()
                                                      ? modelData.lines.slice(1) : modelData.lines
                        property bool expanded: false

                        Layout.fillWidth: true
                        spacing: 0

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 1
                            visible: group.index > 0
                            color: Theme.divider
                        }

                        AbstractButton {
                            id: head

                            Layout.fillWidth: true
                            implicitHeight: 34
                            hoverEnabled: true
                            Accessible.role: Accessible.Button
                            Accessible.name: group.modelData.title + ", " + group.values.length
                                             + (group.values.length === 1 ? " line" : " lines")
                                             + (group.expanded ? ", expanded" : ", collapsed")
                            onClicked: group.expanded = !group.expanded

                            background: Rectangle { color: head.hovered ? Theme.hover : "transparent" }
                            contentItem: RowLayout {
                                spacing: Theme.space8

                                Label {
                                    Layout.leftMargin: Theme.space16
                                    Layout.fillWidth: true
                                    text: group.modelData.title + " · " + group.values.length
                                          + (group.values.length === 1 ? " line" : " lines")
                                    elide: Text.ElideRight
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSection
                                    font.weight: Theme.weightBold
                                    font.capitalization: Font.AllUppercase
                                    font.letterSpacing: Theme.fontSection * 0.08
                                }
                                Label {
                                    Layout.rightMargin: Theme.space16
                                    text: group.expanded ? "⌃" : "⌄"
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontBody
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: Theme.space16
                            Layout.rightMargin: Theme.space16
                            Layout.bottomMargin: Theme.space8
                            visible: group.expanded
                            text: group.values.join("\n")
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSecondary
                            font.features: { "tnum": 1 }
                            lineHeight: 1.3
                        }
                    }
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }

        // ---- footer -----------------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.space12
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16

            Label {
                Layout.fillWidth: true
                text: "Sent with every question. Answers use only this lap's data."
                wrapMode: Text.Wrap
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSecondary
            }
            LinkButton {
                text: root.showRaw ? "Show groups" : "Show raw text"
                underline: true
                onClicked: root.showRaw = !root.showRaw
            }
        }
    }
}
