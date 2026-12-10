import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

ApplicationWindow {
    id: window

    width: 1280
    height: 800
    minimumWidth: 1024
    minimumHeight: 640
    visible: true
    title: qsTr("F1Pulse")
    color: Theme.window

    Material.theme: Material.Dark
    Material.accent: Theme.driverA
}
