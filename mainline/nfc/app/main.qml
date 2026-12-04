// SPDX-License-Identifier: GPL-2.0
// A40 NFC: NFC tag & contactless card reader served by a40-nfcd (127.0.0.1:8644).
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    visible: true
    width: 540
    height: 1170
    title: "NFC"
    color: "#101418"

    readonly property string api: "http://127.0.0.1:8644"
    property var st: ({})
    property string error: ""
    property bool scanning: Boolean(st.scanning)
    property var lastTag: st.last_tag || null
    property var history: st.history || []

    function post(path, cb) {
        var x = new XMLHttpRequest()
        x.onreadystatechange = function() {
            if (x.readyState !== XMLHttpRequest.DONE) return
            if (x.status === 200) {
                try { st = JSON.parse(x.responseText); error = st.error || "" } catch (e) {}
            } else {
                error = "NFC service not answering (a40-nfcd)"
            }
            if (cb) cb()
        }
        x.open("POST", api + path)
        x.send()
    }

    function poll() {
        var x = new XMLHttpRequest()
        x.onreadystatechange = function() {
            if (x.readyState !== XMLHttpRequest.DONE) return
            if (x.status === 200) {
                try { st = JSON.parse(x.responseText); error = st.error || "" } catch (e) { error = "bad reply" }
                timer.interval = 350
            } else {
                error = "NFC service not answering (a40-nfcd)"
                timer.interval = 1200
            }
            timer.start()
        }
        x.open("GET", api + "/status")
        x.send()
    }

    Timer { id: timer; interval: 350; onTriggered: win.poll() }
    Component.onCompleted: {
        post("/scan/start", function() { poll() })
    }
    Component.onDestruction: {
        post("/scan/stop")
    }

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

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth

        ColumnLayout {
            width: win.width - 28
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 14

            Item { height: 6 }

            // Header + status banner
            Card {
                heading: "NFC Reader"

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 14

                    Rectangle {
                        width: 52; height: 52; radius: 26
                        color: win.scanning ? "#12354a" : "#252d36"
                        border.color: win.scanning ? "#4fc3f7" : "#445260"
                        border.width: 2

                        Rectangle {
                            anchors.centerIn: parent
                            width: 18; height: 18; radius: 9
                            color: win.scanning ? "#4fc3f7" : "#6c7c8c"
                            SequentialAnimation on opacity {
                                running: win.scanning
                                loops: Animation.Infinite
                                NumberAnimation { from: 1.0; to: 0.25; duration: 750 }
                                NumberAnimation { from: 0.25; to: 1.0; duration: 750 }
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        Label {
                            text: win.scanning ? "Ready to scan" : (st.state === "starting" ? "Starting NFC..." : "Scanner paused")
                            color: "#eef3f8"
                            font.pixelSize: 20
                            font.bold: true
                        }
                        Label {
                            text: win.scanning
                                ? "Hold an NFC tag or contactless card near the back of the phone"
                                : "Tap Start to power on the Samsung S3NRN82 NFC controller"
                            color: "#98a9b9"
                            font.pixelSize: 14
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }
                }

                Label {
                    visible: win.error.length > 0
                    text: win.error
                    color: "#ff8a80"
                    font.pixelSize: 14
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    Button {
                        Layout.fillWidth: true
                        text: win.scanning ? "Stop Scanning" : "Start Scanning"
                        onClicked: win.post(win.scanning ? "/scan/stop" : "/scan/start")
                    }
                    Button {
                        text: "Clear"
                        enabled: win.history.length > 0
                        onClicked: win.post("/clear")
                    }
                }

                Label {
                    visible: Boolean(st.chip && st.chip.controller)
                    text: st.chip && st.chip.controller
                        ? (st.chip.controller + " · NCI " + st.chip.nci_version + " · FW " + st.chip.firmware)
                        : ""
                    color: "#6e8294"
                    font.pixelSize: 13
                    Layout.fillWidth: true
                }
            }

            // Last detected tag
            Card {
                heading: "Last Detected Tag"
                visible: win.lastTag !== null

                Label {
                    text: win.lastTag ? (win.lastTag.card_type || "NFC Tag") : ""
                    color: "#4fc3f7"
                    font.pixelSize: 22
                    font.bold: true
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }

                GridLayout {
                    columns: 2
                    columnSpacing: 14
                    rowSpacing: 6
                    Layout.fillWidth: true

                    Label { text: "UID"; color: "#8fa3b5"; font.pixelSize: 14 }
                    Label {
                        text: win.lastTag && win.lastTag.uid ? win.lastTag.uid : "—"
                        color: "#eef3f8"; font.pixelSize: 15; font.family: "monospace"; font.bold: true
                        Layout.fillWidth: true; wrapMode: Text.WrapAnywhere
                    }

                    Label { text: "Technology"; color: "#8fa3b5"; font.pixelSize: 14 }
                    Label {
                        text: win.lastTag ? (win.lastTag.tech || "—") : ""
                        color: "#d4dee8"; font.pixelSize: 14; Layout.fillWidth: true
                    }

                    Label { text: "Protocol"; color: "#8fa3b5"; font.pixelSize: 14 }
                    Label {
                        text: win.lastTag ? (win.lastTag.protocol || "—") : ""
                        color: "#d4dee8"; font.pixelSize: 14; Layout.fillWidth: true
                    }

                    Label {
                        visible: Boolean(win.lastTag && win.lastTag.details && win.lastTag.details.atqa)
                        text: "ATQA / SAK"; color: "#8fa3b5"; font.pixelSize: 14
                    }
                    Label {
                        visible: Boolean(win.lastTag && win.lastTag.details && win.lastTag.details.atqa)
                        text: win.lastTag && win.lastTag.details ? (win.lastTag.details.atqa + " / " + win.lastTag.details.sak) : ""
                        color: "#d4dee8"; font.pixelSize: 14; font.family: "monospace"
                    }
                }

                // NDEF records
                Repeater {
                    model: win.lastTag && win.lastTag.ndef ? win.lastTag.ndef : []
                    delegate: Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: ndefCol.implicitHeight + 20
                        radius: 12
                        color: "#141a20"
                        border.color: "#2c3945"

                        ColumnLayout {
                            id: ndefCol
                            x: 12; y: 10
                            width: parent.width - 24
                            spacing: 6

                            Label {
                                text: "NDEF · " + (modelData.kind || modelData.type || "record").toUpperCase()
                                color: "#81c784"
                                font.pixelSize: 12
                                font.bold: true
                            }
                            Label {
                                text: modelData.value || ""
                                color: "#eef3f8"
                                font.pixelSize: 15
                                wrapMode: Text.WrapAnywhere
                                Layout.fillWidth: true
                            }
                            Button {
                                visible: modelData.kind === "uri" && Boolean(modelData.value)
                                text: "Open Link"
                                onClicked: Qt.openUrlExternally(modelData.value)
                            }
                        }
                    }
                }

                // EMV contactless card applications (public label + AID)
                Repeater {
                    model: win.lastTag && win.lastTag.emv_apps ? win.lastTag.emv_apps : []
                    delegate: Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: emvRow.implicitHeight + 16
                        radius: 10
                        color: "#141a20"
                        border.color: "#2c3945"
                        RowLayout {
                            id: emvRow
                            x: 12; y: 8
                            width: parent.width - 24
                            Label {
                                text: modelData.label || "Contactless App"
                                color: "#ffd54f"
                                font.pixelSize: 15
                                font.bold: true
                                Layout.fillWidth: true
                            }
                            Label {
                                text: modelData.aid || ""
                                color: "#8fa3b5"
                                font.pixelSize: 12
                                font.family: "monospace"
                            }
                        }
                    }
                }
            }

            // Recent scan history
            Card {
                heading: "Recent Scans (" + win.history.length + ")"
                visible: win.history.length > 0

                Repeater {
                    model: win.history
                    delegate: Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: hRow.implicitHeight + 16
                        radius: 10
                        color: "#141a20"
                        RowLayout {
                            id: hRow
                            x: 12; y: 8
                            width: parent.width - 24
                            spacing: 10
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Label {
                                    text: modelData.card_type || "NFC Tag"
                                    color: "#eef3f8"
                                    font.pixelSize: 15
                                    font.bold: true
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                                Label {
                                    text: (modelData.uid || "—") + (modelData.ndef && modelData.ndef.length ? (" · " + modelData.ndef[0].value) : "")
                                    color: "#8fa3b5"
                                    font.pixelSize: 13
                                    font.family: "monospace"
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                            }
                            Label {
                                text: modelData.timestamp || ""
                                color: "#6e8294"
                                font.pixelSize: 12
                            }
                        }
                    }
                }
            }

            Item { height: 24 }
        }
    }
}
