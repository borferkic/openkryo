# OpenKryo by Boris SdK

Control en Linux del refrigerador **Cooler Master ML360 Sub-Zero / Intel Cryo Cooling** (controlador USB `2fe3:0100`, placa "GEN2 TEC CONTROL"). Hecho en C++ y Qt Quick, con el estilo de las apps de Omarchy.

Versión **1.0.5**

![Resumen](docs/screenshots/resumen.png)

## Qué hace

- **Resumen:** temperaturas de la CPU, la placa base y la placa Cryo, humedad, punto de rocío, temperatura del TEC, ventiladores y bomba.
- **Modos de refrigeración:**
  - **Apagado:** el TEC no enfría; bomba y ventiladores funcionan como una refrigeración líquida normal.
  - **Tranquilo:** 28 °C, o 2 °C sobre el punto de rocío en días húmedos.
  - **Power:** 1 °C sobre el punto de rocío.
  - **Power aislado:** 18 °C. Solo se puede usar si el socket está aislado.
- **Ventiladores y bomba:** control de velocidad y botón de máximo.
- **Seguridad:** el TEC se apaga solo si la bomba se para, si la placa se desconecta o si se cierra OpenKryo.
- **Diagnóstico:** el registro de estado de la placa por grupos, la versión del hardware y el firmware, y un botón para reiniciar la placa.
- **Registro:** conexiones, desconexiones y reinicios, con exportación a `.tsv`.
- **Pruebas de banco:** 0 °C durante 2 minutos y mantener 10, 20 o 30 °C, para probar el bloque fuera del PC.
- **Opciones:**
  - iniciar con el sistema;
  - icono en la bandeja;
  - cerrar o minimizar a la bandeja;
  - avisos de escritorio;
  - buscar actualizaciones.
- **Widget para la barra de Omarchy:** el símbolo del modo y la temperatura del TEC. Clic izquierdo abre OpenKryo y clic derecho muestra los 4 modos.
- Idiomas: español, inglés y danés.

| Diagnóstico | Registro |
|---|---|
| ![Diagnóstico](docs/screenshots/diagnostico.png) | ![Registro](docs/screenshots/registro.png) |

| Pruebas de banco | Opciones |
|---|---|
| ![Pruebas](docs/screenshots/pruebas.png) | ![Opciones](docs/screenshots/opciones.png) |

Widget de la barra:

![Widget de la barra](docs/screenshots/widget-barra.png)

## Compilar e instalar

Necesita Qt 6 (Quick, Quick Controls 2, Widgets, Svg, DBus, Network) y CMake.

```bash
bin/build                                  # compila en build/
bin/test                                   # pruebas (sin pantalla)
cmake --install build --prefix ~/.local    # instala openkryo, el .desktop y el icono
```

Para tener acceso al puerto, instala la regla udev `share/70-openkryo.rules` en `/etc/udev/rules.d/`.

### Widget de la barra

```bash
cp -r omarchy-plugin/borizilla.openkryo ~/.config/omarchy/plugins/
omarchy bar put borizilla.openkryo --section right
```

## Uso desde la terminal

| Comando | Qué hace |
|---|---|
| `openkryo` | Abre la ventana. Si ya está abierta, la muestra. |
| `openkryo --mode quiet` | Cambia el modo en la ventana abierta (`off`, `quiet`, `power`, `insulated`). |
| `openkryo --section 1` | Abre una sección (0 Resumen, 1 Diagnóstico, 2 Registro, 3 Pruebas, 4 Opciones). |
| `openkryo daemon` | Solo vigila la placa y guarda el registro, sin ventana. |

Atajos en la ventana:
- **1–5:** secciones;
- **L:** registro;
- **Espacio:** apaga el TEC;
- **?:** ayuda;
- **Ctrl+Q:** salir.

## Seguridad

- Nunca enciendas el TEC sin que el circuito de líquido esté circulando.
- Por debajo del punto de rocío las placas condensan. **Power aislado** y las pruebas por debajo del rocío son solo para un socket aislado, o para un bloque fuera del PC.
- Para el protocolo serie, ver la investigación en `InvestigacionOmarchy` (no se publica aquí).
