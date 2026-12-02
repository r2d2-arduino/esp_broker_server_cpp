# ESP-Broker Server

A lightweight broker server for the classic **ESP32** (ESP-IDF, C++) that collects, stores and
serves sensor data from IoT devices. It is a C++ port of a small Python broker, designed to run
entirely on the microcontroller: no external database, no cloud, no broker daemon — the ESP32
itself is the broker.

Sensors and panels publish values over a plain TCP protocol; a built-in web UI shows the current
values, per-sensor charts and device widgets; subscribers receive push updates over long-lived
TCP connections.

## Features

- **Wi-Fi AP + STA mode** — creates its own access point (`ESP-NET` by default) and optionally
  connects to a home router. Static IP support for the station interface.
- **Plain TCP protocol** (port 80, same socket as HTTP):
  - `pub/<device>/<sensor>/<value>` — publish a value;
  - `ret[/<device>[/<sensor>]]` — retrieve one value, a whole device or the entire database as JSON;
  - `sub[/<device>[/<sensor>]]` — subscribe to push updates (`upd/<device>/<sensor>/<value>` lines),
    with an immediate snapshot of current values and TCP keepalive-based dead client detection.
- **Web UI** served from a SPIFFS partition:
  - main page with a summary table of all devices/sensors, active subscribers and the system log;
  - device pages with widgets: gauges (speedometers), toggle switches, text fields and photos;
  - per-sensor charts (MicroGraph) with minute / hour / day / week / month periods;
  - forms to add, edit and delete sensors (name, unit, chart range, accuracy, widget type, photo link).
- **Statistics engine** — every numeric value is stored per minute and averaged into hours, days,
  weeks and months. Chart data is rotated so the newest point is always last ("shifting area").
- **Reliable storage** — sensor configs and statistics live in a LittleFS `/db` partition and are
  mirrored into a separate `/backup` partition. Missing or empty files are restored from backup
  automatically at boot; statistics are backed up once a day.
- **Migration import** — files placed in the `/migration` SPIFFS partition are moved into `/db`
  on boot (one-shot import, e.g. for provisioning a database together with the firmware).
- **TAR export** — `/export` and `/export2` download the whole `/db` or `/backup` directory as a
  single POSIX ustar archive built in RAM (with a free-heap safety check).
- **Timekeeping** — SNTP synchronization, timezone/DST support, clock persistence across reboots,
  and sunrise/sunset lookup via sunrise-sunset.org for the configured coordinates. The virtual
  `broker` device exposes `date`, `sunrise` and `sunset` sensors.
- **System log in the web UI** — `ESP_LOGE` / `ESP_LOGW` output is captured into a ring buffer
  (15 entries) and rendered on the main page, while still going to the UART console.

## Protocol examples

```text
pub/meteo/temp/28.7            -> pub:ok
pub/relay/light/1              -> pub:ok
ret/meteo/temp                 -> {"temp":["28.7",1730000000]}
ret/meteo                      -> {"temp":["28.7",...],"hum":["55",...]}
ret                            -> { ...all devices... }
sub/meteo                      -> sub:ok, then upd/meteo/temp/28.7 on every publish
sub                            -> subscribe to everything
```

Values are timestamped on arrival; `ret` returns `[value, local_timestamp]` pairs.

## Web UI routes

| Route                          | Description                                  |
|--------------------------------|----------------------------------------------|
| `/`                            | Main page (devices, subscribers, system log) |
| `/add`                         | Add-sensor form                              |
| `/<device>`                    | Device page with widgets                     |
| `/<device>/<sensor>`           | Chart, default period: minutes               |
| `/<device>/<sensor>/<period>`  | Chart: `minutes`, `hours`, `days`, `weeks`, `months` |
| `/<device>/<sensor>/edit`      | Sensor settings form (POST saves)            |
| `/<device>/<sensor>/delete`    | Delete a sensor                              |
| `/synchronize`                 | Manual NTP time sync                         |
| `/export`, `/export2`          | TAR download of `/db` / `/backup`            |
| `/clear_log`                   | Clear the captured system log                |

## Storage layout

| Mount point  | Filesystem | Purpose                                        |
|--------------|------------|------------------------------------------------|
| `/db`        | LittleFS   | Sensor configs (`*.conf`), statistics (`*.stat`), clock cache |
| `/backup`    | LittleFS   | Mirror of `/db` for automatic restore          |
| `/web`       | SPIFFS     | Web assets: `style.css`, `main.js`, `micro-graph.min.gz.js`, `favicon.ico` |
| `/migration` | SPIFFS     | One-shot file import into `/db` at boot        |

Config files use a `key=value&key=value` serialization. Statistics files contain six
semicolon-separated rows: update marker, minutes, hours, days, weeks, months.

## Building and flashing

Requires **ESP-IDF v5.5** (target: `esp32`). The only managed dependency is
[`joltwallet/littlefs`](https://components.espressif.com/components/joltwallet/littlefs),
fetched automatically by the IDF component manager.

```bash
idf.py set-target esp32
idf.py build
idf.py flash monitor
```

The `web` and `migration` SPIFFS images are generated from the `web/` and `migration/`
directories and flashed together with the firmware (`FLASH_IN_PROJECT`).

## Configuration

Wi-Fi credentials and other constants are defined in `main/BrokerConf.h`. To keep secrets out
of git, create a `main/Config.h` (it is picked up automatically via `__has_include`):

```cpp
#pragma once
#define SSID        "MyRouter"
#define PASSWORD    "MyPassword"
#define AP_SSID     "ESP-NET"
#define AP_PASSWORD "12345678"
```

Other settings in `BrokerConf.h`: static IP (`USE_STATIC_WIFI_IP`, `WIFI_STATIC_IP`, ...),
AP channel / max clients, TCP port and connection limit, NTP host, timezone / DST offset,
and sunrise/sunset coordinates.

## Project structure

```text
main/
  main.cpp             — entry point: NVS, filesystems, component wiring, main loop
  BrokerServer         — Wi-Fi AP+STA, TCP listener, per-client tasks, HTTP response framing
  BrokerController     — value store, plain/HTTP request routing, backup reconciliation
  BrokerSubscribe      — long-lived push subscriptions and publish notifications
  BrokerConf           — sensor settings: RAM cache + /db files + /backup mirror
  BrokerStat           — time-series aggregation and chart data preparation
  BrokerView           — HTML page generation (main, device, chart, edit/add forms)
  BrokerTimer          — SNTP sync, sunrise/sunset, clock persistence, event scheduler
  BrokerMigration      — /migration import and in-memory TAR export
  BrokerLog            — ESP_LOGE/W capture ring buffer rendered in the web UI
web/                   — static web assets (SPIFFS image)
migration/             — optional database files imported on first boot
partitions.csv         — custom partition table (db, backup, web, migration)
```
