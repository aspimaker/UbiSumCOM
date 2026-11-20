# UbiSumCOM

Puente **UART ↔ UDP** para **ESP8266 (ESP-01S)**. Comunicacion serie UART a través de WiFi. El módulo crea un punto de acceso permitiendo la comunicación inalámbrica entre un microcontrolador y un PC.

```
 Microcontrolador            ESP-01S                    PC
 ┌──────────────┐        ┌──────────────┐         ┌─────────────┐
 │   UART TX ───┼───────▶│ RX           │         │             │
 │   UART RX ◀──┼────────│ TX           │         │  UDP :4210  │
 └──────────────┘        └──────────────┘         └─────────────┘
```

- Datos recibidos por **UDP** → salen por el **TX** del ESP8266.
- Datos recibidos por **RX** → se envían por **UDP** al PC.

## Características

- Punto de acceso Wi-Fi propio (no necesita router).
- UART a **115200 baudios**.
- UDP en el puerto **4210**.
- Agrupación de datos de RX: se envía un datagrama tras **5 ms** sin recibir
  bytes o al llenar el búfer de **512 bytes**.
- Destino configurable: responde al último equipo que envió un paquete o a una
  IP fija.
- LED de estado integrado en el ESP-01S.
- Detección de presencia del PC mediante **ARP** para evitar falsos positivos.
- Compatible con el **ESP-01 original** (el puente funciona igual, aunque el
  LED de estado no funcionará se desactivará porque está conectado a TX/GPIO1).

## Hardware

- Módulo **ESP-01S** con **1 MB** de flash (recomendado).
- Adaptador USB-serie de 3,3 V para grabarlo.
- Equipo con UART de 3,3 V (STM32, Arduino, etc.).
- Alimentación estable de 3,3 V: el ESP8266 consume picos importantes.

<p align="center">
  <img src="imagenes/esp01s.jpg" alt="Módulo ESP-01S montado sobre un adaptador en una placa de prototipos" width="320">
  <br>
  <em>ESP-01S montado sobre un adaptador, con el LED azul de estado encendido.</em>
</p>

## Configuración

Los parámetros principales están al principio de [`src/main.cpp`](src/main.cpp):

| Parámetros           | Valores  por  defecto   | Descripción                              |
| -------------------- | ------------------- | -------------------------------------------- |
| `AP_SSID`            | `UbiSum_telemetria` | Nombre de la red Wi-Fi del ESP8266           |
| `AP_PASS`            | `ubisum33`          | Contraseña WPA2 (mínimo 8 caracteres)        |
| `AP_IP`              | `192.168.33.1`      | IP del ESP8266 dentro de su red              |
| `SERIAL_BAUD`        | `115200`            | Velocidad del UART                           |
| `UDP_PORT`           | `4210`              | Puerto UDP local                             |
| `REMOTE_IP`          | `""`                | IP fija de destino (`""` = último remitente) |
| `REMOTE_PORT`        | `4210`              | Puerto UDP de destino                        |
| `WIFI_TX_POWER_DBM`  | `15.0`              | Potencia de emisión Wi-Fi (0.0 – 20.5 dBm)   |
| `BUF_SIZE`           | `512`               | Tamaño máximo del datagrama saliente         |
| `IDLE_MS`            | `5`                 | Pausa en RX antes de enviar lo acumulado     |

> Hasta que el PC envíe su primer paquete (o se fije `REMOTE_IP`), los datos
> recibidos por RX se descartan.

### LED de estado (ESP-01S, GPIO2, activo en bajo)

| Estado                               | Indicación                             |
| ------------------------------------ | -------------------------------------- |
| Sin equipos conectados               | 2 destellos rápidos por segundo        |
| Equipo conectado, sin tráfico        | Encendido fijo                         |
| Datos pasando (en cualquier sentido) | Parpadeo a 1 Hz mientras hay actividad |

La presencia del PC se comprueba por ARP cada 5 s. Las IPs que no responden
tras 3 sondeos se dejan de sondear y se reintentan cada 60 s.

## Compilar y grabar

Con [PlatformIO](https://platformio.org/) instalado:

```bash
pio run -e esp01s_1m -t upload
```

Monitor serie (opcional):

```bash
pio device monitor -b 115200
```

La placa es `esp01_1m`, con `flash_mode = dout` (habitual en módulos de 1 MB) y
sistema de archivos LittleFS.

## Uso

1. Graba el firmware en el ESP-01S.
2. Conéctate desde el PC a la red Wi-Fi `UbiSum_telemetria` (contraseña
   `ubisum33`).
3. Envía y recibe UDP en `192.168.33.1:4210`.
4. Conecta el TX/RX del equipo serie al RX/TX del ESP8266 (GND común).

Ejemplo rápido desde Linux con `netcat`:

```bash
# Enviar un texto por UDP -> sale por el TX del ESP8266
echo "hola" | nc -u 192.168.33.1 4210

# Escuchar lo que llega por el RX del ESP8266
nc -u -l 4210
```

## Estructura del proyecto

```
├── platformio.ini        # Configuración de PlatformIO y del entorno
├── src/
│   └── main.cpp          # Firmware del puente UART <-> UDP
├── imagenes/
│   └── esp01s.jpg       # Fotografía del montaje
├── include/              # Cabeceras propias (opcional)
├── lib/                  # Librerías privadas (opcional)
└── test/                 # Pruebas (opcional)
```

## Licencia

Copyright (C) 2026 **aspimaker** — [www.aspimaker.es](https://www.aspimaker.es)

Este trabajo está licenciado bajo **Creative Commons
Reconocimiento-NoComercial-CompartirIgual 4.0 Internacional (CC BY-NC-SA 4.0)**.

Puedes compartir y adaptar el material siempre que:

- des **reconocimiento** al autor,
- **no hagas uso comercial**,
- distribuyas tus contribuciones bajo **la misma licencia**.

Texto completo en [`LICENSE`](LICENSE) y en
<https://creativecommons.org/licenses/by-nc-sa/4.0/legalcode>.
