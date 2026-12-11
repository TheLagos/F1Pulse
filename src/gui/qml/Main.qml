import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: window

    required property ChatBridge chat // set by main.cpp
    required property TelemetryController telemetry // set by main.cpp

    width: 1280
    height: 800
    minimumWidth: 1024
    minimumHeight: 640
    visible: true
    title: qsTr("F1Pulse")
    color: Theme.window

    Material.theme: Material.Dark
    Material.accent: Theme.driverA

    RowLayout {
        anchors.fill: parent
        spacing: 0

        LeftPanel {
            Layout.preferredWidth: 280
            Layout.fillHeight: true
            telemetry: window.telemetry
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.fillHeight: true
            color: Theme.divider
        }

        ChartsPanel {
            Layout.fillWidth: true
            Layout.fillHeight: true
            telemetry: window.telemetry
        }
    }
}
