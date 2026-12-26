<div align="center">
  <img width="96" height="96" alt="OpenKryo icon" src="docs/images/icon-256.png" />

  <h1>OpenKryo</h1>

  <img src="https://img.shields.io/badge/Platform-Linux%20%7C%20Windows-1793D1?style=flat-square" alt="Platform: Linux / Windows" />
  <img src="https://img.shields.io/badge/Qt-6-41CD52?style=flat-square&logo=qt&logoColor=white" alt="Qt 6" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-blue?style=flat-square" alt="License: MIT" /></a>
  <br />
  <a href="https://paypal.me/borissdk"><img src="https://img.shields.io/badge/Donate-PayPal-00457C?style=flat-square&logo=paypal&logoColor=white" alt="Donate with PayPal" /></a>
  <a href="https://patreon.com/borissdk"><img src="https://img.shields.io/badge/Support-Patreon-F96854?style=flat-square&logo=patreon&logoColor=white" alt="Support on Patreon" /></a>

  <p><a href="#english">English</a> | <a href="#espanol">Español</a></p>
</div>

<a id="english"></a>

**A Linux and Windows app for the Cooler Master ML360 Sub-Zero / Intel Cryo Cooling controller: it watches the board and the PC's temperatures, runs the TEC in cooling modes that follow the dew point, and controls the fans and the pump, without the Intel Cryo app.**

Latest release: `1.5.1`, for Linux and Windows. Download it from [Releases](https://github.com/borferkic/openkryo/releases): `openkryo-<version>-linux-x86_64.tar.gz` or `openkryo-<version>-windows-x64-setup.exe`.

<div align="center">
  <img alt="Overview with live readings from the Cryo board" src="docs/images/overview.png" width="520" />
  <br />
  <img alt="OpenKryo widget in the Omarchy bar" src="docs/images/bar-widget.png" />
</div>

---

## Features

- **Readings**
  - CPU load and temperature, motherboard temperature (only on Linux), and the Cryo board's own temperature, humidity, dew point, TEC temperature, fan and pump speed.
  - How far the cold plate is from the dew point, in green, orange or red.
- **Cooling modes**
  - `Off`: the pump and fans cool like an ordinary liquid cooler.
  - `Quiet`: 28 °C, or 2 °C over the dew point on humid days.
  - `Power`: 1 °C over the dew point.
  - `Kryo`: 15 °C; with it ticked, `Power` holds 23 °C, below the dew point, available only after ticking `Socket insulated`.
  - The modes follow the dew point on their own; switching modes keeps the TEC on and only moves its target.
- **Fans and pump**
  - Speed sliders and a `Maximum` button.
  - While the TEC is on, the fans stay at 40 % or more and the pump at 80 % or more.
- **Safety**
  - The TEC turns off by itself when the pump stops, the board disconnects or OpenKryo quits.
  - Bench tests (0 °C for two minutes, holds at 10, 20 and 30 °C) for a block outside the PC.
- **Diagnostics and log**
  - The board's status register grouped by power supply, TEC and control, sensors, fans and pump, and communication, with a tooltip for each mark.
  - `Restart the Cryo board`, with a confirmation.
  - A log of connections, disconnections and resets, with `Export…` to `.tsv`.
- **Desktop integration**
  - Omarchy bar widget: the mode's symbol (moon, bolt, snowflake) and the TEC temperature; left click opens OpenKryo, right click picks a cooling mode.
  - Tray icon with a quick menu: modes, fans and pump at maximum, `Turn the TEC off now`, `Restart the Cryo board…`, and `Quit OpenKryo…` with a confirmation.
  - `Start with the system`, `Close to the tray`, `Minimize to the tray` and desktop notices (board disconnected, below the dew point, CPU over 90 °C).
  - `Mode when the system starts`: the service sets that mode (Quiet, Power, Kryo or Custom) as soon as the board is ready after boot, with or without the window.
  - `Check for updates` against this repository's releases, without a GitHub account.
  - Single instance: opening it again shows the window already open.
  - English, Spanish and Danish, following Omarchy's language and theme live.

## Screenshots

**Sections**

| Diagnostics | Log |
|---|---|
| ![Diagnostics with the status register grouped by category](docs/images/diagnostics.png) | ![Connection log with export](docs/images/log.png) |

| Bench tests | Options |
|---|---|
| ![Bench tests with fixed temperatures](docs/images/bench-tests.png) | ![Options with tray, autostart and update check](docs/images/options.png) |

## Quick start

1. Install the udev rule so your user can open the board's port (see Build and run).
2. Build and install OpenKryo, then open it from the app launcher.
3. Connect the board's USB cable and its 12 V PCIe power, with the coolant loop running.
4. Pick a cooling mode in `Overview`, or right click the bar widget.

On Windows: download `openkryo-<version>-windows-x64-setup.exe` from [Releases](https://github.com/borferkic/openkryo/releases) and run it. It needs no udev rule; it finds the board's COM port by its USB id.

> [!IMPORTANT]
> Never turn the TEC on without the coolant loop running. Below the dew point the cold plate condenses:
> `Kryo` and bench tests below the dew point are only for an insulated socket or a block outside the PC.

> [!NOTE]
> Developed on one ML360 Sub-Zero board (hardware 2, firmware 28-A1-00-00). Reading the board, the reset and
> holding a set point are verified on hardware; fan and pump speed control have had less testing, and the TEC
> voltage and current scale is not calibrated. Unofficial, not affiliated with Intel or Cooler Master.

## Requirements

- Linux with Qt 6 (Quick, Quick Controls 2, Widgets, Svg, DBus, Network) and CMake. The bar widget needs Omarchy.
- Or Windows 10/11 x64: the installer already carries Qt.
- The Intel Cryo Cooling controller (USB `2fe3:0100`, "GEN2 TEC CONTROL") with its 12 V PCIe power connected.

## How it works

```text
┌──────────────────────────────────────────────────────────────────┐
│        Cryo board — USB CDC serial /dev/ttyACM*, 115200 8N1      │
└───────────────────────────────┬──────────────────────────────────┘
                                ▼
┌──────────────────────────────────────────────────────────────────┐
│ CryoPort — 8-byte frames: 0xAA, op, 4 data bytes, CRC16/XMODEM   │
│ Resyncs on stray frames; warm-up with heartbeats only            │
└───────────────────────────────┬──────────────────────────────────┘
                                ▼
┌───────────────────────────────┐ ┌────────────────────────────────┐
│ Backend — readings, modes,    │ │ HostTemps — Linux hwmon        │
│ set point offset vs dew point │ │ coretemp, Super I/O or ACPI    │
└───────────────┬───────────────┘ └───────────────┬────────────────┘
                └────────────────┬────────────────┘
                                 ▼
       ┌─────────────────┬───────┴─────────┬──────────────────┐
       ▼                 ▼                 ▼                  ▼
   Main window       Tray menu      status.json ──►  Omarchy bar widget
```

Each mode sends a set point offset relative to the dew point (op `0x14`), the PID constants and TEC enable (op `0x18`), and resends the offset when the dew point moves. A board that comes up without `BoardInit` gets a `RESET_BOARD` (op `0x1E`). The protocol was worked out by observation and from [cryo-cooler-controller](https://github.com/juvgrfunex/cryo-cooler-controller).

## Privacy and safety

- **What it changes**: only the Cryo board's settings (mode, set point, fan and pump speed). It turns the TEC off when it quits.
- **No telemetry**: no analytics. The only network request is `Check for updates`, which asks GitHub for this repository's releases, without an account.
- **Local data only**: settings in `~/.config/openkryo`, the log in `~/.local/state/openkryo/events.log`, and the bar widget's status in `$XDG_RUNTIME_DIR/openkryo/status.json`. On Windows: settings in the registry (`HKCU\Software\openkryo`) and the log in `%LOCALAPPDATA%\openkryo\openkryo\events.log`.

## Build and run

From the repository root:

```bash
sudo cp share/70-openkryo.rules /etc/udev/rules.d/
sudo udevadm control --reload && sudo udevadm trigger

bin/build
bin/test
cmake --install build --prefix ~/.local
```

The bar widget:

```bash
cp -r omarchy-plugin/borizilla.openkryo ~/.config/omarchy/plugins/
omarchy bar put borizilla.openkryo --section right
```

Shortcuts: `1`–`5` sections, `L` log, `Space` turns the TEC off, `?` help, `Ctrl+Q` quit. From a terminal: `openkryo --mode quiet` sets the mode in the running window, `openkryo --section 1` opens a section, and `openkryo daemon` watches the board without a window.

Building needs a C++17 compiler, CMake 3.21 or later, and the Qt 6 development packages.

### Windows

What works the same: the board readings, the cooling modes, fans and pump, the tray icon and starting at login.
What is Linux only: the Omarchy bar widget and the motherboard's temperature (it comes from Linux hwmon). `Check for updates` works on both: on Windows it downloads the new installer.

The CPU temperature needs a kernel driver on Windows. The installer downloads the official [PawnIO](https://pawnio.eu) driver and adds a small service, `OpenKryoSensor`, that only reads the temperature; OpenKryo itself runs without administrator rights. It works on Intel processors. Without it, the dial shows the CPU load. Uninstalling OpenKryo leaves PawnIO, which other programs may share.

The Windows build uses Qt 6 with Qt Serial Port and MinGW; `.github/workflows/release.yml` builds the installer (`packaging/windows`) when a `windows-v*` tag is pushed, and the Linux package when a `v*` tag is.

## Project structure

```text
.
├── CMakeLists.txt
├── bin/                 # build and test scripts
├── src/                 # C++ backend, Main.qml, icons, and en/es/da catalogs
├── tests/               # offscreen tests with a fake board on a pty
├── share/               # app icon, .desktop entry, udev rule, systemd unit
├── omarchy-plugin/      # the Omarchy bar widget
├── docs/images/         # screenshots and icon
├── .github/workflows/   # continuous integration
└── LICENSE
```

## License and contributing

OpenKryo is distributed under the MIT License. See [LICENSE](LICENSE) for the complete license text.

Bug reports and improvements are welcome.

## Support the project

If you like OpenKryo and find it useful, you can support its development through **[PayPal](https://paypal.me/borissdk)** or **[Patreon](https://patreon.com/borissdk)**. Thank you for helping keep the project moving forward.

<a href="https://paypal.me/borissdk"><img src="https://img.shields.io/badge/Donate-PayPal-00457C?style=for-the-badge&logo=paypal&logoColor=white" alt="Donate with PayPal" /></a>
<a href="https://patreon.com/borissdk"><img src="https://img.shields.io/badge/Support-Patreon-F96854?style=for-the-badge&logo=patreon&logoColor=white" alt="Support on Patreon" /></a>

---

<a id="espanol"></a>

## Español

**Una app de Linux y Windows para el controlador Cooler Master ML360 Sub-Zero / Intel Cryo Cooling: vigila la placa y las temperaturas del PC, hace funcionar el TEC en modos de refrigeración que siguen el punto de condensación y controla los ventiladores y la bomba, sin la app Intel Cryo.**

Última versión: `1.5.1`, para Linux y Windows. Descárgala desde [Releases](https://github.com/borferkic/openkryo/releases): `openkryo-<versión>-linux-x86_64.tar.gz` o `openkryo-<versión>-windows-x64-setup.exe`.

### Funcionalidades

- **Lecturas**
  - Carga y temperatura de la CPU, temperatura de la placa base (solo en Linux), y de la propia placa Cryo: temperatura, humedad, punto de condensación, temperatura del TEC y velocidad de ventiladores y bomba.
  - Lo lejos que está la placa fría del punto de condensación, en verde, naranja o rojo.
- **Modos de refrigeración**
  - `Apagado`: la bomba y los ventiladores enfrían como una refrigeración líquida normal.
  - `Tranquilo`: 28 °C, o 2 °C sobre el punto de condensación en días húmedos.
  - `Power`: 1 °C sobre el punto de condensación.
  - `Kryo`: 15 °C; con la casilla marcada, `Power` mantiene 23 °C, bajo el punto de condensación, disponible solo al marcar `Socket aislado`.
  - Los modos siguen el punto de condensación solos; cambiar de modo mantiene el TEC encendido y solo mueve el objetivo.
- **Ventiladores y bomba**
  - Deslizadores de velocidad y un botón `Máximo`.
  - Con el TEC encendido, los ventiladores no bajan del 40 % ni la bomba del 80 %.
- **Seguridad**
  - El TEC se apaga solo si la bomba se para, la placa se desconecta u OpenKryo se cierra.
  - Pruebas de banco (0 °C durante dos minutos, mantener 10, 20 y 30 °C) para un bloque fuera del PC.
- **Diagnóstico y registro**
  - El registro de estado de la placa agrupado en alimentación, TEC y control, sensores, ventiladores y bomba, y comunicación, con una explicación al pasar el ratón.
  - `Reiniciar la placa Cryo`, con confirmación.
  - Un registro de conexiones, desconexiones y reinicios, con `Exportar…` a `.tsv`.
- **Integración con el escritorio**
  - Widget para la barra de Omarchy: el símbolo del modo (luna, rayo, copo) y la temperatura del TEC; clic izquierdo abre OpenKryo y clic derecho elige el modo.
  - Icono en la bandeja con un menú rápido: modos, ventiladores y bomba al máximo, `Apagar TEC ahora`, `Reiniciar placa Cryo…` y `Salir de OpenKryo…` con confirmación.
  - `Iniciar con el sistema`, `Cerrar a la bandeja`, `Minimizar a la bandeja` y avisos de escritorio (placa desconectada, bajo el punto de condensación, CPU por encima de 90 °C).
  - `Modo al iniciar el sistema`: el servicio pone ese modo (Tranquilo, Power, Kryo o Personalizado) en cuanto la placa está lista tras el arranque, con o sin la ventana.
  - `Buscar actualizaciones` en las etiquetas de este repositorio.
  - Instancia única: abrirla otra vez muestra la ventana que ya está abierta.
  - Inglés, español y danés, siguiendo en vivo el idioma y el tema de Omarchy.

### Capturas

**Secciones**

| Diagnóstico | Registro |
|---|---|
| ![Diagnóstico con el registro de estado agrupado por categorías](docs/images/diagnostics.png) | ![Registro de conexiones con exportación](docs/images/log.png) |

| Pruebas de banco | Opciones |
|---|---|
| ![Pruebas de banco con temperaturas fijas](docs/images/bench-tests.png) | ![Opciones con bandeja, inicio automático y actualizaciones](docs/images/options.png) |

### Inicio rápido

1. Instala la regla udev para que tu usuario pueda abrir el puerto de la placa (ver Compilar y ejecutar).
2. Compila e instala OpenKryo, y ábrelo desde el lanzador de aplicaciones.
3. Conecta el cable USB de la placa y su alimentación PCIe de 12 V, con el circuito de líquido funcionando.
4. Elige un modo de refrigeración en `Resumen`, o con clic derecho en el widget de la barra.

En Windows: descarga `openkryo-<versión>-windows-x64-setup.exe` desde [Releases](https://github.com/borferkic/openkryo/releases) y ejecútalo. No necesita regla udev; encuentra el puerto COM de la placa por su id USB.

> [!IMPORTANT]
> Nunca enciendas el TEC sin que el circuito de líquido esté circulando. Por debajo del punto de condensación la placa fría
> condensa: `Kryo` y las pruebas por debajo del punto de condensación son solo para un socket aislado o un bloque fuera del PC.

> [!NOTE]
> Desarrollado con una placa ML360 Sub-Zero (hardware 2, firmware 28-A1-00-00). La lectura de la placa, el reinicio y
> mantener una temperatura están comprobados en el hardware; el control de ventiladores y bomba tiene menos pruebas, y
> la escala de voltaje y corriente del TEC no está calibrada. No oficial, sin relación con Intel ni Cooler Master.

### Requisitos

- Linux con Qt 6 (Quick, Quick Controls 2, Widgets, Svg, DBus, Network) y CMake. El widget de la barra necesita Omarchy.
- O Windows 10/11 x64: el instalador ya incluye Qt.
- El controlador Intel Cryo Cooling (USB `2fe3:0100`, "GEN2 TEC CONTROL") con su alimentación PCIe de 12 V conectada.

### Privacidad y seguridad

- **Qué cambia**: solo los ajustes de la placa Cryo (modo, temperatura objetivo, velocidad de ventiladores y bomba). Al cerrarse apaga el TEC.
- **Sin telemetría**: sin analíticas. La única conexión de red es `Buscar actualizaciones`, que consulta las etiquetas de este repositorio en GitHub con tu sesión de `gh`.
- **Datos locales**: la configuración en `~/.config/openkryo`, el registro en `~/.local/state/openkryo/events.log` y el estado del widget en `$XDG_RUNTIME_DIR/openkryo/status.json`. En Windows: la configuración en el registro (`HKCU\Software\openkryo`) y el registro de eventos en `%LOCALAPPDATA%\openkryo\openkryo\events.log`.

### Compilar y ejecutar

Desde la raíz del repositorio:

```bash
sudo cp share/70-openkryo.rules /etc/udev/rules.d/
sudo udevadm control --reload && sudo udevadm trigger

bin/build
bin/test
cmake --install build --prefix ~/.local
```

El widget de la barra:

```bash
cp -r omarchy-plugin/borizilla.openkryo ~/.config/omarchy/plugins/
omarchy bar put borizilla.openkryo --section right
```

Atajos: `1`–`5` secciones, `L` registro, `Espacio` apaga el TEC, `?` ayuda, `Ctrl+Q` salir. Desde la terminal: `openkryo --mode quiet` cambia el modo en la ventana abierta, `openkryo --section 1` abre una sección y `openkryo daemon` vigila la placa sin ventana.

Para compilar se necesita un compilador de C++17, CMake 3.21 o posterior y los paquetes de desarrollo de Qt 6.

#### Windows

Funciona igual: las lecturas de la placa, los modos de refrigeración, ventiladores y bomba, el icono de la bandeja y el inicio con la sesión.
Solo en Linux: el widget de la barra de Omarchy y la temperatura de la placa base (viene de hwmon de Linux). `Buscar actualizaciones` funciona en los dos: en Windows descarga el instalador nuevo.

Leer la temperatura de la CPU en Windows requiere un controlador. El instalador descarga el oficial, [PawnIO](https://pawnio.eu), y añade un servicio pequeño, `OpenKryoSensor`, que solo lee la temperatura; OpenKryo funciona sin permisos de administrador. Sirve para procesadores Intel. Sin él, el reloj muestra la carga de la CPU. Al desinstalar OpenKryo se conserva PawnIO, porque otros programas pueden usarlo.

La versión de Windows usa Qt 6 con Qt Serial Port y MinGW; `.github/workflows/release.yml` compila el instalador (`packaging/windows`) al subir una etiqueta `windows-v*`, y el paquete de Linux al subir una `v*`.

### Licencia y contribuciones

OpenKryo se distribuye bajo la licencia MIT. Consulta el archivo [LICENSE](LICENSE) para ver el texto completo.

Los reportes de errores y las mejoras son bienvenidos.

### Apoya el proyecto

Si te gusta OpenKryo y te resulta útil, puedes apoyar su desarrollo mediante **[PayPal](https://paypal.me/borissdk)** o **[Patreon](https://patreon.com/borissdk)**. Gracias por ayudar a que el proyecto siga avanzando.

<a href="https://paypal.me/borissdk"><img src="https://img.shields.io/badge/Donar-PayPal-00457C?style=for-the-badge&logo=paypal&logoColor=white" alt="Donar con PayPal" /></a>
<a href="https://patreon.com/borissdk"><img src="https://img.shields.io/badge/Apoyar-Patreon-F96854?style=for-the-badge&logo=patreon&logoColor=white" alt="Apoyar en Patreon" /></a>
