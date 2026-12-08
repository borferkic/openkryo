import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui as Ui

// The Cryo cooler at a glance: the mode's symbol and the TEC temperature.
// OpenKryo writes $XDG_RUNTIME_DIR/openkryo/status.json; a missing or stale file means it isn't running.
Ui.BarWidget {
  id: root
  moduleName: "borizilla.openkryo"

  Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  readonly property string statusPath: (Quickshell.env("XDG_RUNTIME_DIR") || "/tmp") + "/openkryo/status.json"

  readonly property string iconOff: String.fromCodePoint(0xf0717)    // md-snowflake
  readonly property string iconQuiet: String.fromCodePoint(0xf0594)  // md-weather_night
  readonly property string iconPower: String.fromCodePoint(0xf140b)  // md-lightning_bolt
  readonly property string iconAlert: String.fromCodePoint(0xf0028)  // md-alert_circle
  readonly property string iconOpen: String.fromCodePoint(0xf040a)   // md-play

  property var status: null
  property real now: Date.now() / 1000

  readonly property bool running: status !== null && now - Number(status.updated || 0) < 15
  readonly property bool online: running && status.state === "online"
  readonly property bool cooling: online && status.cooling === true
  readonly property string mode: online ? String(status.mode || "off") : "off"
  readonly property bool hasTec: online && typeof status.tec === "number"
  readonly property bool nearDew: cooling && typeof status.dewMargin === "number" && status.dewMargin < 2
  readonly property bool belowDew: cooling && typeof status.dewMargin === "number" && status.dewMargin < 0

  function parse(text) {
    try {
      const value = JSON.parse(String(text).slice(0, 4096))
      root.status = (value && typeof value === "object") ? value : null
    } catch (e) {
      root.status = null
    }
  }
  function fmt(v, dec) { return Commons.I18n.formatNumber(v, dec) }

  FileView {
    id: file
    path: root.statusPath
    watchChanges: true
    printErrors: false
    onFileChanged: reload()
    onLoaded: root.parse(text())
    onLoadFailed: root.status = null
  }
  // Reloads now and then too, in case inotify misses the atomic replace, and ages the status.
  Timer {
    interval: 5000; running: true; repeat: true
    onTriggered: { root.now = Date.now() / 1000; file.reload() }
  }

  readonly property string icon: !running ? iconOff
                               : !online ? iconAlert
                               : mode === "quiet" ? iconQuiet
                               : mode === "power" ? iconPower
                               : iconOff
  // Blue in Kryo so the bar tells it apart; red only for a real dew risk (not in Kryo).
  readonly property color iconColor: !running ? Commons.Color.muted
                                   : !online || dewRisk ? Commons.Color.urgent
                                   : dewWarn ? Commons.Color.warning
                                   : cooling && insulatedMode ? coldColor
                                   : cooling ? Commons.Color.accent
                                   : Commons.Color.foreground
  readonly property string label: !running ? "—"
                                : !online ? strings.t("offline")
                                : cooling && hasTec ? fmt(status.tec, 0) + "°"
                                : strings.t("off")

  implicitWidth: row.implicitWidth + Style.space(16)
  implicitHeight: barSize

  Row {
    id: row
    anchors.centerIn: parent
    spacing: Style.space(6)
    Text {
      textFormat: Text.PlainText
      color: root.iconColor
      font.family: Style.font.family
      font.pixelSize: Style.font.bodySmall
      text: root.icon
    }
    Text {
      textFormat: Text.PlainText
      color: Commons.Color.foreground
      font.family: Style.font.family
      font.pixelSize: Style.font.bodySmall
      font.features: { "tnum": 1 }
      text: root.label
    }
  }

  MouseArea {
    id: mouse
    anchors.fill: parent
    hoverEnabled: true
    acceptedButtons: Qt.LeftButton | Qt.RightButton
    onEntered: if (root.bar && !root.popupOpen) root.bar.showTooltip(root, root.tooltipText)
    onExited: if (root.bar) root.bar.hideTooltip(root)
    // Left opens the menu; right opens OpenKryo (a running one shows its window).
    onClicked: function(mouseEvent) {
      if (!root.bar)
        return
      if (mouseEvent.button === Qt.RightButton) {
        root.close()
        root.bar.run("openkryo")
      } else {
        root.bar.hideTooltip(root)
        root.popupOpen = !root.popupOpen
      }
    }
  }

  property bool popupOpen: false
  function close() { popupOpen = false }

  readonly property bool canCool: online && status.canCool === true
  readonly property bool insulatedOk: online && status.socketInsulated === true
  readonly property var modes: [
    { id: "off", enabled: online },
    { id: "quiet", enabled: canCool },
    { id: "power", enabled: canCool },
    { id: "insulated", enabled: canCool && insulatedOk }
  ]
  function setMode(id) { root.bar.run("openkryo --mode " + id); root.close() }

  // Header subtitle: the mode and whether it is cooling.
  readonly property string heroSubtitle: !running ? strings.t("hero.notRunning")
    : !online ? strings.t("tooltip.offline")
    : strings.t("menu." + mode) + (cooling ? " · " + strings.t("hero.cooling") : "")
  // Power aislado is meant to go below the dew point, so that is only a risk in the other modes.
  readonly property bool insulatedMode: mode === "insulated"
  readonly property bool dewRisk: belowDew && !insulatedMode
  readonly property bool dewWarn: nearDew && !belowDew && !insulatedMode
  readonly property color coldColor: "#33b5ff" // Borizilla theme blue: cold
  // The margin turns red whenever it goes below the dew point, Kryo included.
  readonly property color marginColor: belowDew ? Commons.Color.urgent : nearDew ? Commons.Color.warning : coldColor
  readonly property color heroColor: !running ? Commons.Color.muted
                                   : !online || dewRisk ? Commons.Color.urgent
                                   : dewWarn ? Commons.Color.warning
                                   : cooling ? coldColor
                                   : Commons.Color.popups.text

  component Caption: Text {
    textFormat: Text.PlainText
    color: Commons.Color.popups.text
    opacity: 0.7
    font.family: Style.font.family
    font.pixelSize: Style.font.bodySmall
  }

  // Menu in the same format as the Bose, Agents and Minilla panels.
  Ui.PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(340))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)

    Column {
      id: column
      width: parent.width
      spacing: Style.space(8)

      // Header: big icon, title, caps subtitle, TEC temperature on the right.
      Item {
        width: parent.width
        implicitHeight: Math.max(heroIcon.implicitHeight, heroText.implicitHeight)

        Text {
          id: heroIcon
          anchors.left: parent.left
          anchors.verticalCenter: parent.verticalCenter
          width: Style.space(52)
          horizontalAlignment: Text.AlignHCenter
          textFormat: Text.PlainText
          text: root.icon
          color: root.heroColor
          font.family: Style.font.family
          font.pixelSize: Style.space(40)
        }
        Column {
          id: heroText
          anchors.left: heroIcon.right
          anchors.leftMargin: Style.space(14)
          anchors.right: heroValue.left
          anchors.rightMargin: Style.space(8)
          anchors.verticalCenter: parent.verticalCenter
          spacing: Style.space(2)
          Text {
            width: parent.width
            textFormat: Text.PlainText
            text: "OpenKryo"
            color: Commons.Color.popups.text
            font.family: Style.font.family
            font.pixelSize: Style.font.title
            font.bold: true
            elide: Text.ElideRight
          }
          Text {
            width: parent.width
            textFormat: Text.PlainText
            text: root.heroSubtitle.toUpperCase()
            color: Qt.darker(Commons.Color.popups.text, 1.4)
            font.family: Style.font.family
            font.pixelSize: Style.font.caption
            font.bold: true
            font.letterSpacing: 1.2
            elide: Text.ElideRight
          }
        }
        Text {
          id: heroValue
          anchors.right: parent.right
          anchors.verticalCenter: parent.verticalCenter
          visible: root.hasTec
          textFormat: Text.PlainText
          text: root.hasTec ? root.fmt(root.status.tec, 1) + "°" : ""
          color: root.heroColor
          font.family: Style.font.family
          font.pixelSize: Style.font.title
          font.bold: true
          font.features: { "tnum": 1 }
        }
      }

      // Readings that used to live only in the tooltip.
      Row {
        visible: root.online
        spacing: Style.space(22)
        topPadding: Style.space(8)
        bottomPadding: Style.space(6)
        Caption {
          visible: typeof root.status?.cpu === "number"
          text: strings.t("data.cpu").arg(root.fmt(root.status?.cpu ?? 0, 0))
        }
        Caption {
          visible: typeof root.status?.dewPoint === "number"
          text: strings.t("data.dew").arg(root.fmt(root.status?.dewPoint ?? 0, 1))
        }
        Caption {
          visible: root.cooling && typeof root.status?.dewMargin === "number"
          text: strings.t("data.margin").arg((root.status?.dewMargin >= 0 ? "+" : "") + root.fmt(root.status?.dewMargin ?? 0, 1))
          color: root.marginColor
          opacity: 1
          font.bold: true
        }
      }

      Caption { text: strings.t("menu.title"); topPadding: Style.space(4) }

      // Modes as joined buttons, like wtfast-sync and Minilla.
      Row {
        id: segments
        width: parent.width
        Repeater {
          model: root.modes
          Ui.Button {
            required property var modelData
            width: segments.width / root.modes.length
            horizontalPadding: 0
            text: strings.t("menu." + modelData.id)
            bordered: true
            selected: root.online && root.mode === modelData.id
            foreground: Commons.Color.popups.text
            enabled: modelData.enabled
            opacity: enabled ? 1 : 0.4
            onClicked: root.setMode(modelData.id)
          }
        }
      }
      // Custom gets its own row: it carries its target temperature.
      Ui.Button {
        width: parent.width
        text: strings.t("menu.custom")
              + (typeof root.status?.customTarget === "number" ? " · " + root.fmt(root.status.customTarget, 1) + "°" : "")
        bordered: true
        selected: root.online && root.mode === "custom"
        foreground: Commons.Color.popups.text
        enabled: root.canCool
        opacity: enabled ? 1 : 0.4
        onClicked: root.setMode("custom")
      }

      // Warnings only when they apply.
      Text {
        visible: root.dewRisk || root.dewWarn
        width: parent.width
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        text: root.iconAlert + "  " + strings.t(root.dewRisk ? "tooltip.belowDew" : "warn.nearDew")
        color: root.marginColor
        font.family: Style.font.family
        font.pixelSize: Style.font.bodySmall
        font.bold: true
      }
      Caption {
        visible: root.running && root.canCool && !root.insulatedOk
        width: parent.width
        wrapMode: Text.Wrap
        text: strings.t("menu.insulatedHint")
        opacity: 0.6
      }

      Item { width: 1; height: Style.space(4) }
      // Big button to open the app.
      Ui.Button {
        width: parent.width
        iconText: root.iconOpen
        text: strings.t("menu.open")
        bordered: true
        fontSize: Style.font.subtitle
        verticalPadding: Style.space(10)
        foreground: Commons.Color.popups.text
        onClicked: { root.close(); root.bar.run("openkryo") }
      }
    }
  }

  readonly property bool tooltipHovered: mouse.containsMouse
  readonly property string tooltipText: {
    if (!running)
      return strings.t("tooltip.notRunning")
    const lines = [strings.t("mode." + mode)]
    if (!online)
      lines[0] = strings.t("tooltip.offline")
    if (hasTec)
      lines.push(strings.t("tooltip.tec").arg(fmt(status.tec, 1)))
    if (online && typeof status.dewPoint === "number")
      lines.push(strings.t("tooltip.dew").arg(fmt(status.dewPoint, 1)))
    if (typeof status.cpu === "number")
      lines.push(strings.t("tooltip.cpu").arg(fmt(status.cpu, 0)))
    if (belowDew)
      lines.push(strings.t("tooltip.belowDew"))
    lines.push(strings.t("tooltip.click"))
    lines.push(strings.t("tooltip.rightClick"))
    return lines.join("\n")
  }
}
