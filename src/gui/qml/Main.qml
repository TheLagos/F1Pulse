import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

ApplicationWindow {
    id: window

    required property QtObject chat // gui::ChatBridge, set by main.cpp
    required property QtObject telemetry // gui::TelemetryController, set by main.cpp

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
