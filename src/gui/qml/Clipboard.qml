import QtQuick

// Copies plain text to the system clipboard through a hidden TextEdit; QML has no clipboard API of its own.
Item {
    function copy(text) {
        buffer.text = text
        buffer.selectAll()
        buffer.copy()
        buffer.text = ""
    }

    TextEdit {
        id: buffer

        visible: false
        textFormat: TextEdit.PlainText
    }
}
