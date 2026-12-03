import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 960
    height: 780
    minimumWidth: 640
    minimumHeight: 460
    visible: true
    title: "OpenKryo by Boris SdK"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft

    // Semantic colors come from the theme's palette, with fallbacks for themes that lack a key.
    readonly property color goodColor: theme.colors.green || "#5dff2e"
    readonly property color badColor: theme.colors.red || "#e5675b"
    readonly property color warnColor: theme.colors.orange || "#e8935a"
    readonly property color dimColor: theme.colors.dark_foreground || "#8a7fb0"
    readonly property color cardColor: theme.colors.lighter_background || Qt.lighter(theme.background, 1.25)

    readonly property bool online: backend.state === "online"

    function flagActive(id) {
        const list = backend.flags
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === id)
                return list[i].active
        return false
    }
    readonly property bool thermistorSeen: flagActive("ThermistorInRange")

    // Numbers go through the user's locale; reading translator.language re-renders them on a switch.
    function number(value, decimals) {
        if (translator.language === undefined)
            return ""
        return value.toLocaleString(Qt.locale(), 'f', decimals)
    }
    function reading(valid, text) {
        return valid ? text : "—"
    }

    readonly property var stateTitles: ({
        "searching": qsTr("Disconnected"),
        "connecting": qsTr("Connecting…"),
        "online": qsTr("Connected"),
        "silent": qsTr("Not answering"),
        "denied": qsTr("No permission to open the port")
    })
    readonly property var stateDetails: ({
        "searching": qsTr("Looking for the Cryo Controller. Plug in its USB cable; OpenKryo connects as soon as it appears."),
        "connecting": qsTr("The port is open; waiting for the board to answer."),
        "silent": qsTr("The port is open, but the board has stopped answering."),
        "denied": qsTr("Install the udev rule that gives your user access to the board.")
    })
    readonly property var flagLabels: ({
        "BoardInitCompleted": qsTr("Board initialized"),
        "PowerSupplyDetected": qsTr("Power supply detected"),
        "ThermistorInRange": qsTr("Thermistor in range"),
        "HumiditySensorInRange": qsTr("Humidity sensor in range"),
        "LastRxOk": qsTr("Last command received"),
        "LastRxBadCrc": qsTr("Bad CRC on last command"),
        "LastRxIncomplete": qsTr("Incomplete last command"),
        "FailsafeActive": qsTr("Fail-safe active"),
        "PidConstantsLoaded": qsTr("PID constants loaded"),
        "PidValuesRejected": qsTr("PID values rejected"),
        "SetPointOutOfRange": qsTr("Set point out of range"),
        "DefaultSetPointLoaded": qsTr("Default set point loaded"),
        "PidRunning": qsTr("PID running"),
        "OvercurrentTriggered": qsTr("Overcurrent triggered"),
        "BoardTempInRange": qsTr("Board temperature in range"),
        "TecConnectionOk": qsTr("TEC connected"),
        "LowPowerEnabled": qsTr("Low power mode"),
        "TempModeNtc": qsTr("NTC temperature mode"),
        "FanControlOk": qsTr("Fan control OK"),
        "PumpControlOk": qsTr("Pump control OK"),
        "PsuConnectorsOk": qsTr("12 V connectors OK")
    })

    // Which page the window shows: 0 is the live status, 1 is the connection log.
    property int mode: 0

    readonly property int disconnectCount: {
        let count = 0
        const list = backend.events
        for (let i = 0; i < list.length; ++i)
            if (list[i].kind === "disconnected")
                ++count
        return count
    }

    readonly property var kindLabels: ({
        "connected": qsTr("Connected"),
        "disconnected": qsTr("Disconnected"),
        "recovered": qsTr("Answering again"),
        "silent": qsTr("Not answering"),
        "denied": qsTr("No permission"),
        "cooling": qsTr("Cooling started"),
        "stopped": qsTr("Cooling stopped"),
        "reset": qsTr("Board reset"),
        "note": qsTr("Note")
    })
    function kindColor(kind) {
        switch (kind) {
        case "connected":
        case "recovered": return goodColor
        case "silent": return warnColor
        case "note": return theme.accent
        default: return badColor
        }
    }
    function duration(seconds) {
        if (seconds < 60)
            return qsTr("%1 s").arg(number(seconds, 1))
        if (seconds < 3600)
            return qsTr("%1 min %2 s").arg(Math.floor(seconds / 60)).arg(Math.floor(seconds % 60))
        return qsTr("%1 h %2 min").arg(Math.floor(seconds / 3600)).arg(Math.floor((seconds % 3600) / 60))
    }
    // How long the board had been connected goes with the bad news: a reset that
    // repeats at the same interval stands out in the list.
    readonly property var coolBlockers: ({
        "offline": qsTr("Connect the board first."),
        "power": qsTr("The board doesn't see its 12 V supply."),
        "pump": qsTr("The pump isn't turning, so the TEC would overheat.")
    })
    readonly property var coolStops: ({
        "user": qsTr("Stopped."),
        "time": qsTr("Stopped at the time limit."),
        "pump": qsTr("Stopped: the pump stopped turning."),
        "disconnected": qsTr("Stopped: the board disconnected.")
    })
    function coolLine() {
        if (backend.cooling)
            return qsTr("Cooling the plate to 0 °C · stops in %1").arg(duration(backend.coolRemaining))
        if (backend.coolBlocker !== "")
            return coolBlockers[backend.coolBlocker] || ""
        if (backend.coolStopReason !== "")
            return coolStops[backend.coolStopReason] || ""
        return qsTr("Runs the TEC for two minutes, then turns it off.")
    }

    function eventDetail(event) {
        if (event.seconds >= 0 && event.kind === "disconnected")
            return qsTr("Was connected for %1").arg(duration(event.seconds))
        if (event.seconds >= 0 && event.kind === "silent")
            return qsTr("Stopped answering after %1").arg(duration(event.seconds))
        return event.detail
    }

    function stateColor() {
        switch (backend.state) {
        case "online": return goodColor
        case "denied": return badColor
        case "silent": return warnColor
        default: return dimColor
        }
    }

    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut {
        sequence: "Space"
        enabled: !help.opened
        onActivated: backend.cooling ? backend.stopCooling() : backend.startCooling(0)
    }
    Shortcut { sequence: "L"; onActivated: win.mode = win.mode === 1 ? 0 : 1 }
    Shortcut { sequence: "Escape"; enabled: win.mode === 1 && !help.opened; onActivated: win.mode = 0 }
    Shortcut { sequence: "Q"; onActivated: Qt.quit() }

    component ModeTab: Item {
        id: tab
        property string text
        property bool current: false
        signal clicked
        implicitWidth: tabLabel.implicitWidth + 28
        implicitHeight: 36
        Label {
            id: tabLabel
            anchors.centerIn: parent
            text: tab.text
            font.bold: tab.current
            color: tab.current ? theme.accent : win.dimColor
        }
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 2
            color: theme.accent
            visible: tab.current
        }
        MouseArea {
            anchors.fill: parent
            onClicked: tab.clicked()
        }
    }

    component Readout: Rectangle {
        property string title
        property string value
        property color tint: theme.foreground
        Layout.fillWidth: true
        Layout.preferredHeight: 92
        color: win.cardColor
        radius: theme.radius

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 14
            spacing: 4
            Label {
                Layout.fillWidth: true
                text: title
                color: win.dimColor
                elide: Text.ElideRight
            }
            Label {
                objectName: "value"
                Layout.fillWidth: true
                text: value
                color: tint
                font.pixelSize: 28
                elide: Text.ElideRight
            }
        }
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 16

            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Label {
                    text: "OpenKryo"
                    font.pixelSize: 24
                    font.bold: true
                }
                Label {
                    objectName: "byline"
                    text: "by Boris SdK"
                    color: win.dimColor
                    Layout.alignment: Qt.AlignBaseline
                }
                Item { Layout.fillWidth: true }
                Label {
                    objectName: "since"
                    visible: win.online
                    text: qsTr("since %1").arg(Qt.formatTime(backend.connectedSince, "HH:mm:ss"))
                    color: win.dimColor
                }
                Rectangle {
                    Layout.preferredWidth: 14
                    Layout.preferredHeight: 14
                    radius: 7
                    color: win.stateColor()
                }
                Label {
                    objectName: "state"
                    text: win.stateTitles[backend.state] || ""
                    color: win.stateColor()
                    font.pixelSize: 20
                    font.bold: true
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 0
                ModeTab {
                    objectName: "tabStatus"
                    text: qsTr("Status")
                    current: win.mode === 0
                    onClicked: win.mode = 0
                }
                ModeTab {
                    objectName: "tabLog"
                    text: qsTr("Log")
                    current: win.mode === 1
                    onClicked: win.mode = 1
                }
                Item { Layout.fillWidth: true }
            }

            // One property says which page shows; the pages are plain Items so their
            // contents are padded by anchors.
            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: win.mode

                Item {
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 16
                    Rectangle {
                        objectName: "message"
                        visible: !win.online
                        Layout.fillWidth: true
                        Layout.preferredHeight: messageColumn.implicitHeight + 28
                        color: win.cardColor
                        radius: theme.radius
                        ColumnLayout {
                            id: messageColumn
                            anchors.fill: parent
                            anchors.margins: 14
                            spacing: 4
                            Label {
                                Layout.fillWidth: true
                                text: win.stateDetails[backend.state] || ""
                                wrapMode: Text.Wrap
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: backend.error !== ""
                                text: backend.error
                                color: win.dimColor
                                wrapMode: Text.Wrap
                            }
                        }
                    }

                    GridLayout {
                        Layout.fillWidth: true
                        columns: width > 760 ? 3 : 2
                        rowSpacing: 12
                        columnSpacing: 12

                        Readout {
                            objectName: "boardTemp"
                            title: qsTr("Board temperature")
                            value: win.reading(backend.hasReadings, qsTr("%1 °C").arg(win.number(backend.boardTemp, 1)))
                        }
                        Readout {
                            objectName: "humidity"
                            title: qsTr("Humidity")
                            value: win.reading(backend.hasReadings, qsTr("%1 %").arg(win.number(backend.humidity, 1)))
                        }
                        Readout {
                            objectName: "dewPoint"
                            title: qsTr("Dew point")
                            value: win.reading(backend.hasReadings, qsTr("%1 °C").arg(win.number(backend.dewPoint, 1)))
                        }
                        Readout {
                            objectName: "tecTemp"
                            title: qsTr("TEC temperature")
                            value: win.reading(backend.hasReadings && win.thermistorSeen, qsTr("%1 °C").arg(win.number(backend.tecTemp, 1)))
                        }
                        Readout {
                            objectName: "fan"
                            title: qsTr("Fan")
                            value: win.reading(backend.hasReadings, qsTr("%1 rpm").arg(backend.fanRpm))
                        }
                        Readout {
                            objectName: "pump"
                            title: qsTr("Pump")
                            value: win.reading(backend.hasReadings, qsTr("%1 rpm").arg(backend.pumpRpm))
                        }
                    }

                    // Condensation is the way this cooler hurts a PC, so the margin gets its own line.
                    Rectangle {
                        id: dewCard
                        objectName: "dewMargin"
                        visible: backend.hasReadings
                        Layout.fillWidth: true
                        Layout.preferredHeight: dewRow.implicitHeight + 28
                        color: win.cardColor
                        radius: theme.radius
                        readonly property color tint: backend.dewMargin <= 0 ? win.badColor
                                                    : backend.dewMargin < 3 ? win.warnColor : win.goodColor
                        RowLayout {
                            id: dewRow
                            anchors.fill: parent
                            anchors.margins: 14
                            spacing: 12
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: backend.dewMargin <= 0 ? qsTr("Below the dew point: condensation can form")
                                    : backend.dewMargin < 3 ? qsTr("Close to the dew point")
                                    : qsTr("Safely above the dew point")
                            }
                            Label {
                                objectName: "dewMarginValue"
                                text: qsTr("%1 °C").arg(win.number(backend.dewMargin, 1))
                                color: dewCard.tint
                                font.pixelSize: 20
                                font.bold: true
                            }
                            Label {
                                text: backend.dewReference === "tec" ? qsTr("at the TEC") : qsTr("at the board")
                                color: win.dimColor
                            }
                        }
                    }

                    // The cooling test: one button that starts the TEC and stops it again.
                    Rectangle {
                        objectName: "coolCard"
                        visible: win.online
                        Layout.fillWidth: true
                        Layout.preferredHeight: 64
                        color: win.cardColor
                        radius: theme.radius
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 14
                            spacing: 16
                            Button {
                                objectName: "coolButton"
                                text: backend.cooling ? qsTr("Stop cooling") : qsTr("Cool to 0 °C")
                                enabled: backend.cooling || backend.coolBlocker === ""
                                highlighted: !backend.cooling
                                Material.roundedScale: theme.radius
                                onClicked: backend.cooling ? backend.stopCooling() : backend.startCooling(0)
                            }
                            Label {
                                objectName: "coolLine"
                                Layout.fillWidth: true
                                text: win.coolLine()
                                elide: Text.ElideRight
                                color: backend.cooling ? theme.accent : (backend.coolBlocker !== "" ? win.warnColor : win.dimColor)
                            }
                            Label {
                                objectName: "tecPower"
                                text: qsTr("TEC %1 V · %2 A").arg(win.number(backend.tecVoltage, 1)).arg(win.number(backend.tecCurrent, 1))
                                color: win.dimColor
                            }
                        }
                    }

                    Rectangle {
                        objectName: "status"
                        visible: win.online
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        color: win.cardColor
                        radius: theme.radius
                        clip: true

                        Flickable {
                            anchors.fill: parent
                            anchors.margins: 14
                            contentHeight: chips.implicitHeight
                            boundsBehavior: Flickable.StopAtBounds

                            Flow {
                                id: chips
                                width: parent.width
                                spacing: 8
                                Repeater {
                                    model: backend.flags
                                    delegate: Rectangle {
                                        required property var modelData
                                        // A "good" bit that is off is what needs looking at; a "bad" bit that is off is quiet.
                                        readonly property color tint: modelData.kind === "bad" ? (modelData.active ? win.badColor : win.dimColor)
                                                                    : modelData.kind === "good" ? (modelData.active ? win.goodColor : win.warnColor)
                                                                    : (modelData.active ? theme.foreground : win.dimColor)
                                        implicitWidth: chipRow.implicitWidth + 20
                                        implicitHeight: chipRow.implicitHeight + 12
                                        radius: Math.min(4, theme.radius)
                                        color: "transparent"
                                        border.color: tint
                                        border.width: 1
                                        Row {
                                            id: chipRow
                                            anchors.centerIn: parent
                                            spacing: 6
                                            Rectangle {
                                                anchors.verticalCenter: parent.verticalCenter
                                                width: 8
                                                height: 8
                                                radius: 4
                                                color: modelData.active ? tint : "transparent"
                                                border.color: tint
                                                border.width: 1
                                            }
                                            Label {
                                                text: win.flagLabels[modelData.id] || modelData.id
                                                color: tint
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Item { Layout.fillHeight: true; visible: !win.online }

                    Label {
                        objectName: "versions"
                        visible: backend.hwVersion !== ""
                        Layout.fillWidth: true
                        text: qsTr("Hardware %1 · Firmware %2").arg(backend.hwVersion).arg(backend.fwVersion)
                        color: win.dimColor
                    }
                    }
                }

                Item {
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 12

                        RowLayout {
                            Layout.fillWidth: true
                            Label {
                                objectName: "logSummary"
                                text: qsTr("%Ln disconnections", "", win.disconnectCount)
                                font.bold: true
                                color: win.disconnectCount > 0 ? win.badColor : theme.foreground
                            }
                            Item { Layout.fillWidth: true }
                            Label {
                                Layout.maximumWidth: 460
                                text: backend.logPath
                                color: win.dimColor
                                elide: Text.ElideMiddle
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            color: win.cardColor
                            radius: theme.radius
                            clip: true

                            ListView {
                                id: logList
                                objectName: "logList"
                                anchors.fill: parent
                                anchors.margins: 8
                                clip: true
                                model: backend.events
                                boundsBehavior: Flickable.StopAtBounds
                                delegate: Item {
                                    id: logRow
                                    required property var modelData
                                    width: ListView.view ? ListView.view.width : 0
                                    implicitHeight: logLine.implicitHeight + 10
                                    RowLayout {
                                        id: logLine
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: 16
                                        Label {
                                            Layout.preferredWidth: 170
                                            text: Qt.formatDateTime(logRow.modelData.time, "yyyy-MM-dd HH:mm:ss")
                                            color: win.dimColor
                                            font.family: "monospace"
                                        }
                                        Label {
                                            Layout.preferredWidth: 150
                                            text: win.kindLabels[logRow.modelData.kind] || logRow.modelData.kind
                                            color: win.kindColor(logRow.modelData.kind)
                                            font.bold: true
                                            elide: Text.ElideRight
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            text: win.eventDetail(logRow.modelData)
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                            }

                            Label {
                                objectName: "logEmpty"
                                visible: backend.events.length === 0
                                anchors.centerIn: parent
                                text: qsTr("No events yet. Connection changes are listed here.")
                                color: win.dimColor
                            }
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "Space", action: qsTr("Start or stop the cooling test") },
                    { keys: "L", action: qsTr("Show or hide the log") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 64
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
