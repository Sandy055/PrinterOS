import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import QtQuick.Dialogs

ApplicationWindow {
    id: root
    visible: true
    width: 1024
    height: 720
    title: "PrinterOS — Embedded Printer Control"
    color: "#0f1923"

    property int previewLayer: 0

    header: ToolBar {
        background: Rectangle { color: "#141e2b" }
        RowLayout {
            anchors.fill: parent
            anchors.margins: 8
            spacing: 12

            Button { text: "Load G-code"; onClicked: fileDialog.open() }

            Button {
                text: "Start"
                enabled: printBridge.jobLoaded && !printBridge.isPrinting
                highlighted: true
                onClicked: printBridge.startPrint()
            }
            Button {
                text: printBridge.isPaused ? "Resume" : "Pause"
                enabled: printBridge.isPrinting
                onClicked: printBridge.isPaused ? printBridge.resumePrint() : printBridge.pausePrint()
            }
            Button {
                text: "Abort"
                enabled: printBridge.isPrinting
                onClicked: printBridge.abortPrint()
            }

            Item { Layout.fillWidth: true }

            Label {
                text: printBridge.fileName || "No file loaded"
                color: "#4fc3f7"
                font.bold: true
            }
        }
    }

    FileDialog {
        id: fileDialog
        title: "Open G-code File"
        nameFilters: ["G-code Files (*.gcode *.gco *.g)"]
        onAccepted: printBridge.loadFile(selectedFile.toString())
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 12

        // Left: Status panels
        ColumnLayout {
            Layout.preferredWidth: 260
            Layout.fillHeight: true
            spacing: 10

            // Temperature card
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 140
                color: "#141e2b"; radius: 8

                Column {
                    anchors.fill: parent; anchors.margins: 12; spacing: 8
                    Label { text: "TEMPERATURES"; font.pixelSize: 10; color: "#546e7a"; font.letterSpacing: 1 }

                    Row {
                        spacing: 8
                        Rectangle {
                            width: 110; height: 50; color: "#1a2836"; radius: 6
                            Column {
                                anchors.centerIn: parent; spacing: 2
                                Label { text: "Hotend"; font.pixelSize: 10; color: "#78909c" }
                                Label {
                                    text: printBridge.hotendTemp.toFixed(0) + "° / " + printBridge.hotendTarget.toFixed(0) + "°"
                                    font.pixelSize: 14; color: "#ff7043"; font.bold: true
                                }
                            }
                        }
                        Rectangle {
                            width: 110; height: 50; color: "#1a2836"; radius: 6
                            Column {
                                anchors.centerIn: parent; spacing: 2
                                Label { text: "Bed"; font.pixelSize: 10; color: "#78909c" }
                                Label {
                                    text: printBridge.bedTemp.toFixed(0) + "° / " + printBridge.bedTarget.toFixed(0) + "°"
                                    font.pixelSize: 14; color: "#42a5f5"; font.bold: true
                                }
                            }
                        }
                    }

                    // Progress bar
                    Rectangle {
                        width: parent.width; height: 4; color: "#1a2836"; radius: 2
                        Rectangle {
                            width: parent.width * (printBridge.progress / 100); height: 4
                            color: "#4fc3f7"; radius: 2
                        }
                    }
                    Label {
                        text: "Progress: " + printBridge.progress.toFixed(1) + "%"
                        font.pixelSize: 11; color: "#78909c"
                    }
                }
            }

            // Position card
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 100
                color: "#141e2b"; radius: 8

                Column {
                    anchors.fill: parent; anchors.margins: 12; spacing: 6
                    Label { text: "POSITION"; font.pixelSize: 10; color: "#546e7a"; font.letterSpacing: 1 }
                    Label {
                        text: "X: " + printBridge.posX.toFixed(2) + " mm"
                        font.pixelSize: 13; color: "#e0e0e0"; font.family: "monospace"
                    }
                    Label {
                        text: "Y: " + printBridge.posY.toFixed(2) + " mm"
                        font.pixelSize: 13; color: "#e0e0e0"; font.family: "monospace"
                    }
                    Label {
                        text: "Z: " + printBridge.posZ.toFixed(2) + " mm"
                        font.pixelSize: 13; color: "#4fc3f7"; font.family: "monospace"
                    }
                }
            }

            // Job info card
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 120
                color: "#141e2b"; radius: 8
                visible: printBridge.jobLoaded

                Column {
                    anchors.fill: parent; anchors.margins: 12; spacing: 4
                    Label { text: "JOB INFO"; font.pixelSize: 10; color: "#546e7a"; font.letterSpacing: 1 }
                    Label { text: "Commands: " + printBridge.commandCount; font.pixelSize: 12; color: "#b0bec5" }
                    Label { text: "Layers: " + printBridge.layerCount; font.pixelSize: 12; color: "#b0bec5" }
                    Label { text: "Moves: " + printBridge.moveCount; font.pixelSize: 12; color: "#b0bec5" }
                    Label { text: "Distance: " + printBridge.totalDistance.toFixed(0) + " mm"; font.pixelSize: 12; color: "#b0bec5" }
                    Label { text: "Filament: " + printBridge.totalFilament.toFixed(0) + " mm"; font.pixelSize: 12; color: "#b0bec5" }
                }
            }

            Item { Layout.fillHeight: true }
        }

        // Center: G-code layer preview
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 8

            Label { text: "G-CODE LAYER PREVIEW"; font.pixelSize: 10; color: "#546e7a"; Layout.leftMargin: 4; font.letterSpacing: 1 }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "#0a1017"; radius: 8

                Canvas {
                    id: gcodeCanvas
                    anchors.fill: parent
                    anchors.margins: 12

                    onPaint: {
                        var ctx = getContext("2d");
                        ctx.clearRect(0, 0, width, height);

                        // Grid
                        ctx.strokeStyle = "#1a2530";
                        ctx.lineWidth = 0.5;
                        for (var gx = 0; gx < width; gx += 25) {
                            ctx.beginPath(); ctx.moveTo(gx, 0); ctx.lineTo(gx, height); ctx.stroke();
                        }
                        for (var gy = 0; gy < height; gy += 25) {
                            ctx.beginPath(); ctx.moveTo(0, gy); ctx.lineTo(width, gy); ctx.stroke();
                        }

                        if (!printBridge.jobLoaded || printBridge.layerCount === 0) {
                            ctx.fillStyle = "#37474f";
                            ctx.font = "14px monospace";
                            ctx.textAlign = "center";
                            ctx.fillText("Load a G-code file", width / 2, height / 2);
                            return;
                        }

                        var moves = printBridge.getGCodeMoves(root.previewLayer);
                        if (moves.length < 2) return;

                        var scale = Math.min(width, height) / 40;
                        var ox = width / 2 - 20 * scale;
                        var oy = height / 2 + 20 * scale;

                        for (var i = 1; i < moves.length; i++) {
                            ctx.beginPath();
                            ctx.moveTo(moves[i-1].x * scale + ox, oy - moves[i-1].y * scale);
                            ctx.lineTo(moves[i].x * scale + ox, oy - moves[i].y * scale);
                            ctx.strokeStyle = moves[i].isExtrusion ? "#4fc3f7" : "#37474f";
                            ctx.lineWidth = moves[i].isExtrusion ? 2 : 0.5;
                            ctx.stroke();
                        }
                    }
                }
            }

            // Layer slider
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                visible: printBridge.layerCount > 0

                Label { text: "Layer:"; color: "#78909c"; font.pixelSize: 12 }
                Slider {
                    Layout.fillWidth: true
                    from: 0; to: Math.max(0, printBridge.layerCount - 1)
                    stepSize: 1; value: root.previewLayer
                    onValueChanged: { root.previewLayer = value; gcodeCanvas.requestPaint(); }
                }
                Label {
                    text: (root.previewLayer + 1) + " / " + printBridge.layerCount
                    color: "#4fc3f7"; font.family: "monospace"; font.pixelSize: 12
                }
            }
        }
    }

    Connections {
        target: printBridge
        function onJobChanged() { gcodeCanvas.requestPaint(); }
        function onStateChanged() { gcodeCanvas.requestPaint(); }
    }
}
