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
  readonly property color iconColor: !running ? Commons.Color.muted
                                   : !online || belowDew ? Commons.Color.urgent
                                   : nearDew ? Commons.Color.warning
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
    // Left opens OpenKryo (a running one shows its window); right offers the cooling modes.
    onClicked: function(mouseEvent) {
      if (!root.bar)
        return
      if (mouseEvent.button === Qt.RightButton) {
        root.bar.hideTooltip(root)
        root.popupOpen = !root.popupOpen
      } else {
        root.bar.run("openkryo")
      }
    }
  }

  property bool popupOpen: false
  function close() { popupOpen = false }

  readonly property bool canCool: online && status.canCool === true
  readonly property bool insulatedOk: online && status.socketInsulated === true
  readonly property var modes: [
    { id: "off", icon: iconOff, enabled: online },
    { id: "quiet", icon: iconQuiet, enabled: canCool },
    { id: "power", icon: iconPower, enabled: canCool },
    { id: "insulated", icon: iconOff, enabled: canCool && insulatedOk },
    { id: "custom", icon: iconPower, enabled: canCool }
  ]

  Ui.PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(250))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)

    Column {
      id: column
      width: parent.width
      spacing: Style.space(2)

      Text {
        textFormat: Text.PlainText
        text: strings.t("menu.title")
        color: Commons.Color.popups.text
        opacity: 0.7
        font.family: Style.font.family
        font.pixelSize: Style.font.bodySmall
        bottomPadding: Style.space(4)
      }
      Repeater {
        model: root.modes
        delegate: Rectangle {
          id: item
          required property var modelData
          readonly property bool current: root.online && root.mode === modelData.id
          width: column.width
          height: Style.space(34)
          radius: Style.space(6)
          color: itemMouse.containsMouse && modelData.enabled ? Commons.Color.menu.selectedBackground : "transparent"
          opacity: modelData.enabled ? 1 : 0.4
          Row {
            anchors.verticalCenter: parent.verticalCenter
            x: Style.space(8)
            spacing: Style.space(10)
            Text {
              textFormat: Text.PlainText
              text: item.modelData.icon
              color: item.current ? Commons.Color.accent : Commons.Color.popups.text
              font.family: Style.font.family
              font.pixelSize: Style.font.body
            }
            Text {
              textFormat: Text.PlainText
              text: strings.t("menu." + item.modelData.id)
                    + (item.modelData.id === "custom" && typeof root.status?.customTarget === "number"
                       ? " · " + root.fmt(root.status.customTarget, 1) + "°" : "")
              color: item.current ? Commons.Color.accent : Commons.Color.popups.text
              font.family: Style.font.family
              font.pixelSize: Style.font.body
              font.bold: item.current
            }
          }
          MouseArea {
            id: itemMouse
            anchors.fill: parent
            hoverEnabled: true
            enabled: item.modelData.enabled
            cursorShape: Qt.PointingHandCursor
            onClicked: {
              root.bar.run("openkryo --mode " + item.modelData.id)
              root.close()
            }
          }
        }
      }
      Text {
        visible: root.running && !root.insulatedOk
        width: column.width
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        text: strings.t("menu.insulatedHint")
        color: Commons.Color.popups.text
        opacity: 0.6
        font.family: Style.font.family
        font.pixelSize: Style.font.bodySmall
        topPadding: Style.space(4)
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
