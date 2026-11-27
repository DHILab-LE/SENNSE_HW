# SENNSE firmware 0.0.2

SENNSE is a battery-capable environmental monitoring node built on an ESP32-WROOM-32E mainboard. It wakes from deep sleep at a fixed interval, measures temperature, relative humidity, pressure, CO2-equivalent and illuminance, records every measurement on a microSD card and delivers the data to a ThingsBoard server over Ethernet or Wi-Fi, or through a LoRaWAN network.

This README covers building, flashing, configuring and operating the firmware. For the firmware's internals (architecture, driver APIs, data formats, configuration details and known limitations), see [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md). For the reproducible build environment, see [docs/build/](docs/build/BUILD.md).

> **Validation status.** The build of this release has been verified (see [docs/build/BUILD-VERIFICATION.md](docs/build/BUILD-VERIFICATION.md)). The operating procedures in this README describe the behavior implemented in the source code. Unless stated otherwise, they have not been validated on the board as part of this release.

## Features

**Hardware supported by the firmware**

| Function | Component |
|---|---|
| Microcontroller, Wi-Fi | ESP32-WROOM-32E |
| Temperature, humidity, pressure, CO2-equivalent | Bosch BME688 with the BSEC2 algorithm library (internal sensor) |
| Illuminance | TI OPT3004 (internal sensor) |
| External sensor ports | E0 and E1, each for one BME688 and one OPT3004 (optional) |
| Battery fuel gauge | Analog Devices MAX17048 |
| Battery charger and power path | TI BQ25186 |
| Switched power domains | TI TCA6408A I/O expander |
| RGB status LED | TI TCA6507 LED driver |
| Ethernet | Microchip LAN8720A PHY (RMII) |
| LoRaWAN | Semtech SX1276 radio, EU868 |
| Local storage | microSD card |
| User input | USER button (wake-up and factory reset) |

**Software functions**

- One acquisition per wake-up, followed by deep sleep. Every peripheral is powered only while it is in use.
- Every acquisition is appended to monthly CSV files on the microSD card, with a delivery log.
- A persistent transmission queue in NVS holds up to five valid samples (FIFO).
- Transmission at a configurable multiple of the acquisition interval. Ethernet is always tried first, then Wi-Fi and LoRaWAN in a configurable order.
- ThingsBoard over MQTT: telemetry, device attributes, shared-attribute configuration and over-the-air (OTA) firmware updates.
- LoRaWAN (MCCI LMIC 4.1.1, EU868) OTAA, class A, with a 36-byte binary payload and a matching decoder for the network server.
- A configuration web portal served by the device's own Wi-Fi access point.
- Factory reset with the USER button.

## Prerequisites

- A computer running Windows. Windows is the only host platform on which the build has been verified.
- [Visual Studio Code](https://code.visualstudio.com/) with the **PlatformIO IDE** extension, or the PlatformIO Core command line as described in [docs/build/BUILD.md](docs/build/BUILD.md).
- Git on `PATH`: three dependencies are fetched from Git repositories.
- Internet access for the first build, which downloads the frozen toolchain, framework and libraries.
- A USB serial connection to the board's ESP32 programming and console interface.
- For operation: a ThingsBoard server and device access token, and/or a LoRaWAN network server with OTAA credentials for the device.

## Installing PlatformIO

1. Install Visual Studio Code.
2. In the Extensions view, install **PlatformIO IDE**. The project recommends it in `.vscode/extensions.json`.
3. Open the project folder (the folder that contains `platformio.ini`) with **File > Open Folder**.

PlatformIO downloads the packages pinned in `platformio.ini` on the first build. Do not update them: the versions and Git commits are frozen and were verified together.

To reproduce the exact verified environment (Python 3.11.7, PlatformIO Core 6.2.0, constrained host tools), follow [docs/build/BUILD.md](docs/build/BUILD.md). The commands below work in either setup: in Visual Studio Code, run them in a **PlatformIO Core CLI** terminal.

## Project structure

```text
.
├── platformio.ini              Build configuration (environment esp32_wroom)
├── src/
│   ├── app/                    Entry point, application cycle, transmission, USER button
│   ├── core/                   Drivers and services: power, sensors, storage, network, LoRaWAN, ThingsBoard, OTA, onboarding
│   └── include/                Public headers and register definitions
├── include/                    LMIC project configuration and the log filter included in every build
├── data/
│   └── config.json             Configuration template for the SPIFFS image
├── tools/
│   ├── lorawan/sennse_codec.js LoRaWAN payload decoder for ChirpStack and The Things Stack
│   └── sd/sd_report.py         Delivery report from the microSD log files
├── docs/build/                 Reproducible build procedure, verification and dependency manifest
├── LICENSES/                   Third-party license texts
├── README.md
└── TECHNICAL_REFERENCE.md
```

## Building

```shell
pio run -e esp32_wroom
```

The output is in `.pio/build/esp32_wroom/`. A successful build reports about 62,860 bytes of RAM and 1,161,345 bytes of flash.

## Flashing the firmware

Connect the board and run:

```shell
pio run -e esp32_wroom -t upload
```

PlatformIO selects the serial port automatically. When more than one port is present, add `--upload-port COMx`. The upload writes the bootloader, the partition table and the application. It does not change the configuration stored on the device.

## SPIFFS image

The SPIFFS partition holds `/config.json`. The image is built from `data/config.json`:

```shell
pio run -e esp32_wroom -t buildfs     # build the image only
pio run -e esp32_wroom -t uploadfs    # build and write it to the device
```

The template in `data/config.json` contains the default configuration with no credentials and `"onboardingCompleted": false`.

> **Consequences of uploading the SPIFFS image.** `uploadfs` replaces the whole SPIFFS partition, including the device's current `/config.json`. The firmware reads `/config.json` before its backup copy in NVS. After uploading the template, the device therefore starts with the template values and opens the configuration portal, because the template is not marked as configured. Wi-Fi, ThingsBoard and LoRaWAN settings must then be entered again.
>
> NVS is not erased by `uploadfs`. The transmission queue, the BSEC2 calibration states, the record counter and the old backup copy of the configuration are kept. A backup copy that differs from `/config.json` is overwritten at the next successful configuration save.
>
> Never add real credentials to `data/config.json` in a repository.

On a new device, uploading the SPIFFS image is optional. If the partition does not contain a valid file system, the firmware formats it at boot and starts from its built-in defaults, which are identical to the template.

## First start

1. Flash the firmware (optionally also the SPIFFS image) and open the serial monitor.
2. Without a valid configuration, the device starts the configuration portal (see [Onboarding](#onboarding)) instead of the measurement cycle.
3. After the configuration is saved, the device restarts and runs one acquisition cycle per wake-up.

At every wake-up the console prints the wake cause and the firmware identity:

```text
[BOOT] Wake cause: POWER_ON_OR_RESET
========================================
SENNSE CNR | Firmware 0.0.2
========================================
[BOOT] Configuration: OK
```

## Onboarding

The configuration portal starts automatically when no complete configuration is stored.

1. Connect a phone or computer to the **open** Wi-Fi network `SENNSE_CNR_Setup`.
2. Open `http://192.168.4.1`. Most devices open it automatically, because the access point redirects all DNS queries to the portal.
3. Log in with the setup password `sennse`.
4. Fill in the form and select **Save**. The device stores the configuration. The confirmation page then restarts it after a ten-second countdown, by requesting `/restart`. If the page is closed before the countdown ends, the device stays in the portal: restart it by removing and restoring power.

A configuration is accepted as complete when ThingsBoard is configured (server, token and port), when LoRaWAN is enabled with valid credentials, or both. If neither is the case, the device opens the portal again at the next start.

> The access point has no password, and the setup password is the same on every device. Anyone within Wi-Fi range while the portal is active can open it. Configure the device in a controlled environment; see *Known limitations and security considerations* in [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md).

## Configuration

### Wi-Fi

| Portal field | Notes |
|---|---|
| WiFi Network Name (SSID) | Up to 31 characters |
| WiFi Password | Up to 63 characters. For WPA2-Enterprise, the account password. |
| Security | *WPA/WPA2 Personal* (default), *WPA2 Enterprise: PEAP / MSCHAPv2* or *WPA2 Enterprise: TTLS / MSCHAPv2*. Institutional networks such as eduroam usually require PEAP. |
| Enterprise username | Account name, up to 64 characters (Enterprise only) |
| Enterprise outer identity (optional) | Anonymous identity sent in clear, e.g. `anonymous@domain`. Empty = username. |
| RADIUS server CA certificate (optional) | PEM certificate of the authority that signed the RADIUS server certificate (ask the network administrators). Without it, the server is not verified. Leave the field empty to keep the installed certificate; tick *Remove* to delete it. |
| Static IP Address (optional) | Leave empty for DHCP. A static address applies to **Wi-Fi only**. The firmware assumes a /24 subnet, gateway `x.x.x.1` and DNS servers 1.1.1.1 and 1.0.0.1. It also tries to detect an address conflict by ping, and may then choose another address in the subnet. |

Wi-Fi is used only for transmission and is switched off afterwards.

### Ethernet

Ethernet needs no configuration. At every transmission the PHY is powered, an address is obtained by DHCP (10-second limit) and the PHY is powered off again. The Ethernet host name is `SENNSE_CNR_TEST`. Ethernet always uses ThingsBoard, so a ThingsBoard configuration is needed for Ethernet delivery.

### ThingsBoard

| Portal field | Default | Notes |
|---|---|---|
| Device Token | empty | ThingsBoard device access token, up to 31 characters |
| Server Address | empty | Host name or IP address, up to 63 characters |
| Server Port | 1884 | MQTT port of your server (plain MQTT, without TLS) |
| Max Message Size (bytes) | 1024 | MQTT buffer size |

The device sends telemetry to the device identified by the token. During each session it also reads its configuration from ThingsBoard shared attributes and checks for an OTA firmware assignment (see [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md)).

### LoRaWAN

| Portal field | Default | Notes |
|---|---|---|
| Enable LoRa fallback | off | Enables LoRaWAN as a transport |
| DevEUI | empty | 16 hexadecimal characters, MSB first |
| AppEUI (JoinEUI) | empty | 16 hexadecimal characters, MSB first |
| AppKey | empty | 32 hexadecimal characters, MSB first |
| App Port | 2 | Uplink FPort, 1 to 223 |

Register the device on the network server as LoRaWAN EU868, OTAA, class A. Then install the decoder [tools/lorawan/sennse_codec.js](tools/lorawan/sennse_codec.js) in the device profile (ChirpStack: *Device profile > Codec > JavaScript functions*). The decoder produces the same keys and values as the ThingsBoard telemetry.

### Device behavior and timing

| Portal field | Default | Notes |
|---|---|---|
| Enable BSEC Calibration State Save/Export | on | Stored and reported only; it does not change how the firmware operates (see TECHNICAL_REFERENCE.md) |
| External sensors | off | Probes ports E0 and E1 at every acquisition |
| Connection Priority | ETH → WiFi → LoRa | Alternative: ETH → LoRa → WiFi |
| Base Sample/Log Interval (seconds) | 30 | Deep-sleep time between acquisitions, 15 to 3600 in the portal |
| Data Send Every (base intervals) | 2 | Transmission at every Nth acquisition, 1 to 1000 |

The deep-sleep time is added to the time the device spends awake, so the actual acquisition period is longer than the base interval.

## Default configuration

These values apply when nothing is stored and are identical to `data/config.json`:

| Key | Default | Key | Default |
|---|---|---|---|
| `onboardingCompleted` | `false` | `loraAppKey` | empty |
| `wifiSSID` | empty | `loraAppPort` | `2` |
| `wifiPassword` | empty | `connectionPriority` | `true` (ETH → Wi-Fi → LoRa) |
| `wifiAuthMode` | `psk` | `wifiEapUsername` | empty |
| `wifiEapIdentity` | empty | | |
| `staticIP` | `0.0.0.0` (DHCP) | `bmeCalibrationMode` | `true` |
| `thingsBoardToken` | empty | `externalSensorsEnabled` | `false` |
| `thingsBoardServer` | empty | `firmwareTitle` | `SENNSE` (fixed by the firmware) |
| `thingsBoardPort` | `1884` | `firmwareVersion` | `0.0.2` (fixed by the firmware) |
| `maxMessageSize` | `1024` | `firmwareFailureRetries` | `12` |
| `loraEnabled` | `false` | `firmwarePacketSize` | `4096` |
| `loraDevEUI` | empty | `baseIntervalSeconds` | `30` |
| `loraAppEUI` | empty | `dataSendEvery` | `2` |

## Serial monitor

```shell
pio device monitor -e esp32_wroom
```

The console runs at 115200 baud. Each wake-up prints one cycle: wake cause, sensors, microSD, queue, transmission and entry into deep sleep. Nothing is printed while the device sleeps. The firmware does not print stored credentials.

For more detailed output, add `-D SENNSE_DEBUG_LOGS` to `build_flags` in `platformio.ini`, rebuild and flash. This is a development aid. Remove the flag again before producing a release build.

## Status LED

| Color | Meaning |
|---|---|
| Blue | Start-up, or no external supply detected (battery operation) |
| Green | External supply present, not charging |
| Yellow | External supply present, charger not idle (charge status 1–3) |
| Red | Charger reports a fault or status flag |
| Off | Deep sleep, or while an external sensor port is in use |

## Reset and reconfiguration

| Procedure | How | What is erased | What is kept |
|---|---|---|---|
| **Factory reset** | Hold the USER button for 5 seconds while the device is awake. Holding it from wake-up also counts, because the button wakes the device. | Configuration (NVS and `/config.json`), BSEC2 calibration states, the transmission queue, the record counter and the time reference. The whole NVS partition is erased. | microSD contents, firmware |
| **SPIFFS re-upload** | `pio run -e esp32_wroom -t uploadfs` | `/config.json`, replaced by `data/config.json` | All NVS data (queue, BSEC2 states, counter, backup configuration) |
| **ThingsBoard shared attributes** | Set the attributes on the device in ThingsBoard | Nothing. Only the listed parameters change. | Everything else |

After a factory reset or a template upload, the device opens the configuration portal at the next start.

> **Consequences.** A factory reset discards the BSEC2 calibration history and any samples still waiting in the queue. Samples that were never transmitted remain only on the microSD card. Use a factory reset only when all stored state must be removed. To change the configuration while keeping the calibration and the queue, use the SPIFFS re-upload, or shared attributes for the parameters they support.
>
> Neither procedure has been validated on the board as part of this release. Both are described from the source code.

You can also upload a `config.json` that already contains a complete configuration with `"onboardingCompleted": true`. The device then starts operating with it without opening the portal. Keep such a file out of version control.

## Further documentation

- [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md): firmware architecture, hardware driver APIs, sensors and BSEC2, power management, connectivity, data formats, configuration and OTA, known limitations and security considerations.
- [docs/build/BUILD.md](docs/build/BUILD.md): reproducible build environment.
- [docs/build/BUILD-VERIFICATION.md](docs/build/BUILD-VERIFICATION.md): build verification results and limits.
- [docs/build/dependency-manifest.json](docs/build/dependency-manifest.json): dependency versions, commits, hashes and license evidence.

The license of the SENNSE source code has not been defined yet. Third-party license texts are in `LICENSES/`. The license review of the distribution is not complete.
