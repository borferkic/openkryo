# OpenKryo

<img src="docs/screenshots/resumen.png" alt="OpenKryo's overview with live readings from the Cryo board" width="560">

Linux app for the Cooler Master ML360 Sub-Zero / Intel Cryo Cooling controller (USB `2fe3:0100`,
the "GEN2 TEC CONTROL" board). It watches the board and the PC's temperatures, runs the TEC in
daily cooling modes that follow the dew point, and controls the fans and the pump. No Windows,
no Intel Cryo app. Built in C++ and Qt Quick the way Omarchy's own apps are, with a bar widget
for Omarchy.

> **Status.** Version 1.0.5. Developed on one ML360 Sub-Zero board (hardware 2, firmware
> 28-A1-00-00). Reading the board, the reset, turning the TEC on and off and holding a set point
> are verified on hardware. Fan and pump speed control use the protocol's write calls but have had
> less testing, and the TEC voltage and current scale is not calibrated. The protocol was worked
> out by observation and from
> [cryo-cooler-controller](https://github.com/juvgrfunex/cryo-cooler-controller). Unofficial, not
> affiliated with Intel or Cooler Master.

## What it does

- **Overview.** CPU, motherboard and Cryo board temperatures, humidity, dew point, TEC
  temperature, fan and pump speed, and how far the cold plate is from the dew point.
- **Cooling modes.**
  - **Off:** the pump and fans cool like an ordinary liquid cooler.
  - **Quiet:** 28 °C, or 2 °C over the dew point on humid days.
  - **Power:** 1 °C over the dew point.
  - **Insulated power:** 18 °C, below the dew point, so only with the socket insulated.

  The modes follow the dew point on their own, so switching modes only moves the target.
- **Fans and pump.** Sliders and a Maximum button. While the TEC is on, the fans stay at 40 % or
  more and the pump at 80 % or more.
- **Safety.** The TEC turns off by itself when the pump stops, the board disconnects or OpenKryo
  quits.
- **Diagnostics.** The board's status register, grouped (power supply, TEC and control, sensors,
  fans and pump, communication), the hardware and firmware versions, and a button that restarts
  the board.
- **Log.** Connections, disconnections and resets, exported to `.tsv` on request.
- **Bench tests.** 0 °C for two minutes, and holds at 10, 20 and 30 °C, for a block outside the PC.
- **Options.**
  - start with the system;
  - a tray icon with a quick menu;
  - close or minimize to the tray;
  - desktop notices (board disconnected, below the dew point, CPU over 90 °C);
  - check for updates.
- **Bar widget.** The mode's symbol (moon, bolt, snowflake) and the TEC temperature in the
  Omarchy bar. Right click picks a cooling mode.
- English, Spanish and Danish, following Omarchy's language and theme live.

| Diagnostics | Log |
| --- | --- |
| <img src="docs/screenshots/diagnostico.png" width="380"> | <img src="docs/screenshots/registro.png" width="380"> |

| Bench tests | Options |
| --- | --- |
| <img src="docs/screenshots/pruebas.png" width="380"> | <img src="docs/screenshots/opciones.png" width="380"> |

## Requirements

- Qt 6 (Quick, Quick Controls 2, Widgets, Svg, DBus, Network) and CMake.
- The board's USB cable and its 12 V PCIe power connected, with the coolant loop running.
- A udev rule so your user can open the board's serial port:

      sudo cp share/70-openkryo.rules /etc/udev/rules.d/
      sudo udevadm control --reload && sudo udevadm trigger

## Install

    bin/build
    bin/test
    cmake --install build --prefix ~/.local

That installs `openkryo`, its launcher entry and its icon.

The bar widget:

    cp -r omarchy-plugin/borizilla.openkryo ~/.config/omarchy/plugins/
    omarchy bar put borizilla.openkryo --section right

## Usage

| Input | Action |
| --- | --- |
| `1` – `5` | Overview / Diagnostics / Log / Bench tests / Options |
| `L` | Show or hide the log |
| `Space` | Turn the TEC off |
| `Esc` | Back to the overview |
| `?` | Shortcuts |
| `Ctrl+Q` | Quit |
| Left click on the bar widget | Open OpenKryo |
| Right click on the bar widget | Pick a cooling mode |

From a terminal:

| Command | Action |
| --- | --- |
| `openkryo` | Open the window, or show the one already open |
| `openkryo --mode quiet` | Set the mode in the running window (`off`, `quiet`, `power`, `insulated`) |
| `openkryo --section 1` | Open a section (0 to 4) |
| `openkryo daemon` | Watch the board and keep the log, without a window |

Only one OpenKryo runs at a time: two clients on the same port take each other's replies.

## How it works

The board is a USB CDC serial device (115200 8N1). Every request and reply is an 8-byte frame:
`0xAA`, an op code, four data bytes and a CRC16/XMODEM. The reply's op is the request's plus 127.
OpenKryo polls only heartbeats for the first few seconds after the board appears, because a board
that is still booting resets again on a burst of reads. A board that comes up without
`BoardInit` gets a `RESET_BOARD`, which brings up its 12 V, TEC, fan and pump headers.

Each mode sends a set point offset relative to the dew point (op `0x14`), the PID constants, and
TEC enable (op `0x18`), and resends the offset when the dew point moves. CPU and motherboard
temperatures come from Linux hwmon (`coretemp`, and the Super I/O chip or ACPI).

The bar widget reads `$XDG_RUNTIME_DIR/openkryo/status.json`, which OpenKryo rewrites as the
readings change. Nothing is sent to the network, except the update check, which asks GitHub for
this repository's tags through your `gh` login.

## Safety

- Never turn the TEC on without the coolant loop running.
- Below the dew point the cold plate condenses. Insulated power, and bench tests below the dew
  point, are only for an insulated socket or a block outside the PC.

## Remove

    rm ~/.local/bin/openkryo ~/.local/share/applications/openkryo.desktop
    rm ~/.local/share/icons/hicolor/scalable/apps/openkryo.svg ~/.local/lib/udev/rules.d/70-openkryo.rules
    rm -r ~/.local/share/licenses/openkryo
    rm -r ~/.config/omarchy/plugins/borizilla.openkryo
    sudo rm /etc/udev/rules.d/70-openkryo.rules

and, if you turned on "Start with the system", `~/.config/autostart/openkryo.desktop`.

## License

MIT, see [LICENSE](LICENSE).
