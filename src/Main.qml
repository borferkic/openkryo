import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Effects
import QtQuick.Dialogs

ApplicationWindow {
    id: win
    width: 1100
    height: 760
    minimumWidth: 860
    minimumHeight: 600
    visible: !startHidden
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
    // Cold: the TEC cooling is news, not trouble.
    readonly property color coldColor: theme.colors.cyan || "#7dcfff"
    readonly property color dimColor: theme.colors.dark_foreground || "#8a7fb0"
    // Highlighted buttons: white text needs a dark fill, and a bright accent isn't one.
    readonly property color buttonColor: "#4b2a9e"
    readonly property color cardColor: theme.colors.lighter_background || Qt.lighter(theme.background, 1.25)

    readonly property bool online: backend.state === "online"
    readonly property bool compact: width < 760

    function flagActive(id) {
        const list = backend.flags
        for (let i = 0; i < list.length; ++i)
            if (list[i].id === id)
                return list[i].active
        return false
    }
    // The status register, grouped by what each bit is about.
    readonly property var flagGroups: [
        { icon: "power", title: qsTr("Power supply"), ids: ["PsuConnectorsOk", "PowerSupplyDetected", "OvercurrentTriggered", "LowPowerEnabled"] },
        { icon: "tec", title: qsTr("TEC and control"), ids: ["TecConnectionOk", "PidRunning", "PidConstantsLoaded", "FailsafeActive", "DefaultSetPointLoaded", "SetPointOutOfRange", "PidValuesRejected"] },
        { icon: "thermometer", title: qsTr("Sensors"), ids: ["ThermistorInRange", "HumiditySensorInRange", "BoardTempInRange", "TempModeNtc"] },
        { icon: "fan", title: qsTr("Fans and pump"), ids: ["FanControlOk", "PumpControlOk"] },
        { icon: "log", title: qsTr("Communication"), ids: ["BoardInitCompleted", "LastRxOk", "LastRxBadCrc", "LastRxIncomplete"] }
    ]
    readonly property var flagHints: ({
        "FailsafeActive": qsTr("The board's safe state: the TEC stays off until the PC sends a target. Normal while cooling is off; a problem only if it appears while cooling."),
        "LowPowerEnabled": qsTr("The TEC is off. Normal while no cooling mode is on."),
        "ThermistorInRange": qsTr("The cold plate's temperature sensor. Off means the TEC temperature can't be read.")
    })
    // A "good" bit that is off needs looking at; a "bad" bit that is on is a problem.
    // Fail-safe and low power are the TEC resting, so they only count while cooling.
    function flagTint(flag) {
        const resting = flag.id === "FailsafeActive" || flag.id === "LowPowerEnabled"
        if (resting)
            return flag.active ? (backend.cooling ? badColor : theme.foreground) : dimColor
        if (flag.kind === "bad")
            return flag.active ? badColor : dimColor
        if (flag.kind === "good")
            return flag.active ? goodColor : warnColor
        return flag.active ? theme.foreground : dimColor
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
        "denied": qsTr("No permission to open the port"),
        "busy": qsTr("In use by the OpenKryo service")
    })
    readonly property var stateDetails: ({
        "searching": qsTr("Looking for the Cryo Controller. Plug in its USB cable; OpenKryo connects as soon as it appears."),
        "connecting": qsTr("The port is open; waiting for the board to answer."),
        "silent": qsTr("The port is open, but the board has stopped answering."),
        "denied": qsTr("Install the udev rule that gives your user access to the board."),
        "busy": qsTr("The background service already holds the board's port, so this window stays off it: two programs talking to the board at once make it reset in a loop.")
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

    // Which section the window shows; the sidebar and the number keys set it.
    property int mode: 0
    readonly property var sections: [
        { icon: "overview", title: qsTr("Overview") },
        { icon: "diagnostics", title: qsTr("Diagnostics") },
        { icon: "log", title: qsTr("Log") },
        { icon: "tests", title: qsTr("Bench tests") },
        { icon: "settings", title: qsTr("Options") }
    ]
    readonly property int logSection: 2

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
        case "cooling": return coldColor
        // Usually the user's own doing, not trouble.
        case "stopped":
        case "reset": return dimColor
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
        "starting": qsTr("Waiting for the first readings…"),
        "power": qsTr("The board doesn't see its 12 V supply."),
        "pump": qsTr("The pump isn't turning, so the TEC would overheat.")
    })
    readonly property var coolStops: ({
        "user": qsTr("Stopped."),
        "time": qsTr("Stopped at the time limit."),
        "pump": qsTr("Stopped: the pump stopped turning."),
        "disconnected": qsTr("Stopped: the board disconnected."),
        "board": qsTr("Stopped: the board keeps turning the TEC off. Look at Diagnostics.")
    })
    function coolLine() {
        if (backend.cooling && backend.coolRemaining > 0)
            return qsTr("Cooling the plates to %1 °C · stops in %2").arg(number(backend.coolTarget, 0)).arg(duration(backend.coolRemaining))
        if (backend.cooling) {
            const at = number(backend.coolTarget, 1)
            let line
            if (backend.coolMode === "quiet")
                line = qsTr("Quiet: holding the plates at %1 °C, clear of the dew point").arg(at)
            else if (backend.coolMode === "power")
                line = qsTr("Power: holding the plates at %1 °C, just above the dew point").arg(at)
            else if (backend.coolMode === "insulated")
                line = qsTr("Kryo: holding the plates at %1 °C").arg(at)
            else if (backend.coolMode === "custom")
                line = qsTr("Custom: holding the plates at %1 °C").arg(at)
            else
                line = qsTr("Holding the plates at %1 °C until you stop it").arg(number(backend.coolTarget, 0))
            return backend.coolTarget < backend.dewPoint ? line + " · " + qsTr("below the dew point: they will condense") : line
        }
        if (backend.coolBlocker !== "")
            return coolBlockers[backend.coolBlocker] || ""
        if (backend.coolStopReason !== "")
            return coolStops[backend.coolStopReason] || ""
        return qsTr("Quiet and Power follow the dew point so nothing condenses; a bench test turns itself off after two minutes.")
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
    Shortcut { sequence: "1"; enabled: !help.opened; onActivated: win.mode = 0 }
    Shortcut { sequence: "2"; enabled: !help.opened; onActivated: win.mode = 1 }
    Shortcut { sequence: "3"; enabled: !help.opened; onActivated: win.mode = 2 }
    Shortcut { sequence: "4"; enabled: !help.opened; onActivated: win.mode = 3 }
    Shortcut { sequence: "5"; enabled: !help.opened; onActivated: win.mode = 4 }
    Shortcut { sequence: "L"; enabled: !help.opened; onActivated: win.mode = win.mode === win.logSection ? 0 : win.logSection }
    Shortcut { sequence: "Escape"; enabled: win.mode !== 0 && !help.opened; onActivated: win.mode = 0 }
    // Space only ever turns the TEC off: starting it is a choice made on the Cooling page.
    Shortcut { sequence: "Space"; enabled: backend.cooling && !help.opened; onActivated: backend.stopCooling() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }

    // With "close to the tray" on, closing only hides the window: the board stays watched and cooling stays on.
    onClosing: close => {
        if (options.closeToTray) {
            close.accepted = false
            win.hide()
        }
    }
    onVisibilityChanged: visibility => {
        if (visibility === Window.Minimized && options.minimizeToTray)
            win.hide()
    }

    // The tray's menu opens the window, at a section (-1 keeps it; 100 asks to restart the board).
    Connections {
        target: typeof tray === "undefined" ? null : tray
        function onShowRequested(section) {
            win.show()
            win.raise()
            win.requestActivate()
            if (section === 101) {
                quitConfirm.open()
            } else if (section === 100) {
                win.mode = 1
                resetConfirm.open()
            } else if (section >= 0) {
                win.mode = section
            }
        }
    }

    // A line icon from src/icons, drawn in any color.
    component Glyph: Item {
        property string name
        property color tint: theme.foreground
        property int size: 20
        implicitWidth: size
        implicitHeight: size
        Image {
            id: glyphImage
            anchors.fill: parent
            source: parent.name === "" ? "" : "qrc:/icons/" + parent.name + ".svg"
            sourceSize.width: parent.size * 2
            sourceSize.height: parent.size * 2
            visible: false
        }
        MultiEffect {
            anchors.fill: parent
            source: glyphImage
            colorization: 1.0
            colorizationColor: parent.tint
            brightness: 1.0
        }
    }

    // A titled card: the building block of every page.
    component Card: Rectangle {
        default property alias content: cardBody.data
        property string title
        property string icon
        property string hint
        Layout.fillWidth: true
        implicitHeight: cardColumn.implicitHeight + 28
        color: win.cardColor
        radius: theme.radius
        ColumnLayout {
            id: cardColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 14
            spacing: 10
            RowLayout {
                visible: title !== ""
                spacing: 8
                Layout.fillWidth: true
                Glyph { name: icon; tint: theme.accent; size: 18; visible: icon !== "" }
                Label { text: title; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
            }
            Label {
                visible: hint !== ""
                Layout.fillWidth: true
                text: hint
                wrapMode: Text.Wrap
                color: win.dimColor
            }
            ColumnLayout {
                id: cardBody
                Layout.fillWidth: true
                spacing: 10
            }
        }
    }

    component Readout: Rectangle {
        id: readout
        property string title
        property string value
        property string icon
        property string hint
        property color tint: theme.foreground
        Layout.fillWidth: true
        Layout.preferredHeight: 96
        color: win.cardColor
        radius: theme.radius
        ToolTip.visible: hint !== "" && readoutHover.hovered
        ToolTip.text: hint
        ToolTip.delay: 400
        HoverHandler { id: readoutHover }

        RowLayout {
            anchors.fill: parent
            anchors.margins: 14
            spacing: 12
            Rectangle {
                Layout.preferredWidth: 40
                Layout.preferredHeight: 40
                radius: 20
                color: Qt.rgba(tint.r, tint.g, tint.b, 0.12)
                Glyph { anchors.centerIn: parent; name: icon; tint: readout.tint; size: 22 }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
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
                    font.pixelSize: 26
                    elide: Text.ElideRight
                }
            }
        }
    }

    // One row of a PWM control: name, rpm, slider, percent and a Maximum button.
    component PwmRow: RowLayout {
        id: pwmRow
        property string label
        property string icon
        property string sliderName
        property string percentName
        property string maxName
        property int duty: -1
        property int rpm: 0
        property int low: 30
        property int fallback: 70
        signal setDuty(int percent)
        Layout.fillWidth: true
        spacing: 12
        Glyph { name: pwmRow.icon; tint: theme.accent; size: 22 }
        ColumnLayout {
            Layout.preferredWidth: 130
            spacing: 0
            Label { text: pwmRow.label; font.bold: true }
            Label {
                text: win.reading(win.online, qsTr("%1 rpm").arg(pwmRow.rpm))
                color: win.dimColor
            }
        }
        Slider {
            objectName: pwmRow.sliderName
            Layout.fillWidth: true
            from: pwmRow.low
            to: 100
            stepSize: 5
            snapMode: Slider.SnapAlways
            value: pwmRow.duty < 0 ? pwmRow.fallback : pwmRow.duty
            enabled: win.online
            onMoved: pwmRow.setDuty(value)
        }
        Label {
            objectName: pwmRow.percentName
            Layout.preferredWidth: 120
            text: pwmRow.duty < 0 ? qsTr("Board decides") : qsTr("%1 %").arg(pwmRow.duty)
            color: win.dimColor
        }
        Button {
            Material.accent: win.buttonColor
            objectName: pwmRow.maxName
            text: qsTr("Maximum")
            enabled: win.online
            highlighted: pwmRow.duty === 100
            Material.roundedScale: theme.radius
            onClicked: pwmRow.setDuty(100)
        }
    }

    // A daily cooling mode as a selectable card.
    component ModeCard: Rectangle {
        id: modeCard
        property string mode
        property string icon
        property string title
        property string detail
        property string target
        property bool locked: false
        readonly property bool current: backend.coolMode === mode
        readonly property bool usable: !locked && (mode === "off" || backend.cooling || backend.coolBlocker === "")
        objectName: "mode_" + mode
        Layout.fillWidth: true
        Layout.preferredHeight: 172
        radius: theme.radius
        color: current ? Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.14) : win.cardColor
        border.width: current ? 2 : 1
        border.color: current ? theme.accent : (theme.colors.selection || win.dimColor)
        opacity: usable || current ? 1 : 0.45
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 14
            spacing: 6
            RowLayout {
                spacing: 8
                Glyph { name: modeCard.icon; tint: modeCard.current ? theme.accent : theme.foreground; size: 22 }
                Label { text: modeCard.title; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
            }
            Label {
                text: modeCard.target
                font.pixelSize: 20
                color: modeCard.current ? theme.accent : theme.foreground
            }
            Label {
                Layout.fillWidth: true
                Layout.fillHeight: true
                text: modeCard.detail
                wrapMode: Text.Wrap
                color: win.dimColor
                elide: Text.ElideRight
            }
        }
        MouseArea {
            anchors.fill: parent
            enabled: modeCard.usable
            cursorShape: Qt.PointingHandCursor
            onClicked: backend.setCoolMode(modeCard.mode)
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
            spacing: 0

            // The header: who and what, and whether the board is there.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 64
                color: win.cardColor
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 20
                    anchors.rightMargin: 20
                    spacing: 12
                    Image {
                        objectName: "appIcon"
                        source: "qrc:/openkryo.svg"
                        sourceSize.width: 32
                        sourceSize.height: 32
                        Layout.preferredWidth: 32
                        Layout.preferredHeight: 32
                    }
                    Label {
                        text: "OpenKryo"
                        font.pixelSize: 22
                        font.bold: true
                    }
                    Label {
                        objectName: "byline"
                        visible: !win.compact
                        text: "by Boris SdK"
                        color: win.dimColor
                    }
                    Item { Layout.fillWidth: true }
                    Glyph {
                        visible: backend.cooling
                        name: "cooling"
                        tint: theme.accent
                        size: 18
                    }
                    Label {
                        visible: backend.cooling
                        text: qsTr("Cooling")
                        color: theme.accent
                        font.bold: true
                    }
                    Rectangle { visible: backend.cooling; Layout.preferredWidth: 1; Layout.preferredHeight: 24; color: win.dimColor }
                    Label {
                        objectName: "since"
                        visible: win.online && !win.compact
                        text: qsTr("since %1").arg(Qt.formatTime(backend.connectedSince, "HH:mm:ss"))
                        color: win.dimColor
                    }
                    Rectangle {
                        Layout.preferredWidth: 12
                        Layout.preferredHeight: 12
                        radius: 6
                        color: win.stateColor()
                    }
                    Label {
                        objectName: "state"
                        text: win.stateTitles[backend.state] || ""
                        color: win.stateColor()
                        font.pixelSize: 18
                        font.bold: true
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // The sidebar: one entry per section, with its key.
                Rectangle {
                    // A narrow window keeps only the icons, so the readings get the room.
                    Layout.preferredWidth: win.compact ? 64 : 230
                    Layout.fillHeight: true
                    color: Qt.darker(win.cardColor, 1.08)
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 4
                        Repeater {
                            model: win.sections
                            delegate: Rectangle {
                                id: navItem
                                required property var modelData
                                required property int index
                                objectName: "nav" + index
                                readonly property bool current: win.mode === index
                                Layout.fillWidth: true
                                Layout.preferredHeight: 44
                                radius: Math.min(6, theme.radius)
                                color: current ? Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.16)
                                     : (navHover.hovered ? Qt.rgba(1, 1, 1, 0.05) : "transparent")
                                HoverHandler { id: navHover }
                                ToolTip.visible: win.compact && navHover.hovered
                                ToolTip.text: navItem.modelData.title
                                ToolTip.delay: 300
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    spacing: 12
                                    Glyph { name: navItem.modelData.icon; tint: navItem.current ? theme.accent : theme.foreground; size: 20 }
                                    Label {
                                        visible: !win.compact
                                        Layout.fillWidth: true
                                        text: navItem.modelData.title
                                        font.bold: navItem.current
                                        color: navItem.current ? theme.accent : theme.foreground
                                        elide: Text.ElideRight
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: win.mode = navItem.index
                                }
                            }
                        }
                        Item { Layout.fillHeight: true }
                        Label {
                            visible: !win.compact
                            Layout.fillWidth: true
                            text: qsTr("Press ? for shortcuts")
                            color: win.dimColor
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }
                }

                // The pages. StackLayout ignores Layout.margins on its pages, so each one
                // pads itself.
                StackLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: win.mode

                    // 0 · Overview
                    Flickable {
                        clip: true
                        contentHeight: overview.implicitHeight + 40
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        ColumnLayout {
                            id: overview
                            x: 20
                            y: 20
                            width: parent.width - 40
                            spacing: 14

                            Rectangle {
                                objectName: "message"
                                visible: !win.online
                                Layout.fillWidth: true
                                implicitHeight: messageRow.implicitHeight + 28
                                color: win.cardColor
                                radius: theme.radius
                                border.color: win.stateColor()
                                RowLayout {
                                    id: messageRow
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.margins: 14
                                    spacing: 12
                                    Glyph { name: backend.state === "denied" ? "warning" : "info"; tint: win.stateColor(); size: 22 }
                                    Label {
                                        Layout.fillWidth: true
                                        text: backend.error !== "" ? (win.stateDetails[backend.state] || "") + " " + backend.error
                                                                   : (win.stateDetails[backend.state] || "")
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }

                            GridLayout {
                                id: readouts
                                Layout.fillWidth: true
                                // As many columns as fit a whole reading: 4 on a wide window, down to 1 on a very narrow one.
                                columns: Math.max(1, Math.min(4, Math.floor((width + columnSpacing) / (190 + columnSpacing))))
                                columnSpacing: 12
                                rowSpacing: 12
                                Readout {
                                    objectName: "cpuTemp"
                                    icon: "diagnostics"
                                    title: qsTr("CPU")
                                    hint: qsTr("The processor package, from Linux (coretemp). TjMax is 105 °C.")
                                    value: win.reading(!isNaN(host.cpuTemp), qsTr("%1 °C").arg(win.number(host.cpuTemp, 0)))
                                    tint: host.cpuTemp >= 95 ? win.badColor : host.cpuTemp >= 85 ? win.warnColor : theme.foreground
                                }
                                Readout {
                                    objectName: "cpuLoad"
                                    visible: Qt.platform.os === "windows"
                                    icon: "diagnostics"
                                    title: qsTr("CPU load")
                                    hint: qsTr("How busy the processor is, all its cores together.")
                                    value: win.reading(!isNaN(host.cpuLoad), qsTr("%1 %").arg(win.number(host.cpuLoad, 0)))
                                }
                                Readout {
                                    objectName: "motherboardTemp"
                                    icon: "thermometer"
                                    title: qsTr("Motherboard")
                                    hint: host.boardSource === "acpi"
                                          ? qsTr("From the ACPI thermal zone: an approximation. The motherboard's own sensor needs its Super I/O driver loaded.")
                                          : qsTr("The motherboard's own sensor (Super I/O chip).")
                                    value: win.reading(!isNaN(host.boardTemp), qsTr("%1 °C").arg(win.number(host.boardTemp, 0)))
                                }
                                Readout {
                                    objectName: "boardTemp"
                                    icon: "thermometer"
                                    title: qsTr("Cryo board")
                                    hint: qsTr("The controller board itself. Above about 60 °C it protects itself.")
                                    value: win.reading(backend.hasReadings, qsTr("%1 °C").arg(win.number(backend.boardTemp, 1)))
                                }
                                Readout {
                                    objectName: "humidity"
                                    icon: "humidity"
                                    title: qsTr("Humidity")
                                    hint: qsTr("Relative humidity at the board. With the temperature it sets the dew point.")
                                    value: win.reading(backend.hasReadings, qsTr("%1 %").arg(win.number(backend.humidity, 1)))
                                }
                                Readout {
                                    objectName: "dewPoint"
                                    icon: "dew"
                                    title: qsTr("Dew point")
                                    hint: qsTr("Any surface colder than this gets wet.")
                                    value: win.reading(backend.hasReadings, qsTr("%1 °C").arg(win.number(backend.dewPoint, 1)))
                                }
                                Readout {
                                    objectName: "tecTemp"
                                    icon: "tec"
                                    title: qsTr("TEC temperature")
                                    hint: qsTr("The cold plate the Peltier cells cool: the number the modes hold.")
                                    value: win.reading(backend.hasReadings && win.thermistorSeen, qsTr("%1 °C").arg(win.number(backend.tecTemp, 1)))
                                    tint: backend.cooling ? theme.accent : theme.foreground
                                }
                                Readout {
                                    objectName: "fan"
                                    icon: "fan"
                                    title: qsTr("Fan")
                                    hint: qsTr("The radiator fans plugged into the controller board.")
                                    value: win.reading(backend.hasReadings, qsTr("%1 rpm").arg(backend.fanRpm))
                                }
                                Readout {
                                    objectName: "pump"
                                    icon: "pump"
                                    title: qsTr("Pump")
                                    hint: qsTr("The pump carries the Peltier's heat to the radiator. Cooling needs it turning.")
                                    value: win.reading(backend.hasReadings, qsTr("%1 rpm").arg(backend.pumpRpm))
                                }
                            }

                            // Condensation is the way this cooler hurts a PC, so the margin gets its own line.
                            Rectangle {
                                id: dewCard
                                objectName: "dewMargin"
                                visible: backend.hasReadings
                                readonly property color tint: backend.dewMargin < 0 ? win.badColor : backend.dewMargin < 2 ? win.warnColor : win.goodColor
                                Layout.fillWidth: true
                                Layout.preferredHeight: 60
                                color: win.cardColor
                                radius: theme.radius
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 14
                                    anchors.rightMargin: 14
                                    spacing: 12
                                    Glyph { name: backend.dewMargin < 2 ? "warning" : "shield"; tint: dewCard.tint; size: 22 }
                                    Label {
                                        Layout.fillWidth: true
                                        text: backend.dewMargin < 0 ? qsTr("Below the dew point: condensation")
                                            : backend.dewMargin < 2 ? qsTr("Close to the dew point")
                                            : qsTr("Safely above the dew point")
                                        elide: Text.ElideRight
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

                            Card {
                                icon: "cooling"
                                title: qsTr("Cooling mode")
                                hint: qsTr("Quiet and Power follow the dew point on their own, so nothing condenses. Changing mode keeps the TEC on and only moves its target.")
                                GridLayout {
                                    Layout.fillWidth: true
                                    // Five modes in a row when each gets room for its name, else three or two a row.
                                    columns: width >= 5 * 170 + 4 * columnSpacing ? 5 : width >= 3 * 170 + 2 * columnSpacing ? 3 : 2
                                    columnSpacing: 10
                                    rowSpacing: 10
                                    ModeCard {
                                        mode: "off"
                                        icon: "off"
                                        title: qsTr("Off")
                                        target: qsTr("TEC off")
                                        detail: qsTr("Pump and fans cool like a normal liquid cooler.")
                                    }
                                    ModeCard {
                                        mode: "quiet"
                                        icon: "quiet"
                                        title: qsTr("Quiet")
                                        target: win.reading(backend.hasReadings, qsTr("%1 °C").arg(win.number(Math.max(28, backend.dewPoint + 2), 1)))
                                        detail: qsTr("28 °C, or 2 °C over the dew point on humid days.")
                                    }
                                    ModeCard {
                                        mode: "power"
                                        icon: "power"
                                        title: qsTr("Power")
                                        target: backend.socketInsulated ? qsTr("%1 °C").arg(win.number(backend.targetFor("power"), 0))
                                                                        : win.reading(backend.hasReadings, qsTr("%1 °C").arg(win.number(backend.dewPoint + 1, 1)))
                                        detail: backend.socketInsulated ? qsTr("23 °C with the socket insulated, below the dew point on humid days.")
                                                                         : qsTr("As cold as it can go without condensing: 1 °C over the dew point.")
                                    }
                                    ModeCard {
                                        mode: "insulated"
                                        icon: "shield"
                                        title: qsTr("Kryo")
                                        target: qsTr("%1 °C").arg(win.number(backend.targetFor("insulated"), 0))
                                        locked: !backend.socketInsulated
                                        detail: backend.socketInsulated ? qsTr("Below the dew point. Only with the socket insulated.")
                                                                         : qsTr("Tick \"Socket insulated\" below to enable it.")
                                    }
                                    ModeCard {
                                        mode: "custom"
                                        icon: "cooling"
                                        title: qsTr("Custom")
                                        target: qsTr("%1 °C").arg(win.number(backend.customTarget, 1))
                                        detail: qsTr("The temperature you choose below, held until you stop it.")
                                    }
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12
                                    Label { text: qsTr("Custom temperature"); font.bold: true }
                                    Slider {
                                        id: customSlider
                                        objectName: "customSlider"
                                        Layout.fillWidth: true
                                        from: 0
                                        to: 40
                                        stepSize: 0.5
                                        snapMode: Slider.SnapAlways
                                        value: backend.customTarget
                                        // Sent when let go, so dragging doesn't flood the board with targets.
                                        onPressedChanged: if (!pressed) backend.customTarget = value
                                        onMoved: if (!pressed) backend.customTarget = value // the keyboard
                                    }
                                    Label {
                                        objectName: "customValue"
                                        Layout.preferredWidth: 70
                                        text: qsTr("%1 °C").arg(win.number(customSlider.value, 1))
                                        font.pixelSize: 18
                                    }
                                }
                                Label {
                                    objectName: "customWarning"
                                    Layout.fillWidth: true
                                    visible: backend.hasReadings && customSlider.value < backend.dewPoint
                                    text: qsTr("%1 °C is below the dew point (%2 °C): the block and the socket will condense unless they are insulated.")
                                          .arg(win.number(customSlider.value, 1)).arg(win.number(backend.dewPoint, 1))
                                    wrapMode: Text.Wrap
                                    color: win.badColor
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 10
                                    CheckBox {
                                        objectName: "insulated"
                                        text: qsTr("Socket insulated")
                                        checked: backend.socketInsulated
                                        onToggled: backend.socketInsulated = checked
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("Remembered between runs. Untick it whenever the insulation comes off.")
                                        wrapMode: Text.Wrap
                                        color: win.dimColor
                                    }
                                }
                            }

                            // The status line and the TEC's supply sit side by side in two cards,
                            // so the text never runs into the numbers, whatever the width.
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 14
                                Card {
                                    Layout.fillHeight: true
                                    icon: "info"
                                    title: qsTr("Status")
                                    Label {
                                        objectName: "coolLine"
                                        Layout.fillWidth: true
                                        text: win.coolLine()
                                        wrapMode: Text.Wrap
                                        color: backend.cooling ? theme.accent : (backend.coolBlocker !== "" ? win.warnColor : theme.foreground)
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("The TEC turns off by itself if the pump stops, the board disconnects or OpenKryo closes. Space turns it off at any time.")
                                        wrapMode: Text.Wrap
                                        color: win.dimColor
                                    }
                                }
                                Rectangle {
                                    objectName: "tecPower"
                                    // As tall as the Status card beside it.
                                    Layout.fillHeight: true
                                    Layout.preferredWidth: 130
                                    implicitHeight: tecPowerColumn.implicitHeight + 28
                                    color: win.cardColor
                                    radius: theme.radius
                                    ColumnLayout {
                                        id: tecPowerColumn
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.margins: 14
                                        spacing: 4
                                        RowLayout {
                                            spacing: 8
                                            Glyph { name: "tec"; tint: theme.accent; size: 18 }
                                            Label { text: qsTr("TEC"); font.bold: true }
                                        }
                                        Label { text: qsTr("%1 V").arg(win.number(backend.tecVoltage, 1)); font.pixelSize: 18 }
                                        Label { text: qsTr("%1 A").arg(win.number(backend.tecCurrent, 1)); font.pixelSize: 18 }
                                    }
                                }
                            }

                            Card {
                                icon: "fan"
                                title: qsTr("Fans and pump")
                                hint: qsTr("Until you move a slider, the board runs its own curve. While the TEC is on, the fans stay at 40 % or more and the pump at 80 % or more: they carry the Peltier's heat away.")
                                PwmRow {
                                    label: qsTr("Fans")
                                    icon: "fan"
                                    sliderName: "fanSlider"
                                    percentName: "fanPwm"
                                    maxName: "fanMax"
                                    duty: backend.fanPwm
                                    rpm: backend.fanRpm
                                    low: 30
                                    fallback: 70
                                    onSetDuty: percent => backend.setFanPwm(percent)
                                }
                                PwmRow {
                                    label: qsTr("Pump")
                                    icon: "pump"
                                    sliderName: "pumpSlider"
                                    percentName: "pumpPwm"
                                    maxName: "pumpMax"
                                    duty: backend.pumpPwm
                                    rpm: backend.pumpRpm
                                    low: 50
                                    fallback: 80
                                    onSetDuty: percent => backend.setPumpPwm(percent)
                                }
                            }

                            // A fan the board can't see is worth saying in words.
                            Rectangle {
                                visible: win.online && !win.flagActive("FanControlOk")
                                Layout.fillWidth: true
                                implicitHeight: fanWarn.implicitHeight + 28
                                color: win.cardColor
                                radius: theme.radius
                                border.color: win.warnColor
                                RowLayout {
                                    id: fanWarn
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.margins: 14
                                    spacing: 12
                                    Glyph { name: "warning"; tint: win.warnColor; size: 22 }
                                    Label {
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        text: qsTr("The board doesn't see a fan on its FANS connector. Plug the radiator fans into the controller board, with their speed wire, or this slider has nothing to drive.")
                                    }
                                }
                            }
                        }
                    }

                    // 1 · Diagnostics
                    Flickable {
                        clip: true
                        contentHeight: diagPage.implicitHeight + 40
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        ColumnLayout {
                            id: diagPage
                            x: 20
                            y: 20
                            width: parent.width - 40
                            spacing: 14

                            Card {
                                objectName: "status"
                                visible: win.online
                                icon: "diagnostics"
                                title: qsTr("Status register")
                                hint: qsTr("What the board reports about itself. Green is expected on, orange is expected on but isn't, red is a problem, white is information. Hover a mark for what it means.")
                                Repeater {
                                    model: win.flagGroups
                                    delegate: ColumnLayout {
                                        id: group
                                        required property var modelData
                                        Layout.fillWidth: true
                                        spacing: 6
                                        RowLayout {
                                            spacing: 8
                                            Glyph { name: group.modelData.icon; tint: win.dimColor; size: 16 }
                                            Label { text: group.modelData.title; color: win.dimColor; font.bold: true }
                                        }
                                        Flow {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            Repeater {
                                                model: backend.flags.filter(f => group.modelData.ids.indexOf(f.id) >= 0)
                                                       .sort((x, y) => group.modelData.ids.indexOf(x.id) - group.modelData.ids.indexOf(y.id))
                                                delegate: Rectangle {
                                                    required property var modelData
                                                    readonly property color tint: win.flagTint(modelData)
                                                    implicitWidth: chipRow.implicitWidth + 20
                                                    implicitHeight: chipRow.implicitHeight + 12
                                                    radius: Math.min(4, theme.radius)
                                                    color: "transparent"
                                                    border.color: tint
                                                    border.width: 1
                                                    ToolTip.visible: chipHover.hovered && (win.flagHints[modelData.id] || "") !== ""
                                                    ToolTip.text: win.flagHints[modelData.id] || ""
                                                    ToolTip.delay: 300
                                                    HoverHandler { id: chipHover }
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
                            }

                            Card {
                                icon: "info"
                                title: qsTr("Device")
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12
                                    Button {
                                        Material.accent: win.buttonColor
                                        objectName: "resetBoard"
                                        text: qsTr("Restart the Cryo board")
                                        enabled: win.online
                                        Material.roundedScale: theme.radius
                                        onClicked: resetConfirm.open()
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        color: win.dimColor
                                        text: qsTr("Turns the TEC off and restarts the board's firmware. It answers again a few seconds later.")
                                    }
                                }
                                Label {
                                    objectName: "versions"
                                    visible: backend.hwVersion !== ""
                                    Layout.fillWidth: true
                                    text: qsTr("ML360 Sub-Zero Board · rev. %1 · Firmware %2").arg(backend.hwVersion).arg(backend.fwVersion)
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: backend.devicePath !== "" ? qsTr("Port %1").arg(backend.devicePath) : qsTr("No port open")
                                    color: win.dimColor
                                }
                            }
                        }
                    }

                    // 2 · Log
                    Item {
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 20
                            spacing: 12

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10
                                Glyph { name: "log"; tint: theme.accent; size: 20 }
                                Label {
                                    objectName: "logSummary"
                                    text: qsTr("%Ln disconnections", "", win.disconnectCount)
                                    font.bold: true
                                    color: win.disconnectCount > 0 ? win.badColor : theme.foreground
                                }
                                Item { Layout.fillWidth: true }
                                Label {
                                    objectName: "exportResult"
                                    id: exportResult
                                    color: win.dimColor
                                }
                                Button {
                                    Material.accent: win.buttonColor
                                    objectName: "exportLog"
                                    text: qsTr("Export…")
                                    icon.source: "qrc:/icons/export.svg"
                                    enabled: backend.events.length > 0
                                    Material.roundedScale: theme.radius
                                    onClicked: exportDialog.open()
                                }
                                Button {
                                    Material.accent: win.buttonColor
                                    objectName: "clearLog"
                                    text: qsTr("Clear log…")
                                    enabled: backend.events.length > 0
                                    Material.roundedScale: theme.radius
                                    onClicked: clearConfirm.open()
                                }
                                Label {
                                    Layout.maximumWidth: 420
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
                                    ScrollBar.vertical: ScrollBar {}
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

                    // 3 · Bench tests
                    Flickable {
                        clip: true
                        contentHeight: testsPage.implicitHeight + 40
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        ColumnLayout {
                            id: testsPage
                            x: 20
                            y: 20
                            width: parent.width - 40
                            spacing: 14

                            Card {
                                icon: "warning"
                                title: qsTr("Bench tests")
                                hint: qsTr("For a block outside the PC. These hold a fixed temperature without following the dew point, so below it the plate gets wet. Keep it away from anything electrical.")
                                Flow {
                                    Layout.fillWidth: true
                                    spacing: 10
                                    Repeater {
                                        model: [
                                            { target: 0, timed: true, name: "cool0" },
                                            { target: 10, timed: false, name: "hold10" },
                                            { target: 20, timed: false, name: "hold20" },
                                            { target: 30, timed: false, name: "hold30" }
                                        ]
                                        delegate: Button {
                                            Material.accent: win.buttonColor
                                            required property var modelData
                                            objectName: modelData.name
                                            text: modelData.timed ? qsTr("Test %1 °C · 2 min").arg(modelData.target) : qsTr("Hold %1 °C").arg(modelData.target)
                                            enabled: !backend.cooling && backend.coolBlocker === ""
                                            highlighted: backend.coolMode === "test" && backend.coolTarget === modelData.target
                                            Material.roundedScale: theme.radius
                                            onClicked: backend.startCooling(modelData.target, modelData.timed)
                                        }
                                    }
                                    Button {
                                        Material.accent: win.buttonColor
                                        objectName: "coolStop"
                                        text: qsTr("Stop cooling")
                                        enabled: backend.cooling
                                        Material.roundedScale: theme.radius
                                        onClicked: backend.stopCooling()
                                    }
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: win.coolLine()
                                    wrapMode: Text.Wrap
                                    color: backend.cooling ? theme.accent : win.dimColor
                                }
                            }
                        }
                    }

                    // 4 · Options
                    Flickable {
                        clip: true
                        contentHeight: optionsPage.implicitHeight + 40
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        ColumnLayout {
                            id: optionsPage
                            x: 20
                            y: 20
                            width: parent.width - 40
                            spacing: 14

                            Card {
                                icon: "settings"
                                title: qsTr("Options")
                                Switch {
                                    objectName: "autostart"
                                    text: qsTr("Start with the system")
                                    checked: options.autostart
                                    onToggled: options.autostart = checked
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("OpenKryo opens when you log in. With the tray icon on, it starts in the tray.")
                                    wrapMode: Text.Wrap
                                    color: win.dimColor
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12
                                    Label {
                                        text: qsTr("Mode when the system starts")
                                    }
                                    ComboBox {
                                        id: startupMode
                                        objectName: "startupMode"
                                        Layout.preferredWidth: 200
                                        Material.roundedScale: theme.radius
                                        textRole: "text"
                                        valueRole: "value"
                                        // Kryo is offered only with the socket insulated, as on the Cooling page.
                                        model: [
                                            { value: "off", text: qsTr("Off") },
                                            { value: "quiet", text: qsTr("Quiet") },
                                            { value: "power", text: qsTr("Power") },
                                            { value: "insulated", text: qsTr("Kryo") },
                                            { value: "custom", text: qsTr("Custom") }
                                        ].filter(m => m.value !== "insulated" || backend.socketInsulated || options.startupMode === "insulated")
                                        // Looked up in the model itself: indexOfValue() finds nothing until the list
                                        // is complete, which left it on "Off" whatever was saved.
                                        currentIndex: Math.max(0, model.findIndex(m => m.value === options.startupMode))
                                        onActivated: options.startupMode = currentValue
                                    }
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("The service sets this mode as soon as the board is ready after the computer starts. It does not depend on the window.")
                                    wrapMode: Text.Wrap
                                    color: win.dimColor
                                }
                                Switch {
                                    objectName: "tray"
                                    text: qsTr("Icon in the tray")
                                    checked: options.tray
                                    onToggled: options.tray = checked
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("An icon in the bar with the cooling state and a quick menu. Quit from its menu or with Ctrl+Q.")
                                    wrapMode: Text.Wrap
                                    color: win.dimColor
                                }
                                Switch {
                                    objectName: "closeToTray"
                                    text: qsTr("Close to the tray")
                                    checked: options.closeToTray
                                    onToggled: options.closeToTray = checked
                                }
                                Switch {
                                    objectName: "minimizeToTray"
                                    text: qsTr("Minimize to the tray")
                                    checked: options.minimizeToTray
                                    onToggled: options.minimizeToTray = checked
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Closing or minimizing the window hides it in the tray instead of quitting. Both turn the tray icon on.")
                                    wrapMode: Text.Wrap
                                    color: win.dimColor
                                }
                                Switch {
                                    objectName: "notices"
                                    text: qsTr("Desktop notices")
                                    checked: options.notices
                                    onToggled: options.notices = checked
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("A notice when the board disconnects, the cold plate goes below the dew point while cooling, or the CPU passes 90 °C.")
                                    wrapMode: Text.Wrap
                                    color: win.dimColor
                                }
                            }

                            Card {
                                icon: "export"
                                title: qsTr("Updates")
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12
                                    Button {
                                        Material.accent: win.buttonColor
                                        objectName: "checkUpdates"
                                        text: qsTr("Check for updates")
                                        enabled: options.updateStatus !== "checking"
                                        Material.roundedScale: theme.radius
                                        onClicked: options.checkUpdates()
                                    }
                                    Button {
                                        objectName: "installUpdate"
                                        visible: options.updateStatus === "available" || options.updateStatus === "installing"
                                        text: qsTr("Install %1").arg(options.latestVersion)
                                        enabled: options.updateStatus === "available"
                                        highlighted: true
                                        Material.roundedScale: theme.radius
                                        onClicked: options.installUpdate()
                                    }
                                    Label {
                                        objectName: "updateStatus"
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        color: options.updateStatus === "available" ? win.goodColor
                                             : options.updateStatus === "failed" ? win.warnColor : win.dimColor
                                        text: options.updateStatus === "checking" ? qsTr("Checking…")
                                            : options.updateStatus === "latest" ? qsTr("You have the latest version (%1).").arg(Qt.application.version)
                                            : options.updateStatus === "available" ? qsTr("Version %1 is available. Installing it restarts the service: the TEC is off for about 20 seconds, then choose the mode again.").arg(options.latestVersion)
                                            : options.updateStatus === "installing" ? qsTr("Downloading and building %1… OpenKryo reopens by itself when it is done.").arg(options.latestVersion)
                                            : options.updateStatus === "installFailed" ? qsTr("The update failed:") + "\n" + options.updateLog
                                            : options.updateStatus === "failed" ? qsTr("Couldn't reach GitHub. Check the connection and the gh login.")
                                            : qsTr("Installed: version %1").arg(Qt.application.version)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: resetConfirm
        objectName: "resetConfirm"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: qsTr("Restart the Cryo board?")
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: backend.resetBoard()
        ColumnLayout {
          Label {
            Layout.preferredWidth: 380
            wrapMode: Text.Wrap
            text: backend.cooling ? qsTr("Cooling is on: the TEC turns off first. Choose the mode again once the board is back.")
                                  : qsTr("The board disconnects for a few seconds and comes back on its own.")
          }
        }
    }

    Dialog {
        id: clearConfirm
        objectName: "clearConfirm"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: qsTr("Clear the log?")
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: {
            backend.clearLog()
            exportResult.text = ""
        }
        Label {
            width: 380
            wrapMode: Text.Wrap
            text: qsTr("Every connection event is deleted, also from the file the service keeps. Export it first if you want a copy.")
        }
    }

    Dialog {
        id: quitConfirm
        objectName: "quitConfirm"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: qsTr("Quit OpenKryo?")
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: Qt.quit()
        ColumnLayout {
          Label {
            Layout.preferredWidth: 380
            wrapMode: Text.Wrap
            text: backend.cooling ? qsTr("Cooling is on: quitting turns the TEC off.")
                                  : qsTr("OpenKryo stops watching the board until you open it again.")
          }
        }
    }

    FileDialog {
        id: exportDialog
        fileMode: FileDialog.SaveFile
        defaultSuffix: "tsv"
        nameFilters: [qsTr("Tab-separated text (*.tsv)")]
        selectedFile: "openkryo-log-" + Qt.formatDateTime(new Date(), "yyyy-MM-dd_HHmm") + ".tsv"
        onAccepted: exportResult.text = backend.exportLog(selectedFile) ? qsTr("Exported") : qsTr("Couldn't write the file")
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
                    { keys: "1 – 5", action: qsTr("Go to a section") },
                    { keys: "L", action: qsTr("Show or hide the log") },
                    { keys: "Space", action: qsTr("Turn the TEC off") },
                    { keys: "Esc", action: qsTr("Back to the overview") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Ctrl+Q", action: qsTr("Quit") }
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
