// SPDX-License-Identifier: GPL-2.0
// A40 Sensors: live view of the accelerometer, gyroscope, magnetometer,
// light and proximity sensors, served by a40-sensord (127.0.0.1:8643).
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    visible: true
    width: 540
    height: 1170
    title: "Sensors"
    color: "#101418"

    readonly property string api: "http://127.0.0.1:8643/sensors"
    property var s: ({})
    property string error: ""
    property int nearThreshold: 40

    // hard-iron calibration of the magnetometer: centre of the min/max box
    property var magMin: [1e9, 1e9, 1e9]
    property var magMax: [-1e9, -1e9, -1e9]
    property int magSamples: 0

    function fmt(v, d) { return v === undefined || v === null ? "–" : Number(v).toFixed(d) }

    function poll() {
        var x = new XMLHttpRequest()
        x.onreadystatechange = function() {
            if (x.readyState !== XMLHttpRequest.DONE) return
            if (x.status === 200) {
                try { s = JSON.parse(x.responseText); error = "" } catch (e) { error = "bad reply" }
                if (s.mag) {
                    var v = [s.mag.x, s.mag.y, s.mag.z], mn = magMin.slice(), mx = magMax.slice()
                    for (var i = 0; i < 3; i++) { mn[i] = Math.min(mn[i], v[i]); mx[i] = Math.max(mx[i], v[i]) }
                    magMin = mn; magMax = mx; magSamples++
                }
                timer.interval = 120
            } else {
                error = "Sensor service not answering (a40-sensord)"
                timer.interval = 1000
            }
            timer.start()
        }
        x.open("GET", api)
        x.send()
    }
    Timer { id: timer; interval: 120; onTriggered: win.poll() }
    Component.onCompleted: poll()

    // derived values
    readonly property real ax: s.accel ? s.accel.x : 0
    readonly property real ay: s.accel ? s.accel.y : 0
    readonly property real az: s.accel ? s.accel.z : 0
    readonly property real g: Math.sqrt(ax * ax + ay * ay + az * az)
    readonly property real roll: Math.atan2(ay, az) * 180 / Math.PI
    readonly property real pitch: Math.atan2(-ax, Math.sqrt(ay * ay + az * az)) * 180 / Math.PI
    readonly property bool magCalibrated: magSamples > 20 &&
        (magMax[0] - magMin[0]) > 40 && (magMax[1] - magMin[1]) > 40
    readonly property var magOffset: magCalibrated ?
        [(magMax[0] + magMin[0]) / 2, (magMax[1] + magMin[1]) / 2, (magMax[2] + magMin[2]) / 2] : [0, 0, 0]
    readonly property real mx: s.mag ? s.mag.x - magOffset[0] : 0
    readonly property real my: s.mag ? s.mag.y - magOffset[1] : 0
    readonly property real mz: s.mag ? s.mag.z - magOffset[2] : 0
    // phone frame (x right, y top): top edge to north = 0 deg, to east = 90 deg
    readonly property real heading: (Math.atan2(-mx, my) * 180 / Math.PI + 360) % 360
    readonly property bool near: s.proximity !== undefined && s.proximity > nearThreshold

    component Card: Rectangle {
        default property alias content: inner.data
        property string heading
        Layout.fillWidth: true
        implicitHeight: inner.implicitHeight + 56
        radius: 18
        color: "#1b2229"
        border.color: "#2a333c"
        Label {
            x: 18; y: 12
            text: parent.heading
            color: "#8fa3b5"
            font.pixelSize: 15
            font.bold: true
            font.capitalization: Font.AllUppercase
        }
        ColumnLayout {
            id: inner
            x: 18; y: 40
            width: parent.width - 36
            spacing: 8
        }
    }

    component Bar: RowLayout {
        property string name
        property real value
        property real maxValue: 1
        property string text
        property color tint: "#4fc3f7"
        spacing: 10
        Label { text: name; color: "#cfd8dc"; font.pixelSize: 16; Layout.preferredWidth: 34 }
        Rectangle {
            Layout.fillWidth: true
            height: 14; radius: 7; color: "#263038"
            Rectangle {   // centred bar for signed values
                readonly property real f: Math.max(-1, Math.min(1, value / maxValue))
                x: parent.width / 2 + Math.min(0, f) * parent.width / 2
                width: Math.abs(f) * parent.width / 2
                height: parent.height; radius: 7; color: tint
            }
            Rectangle { x: parent.width / 2 - 1; width: 2; height: parent.height; color: "#56636e" }
        }
        Label { text: parent.text; color: "white"; font.pixelSize: 16; font.family: "monospace"; Layout.preferredWidth: 110; horizontalAlignment: Text.AlignRight }
    }

    Flickable {
        anchors.fill: parent
        contentHeight: col.implicitHeight + 40
        clip: true

        ColumnLayout {
            id: col
            x: 16; y: 16
            width: parent.width - 32
            spacing: 14

            Label {
                text: "Sensors"
                color: "white"
                font.pixelSize: 30
                font.bold: true
            }
            Label {
                visible: win.error !== ""
                text: win.error
                color: "#ff8a80"
                font.pixelSize: 16
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            // ---------------------------------------------------------- level
            Card {
                heading: "Accelerometer · level"
                RowLayout {
                    spacing: 18
                    Rectangle {
                        id: level
                        width: 160; height: 160; radius: 80
                        color: "#0f1519"; border.color: "#3b4a55"; border.width: 2
                        Rectangle { anchors.centerIn: parent; width: 40; height: 40; radius: 20; color: "transparent"; border.color: "#56636e"; border.width: 2 }
                        Rectangle { anchors.centerIn: parent; width: parent.width; height: 1; color: "#2f3a43" }
                        Rectangle { anchors.centerIn: parent; height: parent.height; width: 1; color: "#2f3a43" }
                        Rectangle {
                            width: 30; height: 30; radius: 15
                            readonly property real k: (level.width / 2 - 15) / 9.81
                            // the bubble floats to the high side: right edge up -> ax > 0
                            x: level.width / 2 - 15 + Math.max(-1, Math.min(1, win.ax / 9.81)) * (level.width / 2 - 15)
                            y: level.height / 2 - 15 + Math.max(-1, Math.min(1, -win.ay / 9.81)) * (level.height / 2 - 15)
                            color: Math.abs(win.ax) < 0.3 && Math.abs(win.ay) < 0.3 ? "#69f0ae" : "#ffd54f"
                            Behavior on x { NumberAnimation { duration: 110 } }
                            Behavior on y { NumberAnimation { duration: 110 } }
                        }
                    }
                    ColumnLayout {
                        spacing: 4
                        Label { text: "X  " + fmt(win.ax, 2) + " m/s²"; color: "white"; font.pixelSize: 17; font.family: "monospace" }
                        Label { text: "Y  " + fmt(win.ay, 2) + " m/s²"; color: "white"; font.pixelSize: 17; font.family: "monospace" }
                        Label { text: "Z  " + fmt(win.az, 2) + " m/s²"; color: "white"; font.pixelSize: 17; font.family: "monospace" }
                        Label { text: "|g| " + fmt(win.g, 2); color: "#8fa3b5"; font.pixelSize: 15; font.family: "monospace" }
                        Label { text: "pitch " + fmt(win.pitch, 0) + "°  roll " + fmt(win.roll, 0) + "°"; color: "#8fa3b5"; font.pixelSize: 15 }
                    }
                }
            }

            // ---------------------------------------------------------- gyro
            Card {
                heading: "Gyroscope · °/s"
                Bar { name: "X"; value: s.gyro ? s.gyro.x * 57.3 : 0; maxValue: 360; text: fmt(s.gyro ? s.gyro.x * 57.3 : null, 1); tint: "#ef5350" }
                Bar { name: "Y"; value: s.gyro ? s.gyro.y * 57.3 : 0; maxValue: 360; text: fmt(s.gyro ? s.gyro.y * 57.3 : null, 1); tint: "#66bb6a" }
                Bar { name: "Z"; value: s.gyro ? s.gyro.z * 57.3 : 0; maxValue: 360; text: fmt(s.gyro ? s.gyro.z * 57.3 : null, 1); tint: "#42a5f5" }
            }

            // ---------------------------------------------------------- compass
            Card {
                heading: "Magnetometer · compass"
                RowLayout {
                    spacing: 18
                    Item {
                        width: 160; height: 160
                        Rectangle { anchors.fill: parent; radius: 80; color: "#0f1519"; border.color: "#3b4a55"; border.width: 2 }
                        Repeater {
                            model: ["N", "E", "S", "W"]
                            Label {
                                text: modelData
                                color: index === 0 ? "#ff8a80" : "#8fa3b5"
                                font.pixelSize: 16; font.bold: true
                                x: 80 - width / 2 + 62 * Math.sin(index * Math.PI / 2)
                                y: 80 - height / 2 - 62 * Math.cos(index * Math.PI / 2)
                            }
                        }
                        Item {   // needle points to magnetic north
                            anchors.fill: parent
                            rotation: -win.heading
                            Behavior on rotation { RotationAnimation { duration: 150; direction: RotationAnimation.Shortest } }
                            Rectangle { x: 76; y: 26; width: 8; height: 54; radius: 4; color: "#ff5252" }
                            Rectangle { x: 76; y: 80; width: 8; height: 54; radius: 4; color: "#cfd8dc" }
                        }
                        Rectangle { anchors.centerIn: parent; width: 14; height: 14; radius: 7; color: "#263038"; border.color: "white" }
                    }
                    ColumnLayout {
                        spacing: 4
                        Label { text: fmt(win.heading, 0) + "°"; color: "white"; font.pixelSize: 30; font.bold: true }
                        Label { text: "X " + fmt(win.mx, 1) + "  Y " + fmt(win.my, 1) + "  Z " + fmt(win.mz, 1) + " µT"; color: "#cfd8dc"; font.pixelSize: 14; font.family: "monospace" }
                        Label { text: "field " + fmt(Math.sqrt(win.mx * win.mx + win.my * win.my + win.mz * win.mz), 0) + " µT"; color: "#8fa3b5"; font.pixelSize: 14 }
                        Label {
                            text: win.magCalibrated ? "calibrated (hard iron)" : "move the phone in a figure 8 to calibrate"
                            color: win.magCalibrated ? "#69f0ae" : "#ffd54f"
                            font.pixelSize: 14; wrapMode: Text.Wrap; Layout.preferredWidth: 200
                        }
                        Button {
                            text: "Reset calibration"
                            onClicked: { win.magMin = [1e9, 1e9, 1e9]; win.magMax = [-1e9, -1e9, -1e9]; win.magSamples = 0 }
                        }
                    }
                }
            }

            // ---------------------------------------------------------- light
            Card {
                heading: "Light · TCS3701 (raw counts)"
                RowLayout {
                    spacing: 12
                    Label { text: "☀"; font.pixelSize: 30; color: "#ffd54f" }
                    Rectangle {
                        Layout.fillWidth: true
                        height: 22; radius: 11; color: "#263038"
                        Rectangle {
                            readonly property real lvl: s.light ? Math.log(1 + s.light.level) / Math.log(65536) : 0
                            width: parent.width * Math.min(1, lvl)
                            height: parent.height; radius: 11
                            color: "#ffd54f"
                            Behavior on width { NumberAnimation { duration: 150 } }
                        }
                    }
                    Label { text: s.light ? s.light.level : "–"; color: "white"; font.pixelSize: 17; font.family: "monospace"; Layout.preferredWidth: 70; horizontalAlignment: Text.AlignRight }
                }
                RowLayout {
                    spacing: 6
                    Repeater {
                        model: s.light ? s.light.channels : []
                        ColumnLayout {
                            spacing: 2
                            Rectangle {
                                width: 54; height: 60; color: "#263038"; radius: 6
                                Rectangle {
                                    anchors.bottom: parent.bottom
                                    width: parent.width; radius: 6
                                    height: parent.height * Math.min(1, Math.log(1 + modelData) / Math.log(65536))
                                    color: ["#b0bec5", "#ef5350", "#66bb6a", "#42a5f5", "#ab47bc", "#ffd54f"][index]
                                }
                            }
                            Label { text: modelData; color: "#cfd8dc"; font.pixelSize: 12; Layout.alignment: Qt.AlignHCenter }
                        }
                    }
                }
            }

            // ---------------------------------------------------------- proximity
            Card {
                heading: "Proximity · STK3031"
                RowLayout {
                    spacing: 16
                    Rectangle {
                        width: 56; height: 56; radius: 28
                        color: win.near ? "#ff5252" : "#2e7d32"
                        Behavior on color { ColorAnimation { duration: 120 } }
                    }
                    ColumnLayout {
                        Label { text: win.near ? "Near" : "Far"; color: "white"; font.pixelSize: 26; font.bold: true }
                        Label { text: "raw " + (s.proximity !== undefined ? s.proximity : "–") + " (cover the top of the screen)"; color: "#8fa3b5"; font.pixelSize: 14 }
                    }
                }
            }
        }
    }
}
