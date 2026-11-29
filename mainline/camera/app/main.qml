// SPDX-License-Identifier: GPL-2.0
// A40 Camera: preview, shutter and camera switching on top of a40-camd.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    visible: true
    width: 540
    height: 1170
    title: "Camera"
    color: "black"

    readonly property string api: "http://127.0.0.1:8642"
    readonly property var cams: [
        { key: "wide", label: "0.5×" },
        { key: "rear", label: "1×" },
        { key: "front", label: "Selfie" }
    ]
    property string cam: "rear"
    property int frameSeq: 0
    property string lastPhoto: ""
    property string message: "Starting camera…"
    property bool busy: false

    function get(path, done) {
        var x = new XMLHttpRequest()
        x.onreadystatechange = function() {
            if (x.readyState !== XMLHttpRequest.DONE) return
            var r = null
            try { r = JSON.parse(x.responseText) } catch (e) {}
            done(x.status, r)
        }
        x.open("GET", api + path)
        x.send()
    }

    // Two images take turns: one is shown while the other loads the next frame.
    property int front: 0
    function nextFrame() {
        frameSeq++
        var img = front === 0 ? img1 : img0
        img.source = api + "/preview.jpg?cam=" + cam + "&n=" + frameSeq
    }
    function frameDone(img, idx) {
        if (img.status === Image.Ready) {
            front = idx
            message = ""
            retry.interval = 30
        } else if (img.status === Image.Error) {
            message = "Camera service not answering"
            retry.interval = 1000
        } else {
            return
        }
        retry.restart()
    }
    Timer { id: retry; interval: 30; onTriggered: win.nextFrame() }

    Component.onCompleted: nextFrame()
    onClosing: get("/stop", function() {})
    onCamChanged: message = "Switching…"

    Item {
        id: view
        anchors.fill: parent
        anchors.bottomMargin: bar.height

        Image {
            id: img0
            anchors.fill: parent
            fillMode: Image.PreserveAspectFit
            cache: false
            asynchronous: true
            visible: win.front === 0
            onStatusChanged: win.frameDone(img0, 0)
        }
        Image {
            id: img1
            anchors.fill: parent
            fillMode: Image.PreserveAspectFit
            cache: false
            asynchronous: true
            visible: win.front === 1
            onStatusChanged: win.frameDone(img1, 1)
        }
        Label {
            anchors.centerIn: parent
            text: win.message
            color: "white"
            font.pixelSize: 22
            visible: text !== ""
        }
        Rectangle {
            id: flash
            anchors.fill: parent
            color: "white"
            opacity: 0
            NumberAnimation on opacity { id: flashAnim; running: false; from: 0.8; to: 0; duration: 300 }
        }

        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 24
            spacing: 14
            Repeater {
                model: win.cams
                delegate: Rectangle {
                    width: 84; height: 44; radius: 22
                    color: win.cam === modelData.key ? "#e6ffffff" : "#66000000"
                    Label {
                        anchors.centerIn: parent
                        text: modelData.label
                        font.pixelSize: 18
                        font.bold: true
                        color: win.cam === modelData.key ? "black" : "white"
                    }
                    MouseArea { anchors.fill: parent; onClicked: win.cam = modelData.key }
                }
            }
        }
    }

    Rectangle {
        id: bar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 200
        color: "black"

        // last photo: opens in the image viewer
        Rectangle {
            anchors.verticalCenter: shutter.verticalCenter
            anchors.left: parent.left
            anchors.leftMargin: 40
            width: 72; height: 72; radius: 12
            color: "#222"
            clip: true
            border.color: "white"; border.width: 2
            Image {
                anchors.fill: parent
                anchors.margins: 2
                fillMode: Image.PreserveAspectCrop
                source: win.lastPhoto ? "file://" + win.lastPhoto : ""
                sourceSize.width: 144
                asynchronous: true
            }
            MouseArea {
                anchors.fill: parent
                onClicked: if (win.lastPhoto) Qt.openUrlExternally("file://" + win.lastPhoto)
            }
        }

        // shutter
        Rectangle {
            id: shutter
            anchors.centerIn: parent
            width: 96; height: 96; radius: 48
            color: "transparent"
            border.color: "white"; border.width: 6
            Rectangle {
                anchors.centerIn: parent
                width: win.busy ? 50 : 76; height: width; radius: width / 2
                color: win.busy ? "#bbbbbb" : "white"
                Behavior on width { NumberAnimation { duration: 120 } }
            }
            MouseArea {
                anchors.fill: parent
                enabled: !win.busy
                onClicked: {
                    win.busy = true
                    flashAnim.restart()
                    win.get("/shot?cam=" + win.cam, function(status, r) {
                        win.busy = false
                        if (status === 200 && r && r.file) {
                            win.lastPhoto = r.file
                        } else {
                            win.message = "Photo failed" + (r && r.error ? ": " + r.error : "")
                            msgClear.restart()
                        }
                    })
                }
            }
        }
        Timer { id: msgClear; interval: 3000; onTriggered: win.message = "" }

        // switch front/back
        Rectangle {
            anchors.verticalCenter: shutter.verticalCenter
            anchors.right: parent.right
            anchors.rightMargin: 40
            width: 72; height: 72; radius: 36
            color: "#33ffffff"
            Label {
                anchors.centerIn: parent
                text: "⟲"
                font.pixelSize: 40
                color: "white"
            }
            MouseArea {
                anchors.fill: parent
                onClicked: win.cam = (win.cam === "front" ? "rear" : "front")
            }
        }
    }
}
