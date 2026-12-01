# SENNSE firmware

SENNSE is CNR-ISPC's open hardware and software platform for monitoring the microclimate of museums, libraries, hypogea and historic buildings, in support of preventive conservation. Sensor nodes installed on site measure temperature, humidity, light and air quality; the SENNSE platform keeps the history, flags out-of-range values with per-sensor thresholds and alarms, and offers web dashboards and open REST and MQTT APIs. Continuous monitoring complements surveys and diagnostic campaigns; it does not replace them.

SENNSE is developed by the Digital Heritage Innovation Lab (DHILab) of the Institute of Heritage Science of the Italian National Research Council (CNR-ISPC), Lecce, Italy. It is a service of the Italian E-RIHS DIGILAB node.

**This repository contains the firmware of the second-generation SENNSE nodes.** The printed circuit boards of the second generation were designed in collaboration with HWA SRL.

- SENNSE portal: https://sennse.ispc.cnr.it
- E-RIHS catalogue: https://catalogue.e-rihs.eu/service/147/sennse
- Platform: Bucciero et al., "IoT-Based Platform for Wireless Microclimate Monitoring in Cultural Heritage", *Heritage* 9(2), 57, 2026, https://doi.org/10.3390/heritage9020057
- Hardware: "SENNSE IoT Platform for Real-Time Monitoring: Network Design and Hardware Implementation", SpliTech 2025, https://doi.org/10.23919/SpliTech65624.2025.11091689

The SENNSE node is a battery-capable environmental monitoring node built on an ESP32-WROOM-32E mainboard. It wakes from deep sleep at a fixed interval, measures temperature, relative humidity, pressure, CO2-equivalent and illuminance, records every measurement on a microSD card and delivers the data to a ThingsBoard server over Ethernet or Wi-Fi, or through a LoRaWAN network.

This README covers building, flashing, configuring and operating the firmware. For the firmware's internals (architecture, driver APIs, data formats, configuration details and known limitations), see [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md). For the reproducible build environment, see [docs/build/](docs/build/BUILD.md).

> **Validation status.** The operating procedures in this README describe the behavior implemented in the source code. Release 0.0.18 runs on the installed nodes. Release 0.0.19 (MQTT over TLS) has not been tested on a board yet; see [CHANGELOG.md](CHANGELOG.md). The build verification in [docs/build/BUILD-VERIFICATION.md](docs/build/BUILD-VERIFICATION.md) refers to release 0.0.2.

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
- Every acquisition is appended to monthly CSV files on the microSD card, with a delivery log. The history can be turned off in the setup portal or with the `sdLogEnabled` shared attribute (since 0.0.18).
- Battery presence detection: without a cell, `batteryPresent` is false and the battery voltage, charge and rate are sent as 0 (since 0.0.17).
- A persistent transmission queue in NVS holds up to five valid samples (FIFO).
- Transmission at a configurable multiple of the acquisition interval. Ethernet is always tried first, then Wi-Fi and LoRaWAN in a configurable order.
- ThingsBoard over MQTT: telemetry, device attributes, shared-attribute configuration and over-the-air (OTA) firmware updates. Plain MQTT or, since 0.0.19, MQTT over TLS (MQTTS) with verification of the server certificate.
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

The output is in `.pio/build/esp32_wroom/`. The 0.0.19 image is 1,390,848 bytes (70.7 % of a 1920 KB OTA slot).

## Flashing the firmware

Connect the board and run:

```shell
pio run -e esp32_wroom -t upload
```

PlatformIO selects the serial port automatically. When more than one port is present, add `--upload-port COMx`. The upload writes the bootloader, the partition table and the application. It does not change the configuration stored on the device.

> **Partition table (from 28/11/2026).** The project uses `partitions_sennse.csv`: two OTA slots of 1920 KB and a 128 KB SPIFFS (the default table had 1280 KB slots and 1408 KB of SPIFFS). A board still on the default table must be updated **once over USB** with the command above; OTA cannot change the partition table. The NVS partition does not move, so the configuration, the BSEC2 states and the queue are kept; SPIFFS is reformatted at the first start and `/config.json` is rewritten from the NVS copy. After this USB update, OTA works as before.
>
> If the upload stops at `Failed to connect to ESP32: No serial data received`, disconnect USB **and** the battery for about 10 seconds, reconnect and retry.

## SPIFFS image

The SPIFFS partition holds `/config.json` and, when installed from the portal, the CA certificates `/wifi_ca.pem` (WPA2-Enterprise) and `/mqtt_ca.pem` (custom CA for MQTT over TLS). The image is built from `data/config.json`:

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

At every wake-up the console prints the wake cause, the node identifier and the firmware version:

```text
[BOOT] Wake cause: POWER_ON_OR_RESET
========================================
SENNSE CNR | SENNSE-3734 | Firmware 0.0.19
========================================
[BOOT] Configuration: OK
```

`SENNSE-XXXX` (the last four hexadecimal digits of the Wi-Fi MAC address) tells nodes apart: it is also the name of the setup portal network and the `nodeId` attribute on ThingsBoard. Label each board with it.

## Onboarding

The configuration portal starts automatically when no complete configuration is stored.

1. Connect a phone or computer to the open Wi-Fi network `SENNSE-XXXX`, where `XXXX` are the last four hexadecimal digits of the node's MAC address.
2. The setup page usually opens by itself (captive portal). Otherwise open `http://192.168.4.1`. There is no login.
3. Fill in the form and select **Save and restart**. The node checks every value; if something is wrong, the page shows what to correct and nothing is saved. Otherwise the confirmation page summarizes the settings and the node restarts after 12 seconds by itself.

The Wi-Fi password, the device token and the LoRaWAN AppKey are never shown again: leave their fields empty to keep the stored values.

A configuration is accepted as complete when the SENNSE platform is configured (server, token and port), when LoRaWAN is enabled with valid credentials, or both. Wi-Fi is optional for a node that uses Ethernet only. If no device uses the portal for 15 minutes, the node switches the access point off and sleeps until the USER button is pressed, which opens the portal again.

> The setup network is open and the portal has no password: while it is active, anyone within Wi-Fi range can open it, and what is typed (including the Wi-Fi password and the device token) travels unencrypted over the air. Configure nodes where nobody else is within Wi-Fi range. See *Known limitations and security considerations* in [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md).

## Configuration

### Wi-Fi

| Portal field | Notes |
|---|---|
| Networks in range | 2.4 GHz networks found by the node, strongest first, with security type and signal. Tap one to fill in the name; *Search again* repeats the scan. |
| Network name (SSID) | Up to 31 characters. Optional for a node that uses Ethernet only. |
| Security | *WPA/WPA2 Personal* (default), *WPA2 Enterprise (PEAP)* or *WPA2 Enterprise (TTLS)*, both with MSCHAPv2. Institutional networks such as eduroam usually require PEAP. |
| Username, Outer identity | Enterprise only. Account name, up to 64 characters; the outer (anonymous) identity is optional, empty = username. |
| Password | 8 to 63 characters for WPA2 Personal; for Enterprise, the account password. Never shown again: empty keeps the stored password. |
| Server certificate (Enterprise) | PEM certificate of the authority that signed the RADIUS server certificate (ask the network administrators). Without it, the server is not verified. Empty keeps the installed certificate; *Remove* deletes it. |
| IP address | *Automatic (DHCP)* or *Static*. A static address applies to **Wi-Fi only**; the firmware assumes a /24 subnet, gateway `x.x.x.1` and DNS servers 1.1.1.1 and 1.0.0.1. |

Wi-Fi is used only for transmission and is switched off afterwards.

### Ethernet

Ethernet needs no configuration. At every transmission the PHY is powered, an address is obtained by DHCP (10-second limit) and the PHY is powered off again. When no cable is detected, the following transmissions skip Ethernet and the node checks it again about once an hour, so a cable plugged in later is used within an hour (or at once after a restart). The Ethernet host name is `SENNSE_CNR_TEST`. Ethernet always uses ThingsBoard, so a ThingsBoard configuration is needed for Ethernet delivery.

### SENNSE platform

The portal calls the data platform *SENNSE platform*; it is a ThingsBoard server reached over MQTT.

| Portal field | Default | Notes |
|---|---|---|
| Server | empty | Host name or IP address, up to 63 characters |
| Port | 1884 | MQTT port of the server, 1 to 65535. Ticking *Encrypted connection* changes 1883/1884 to 8884 (and back); an empty field means 1884 or 8884. |
| Device token | empty | Access token of the device on the platform, up to 31 characters. Never shown again: empty keeps the stored token. |
| Encrypted connection (TLS) | off | MQTT over TLS (since 0.0.19). Off keeps plain MQTT, as on the nodes installed before 0.0.19. |
| Maximum message size (Advanced) | 1024 | MQTT buffer size, 512 to 8192 bytes |
| Server CA certificate (Advanced) | none | PEM, up to 4 KB, optional: a CA trusted in addition to the built-in ones, for a TLS server whose certificate is not issued by Let's Encrypt (for example a development server). A tick box removes an installed certificate. |

The device sends telemetry to the device identified by the token. During each session it also reads its configuration from ThingsBoard shared attributes and checks for an OTA firmware assignment (see [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md)).

**MQTT over TLS.** With TLS the node always verifies the server certificate; there is no "insecure" mode. It trusts the Let's Encrypt roots built into the firmware (ISRG Root X1 and X2) and, if installed, the custom CA. Enter the server's **host name**, not its IP address: the name is checked against the certificate, and the TLS library of the firmware (mbedTLS 2.28) matches only DNS names. Production uses port 8884 on the host, forwarded to ThingsBoard's 8883. The server's certificate dates are checked once the clock is synchronized by NTP; before that (first session after a power-up, NTP unreachable) only the chain and the name are checked. A TLS session needs about 40-50 KB of free heap while it is open and adds a TLS handshake (a few hundred milliseconds to about 2 s) to every transmission. Errors are printed with a `[MQTT]` prefix; a rejected certificate is explained once per boot (chain presented by the server and the reason it is rejected).

### Moving installed nodes to MQTT over TLS

Nodes installed before 0.0.19 use plain MQTT. They switch to TLS in three steps, without visiting them:

1. **Server.** Enable MQTT over TLS on ThingsBoard (port 8883, forwarded from 8884 on the host) with a certificate for a DNS name (for example a Let's Encrypt certificate for `mqtt.<domain>`). Keep the plain MQTT port open.
2. **Firmware.** Upload 0.0.19 (or later) as an OTA package and assign it to the devices. The configuration is migrated with TLS **off**, so the nodes keep sending over plain MQTT. Check `firmwareVersion` and `mqttTls = false` in the client attributes.
3. **Switch.** On each device set the shared attributes `mqttServer` = the DNS name of step 1 and `mqttTls` = `true` (`mqttPort` is optional: switching TLS on changes port 1883/1884 to 8884). The node reads them in its next session and uses them from the following one. The change is a **trial**: if the node cannot connect with the new settings 3 times (a closed port fails 3 times within one session, a rejected certificate once per session), it restores the previous settings, connects again with them and reports the reason in the client attribute `mqttTransportStatus` (for example `reverted: server certificate rejected`). A successful connection confirms the change (`ok tls:8884`). A request that failed is not retried until its value changes.

Close the plain MQTT port only when every node reports `mqttTls = true` and `mqttTransportStatus` = `ok tls:...`. A node on the bench can instead be switched from the portal (factory reset), or with `tools/provision_node.py --tls [--mqtt-ca ca.pem]` over USB.

### LoRaWAN

| Portal field | Default | Notes |
|---|---|---|
| Use LoRaWAN | off | Enables LoRaWAN as a transport; the other fields appear when it is ticked |
| DevEUI | empty | 16 hexadecimal characters, MSB first (checked by the node) |
| JoinEUI (AppEUI) | empty | 16 hexadecimal characters, MSB first (checked by the node) |
| AppKey | empty | 32 hexadecimal characters, MSB first. Never shown again: empty keeps the stored key. |
| Port | 2 | Uplink FPort, 1 to 223 |

Register the device on the network server as LoRaWAN EU868, OTAA, class A. Then install the decoder [tools/lorawan/sennse_codec.js](tools/lorawan/sennse_codec.js) in the device profile (ChirpStack: *Device profile > Codec > JavaScript functions*). The decoder produces the same keys and values as the ThingsBoard telemetry.

### Device behavior and timing

| Portal field | Default | Notes |
|---|---|---|
| External sensor ports E0 and E1 | off | Probes ports E0 and E1 at every acquisition |
| If Ethernet is not connected | Wi-Fi first, then LoRaWAN | Alternative: LoRaWAN first, then Wi-Fi |
| Sample interval | 300 s, fixed | One acquisition every 5 minutes, required by the BME688 gas calibration (BSEC2 ULP mode); shown in the *This node* box |
| Send every | 10 minutes | 5, 10, 15, 30 minutes or 1 hour (stored as every 1, 2, 3, 6 or 12 acquisitions; a different stored value is kept and listed) |

The `bmeCalibrationMode` setting is no longer in the portal; it was stored and reported only and did not change how the firmware operates.

The deep-sleep time is added to the time the device spends awake, so the actual acquisition period is longer than the base interval.

## Default configuration

These values apply when nothing is stored and are identical to `data/config.json`:

| Key | Default | Key | Default |
|---|---|---|---|
| `onboardingCompleted` | `false` | `loraAppKey` | empty |
| `wifiSSID` | empty | `loraAppPort` | `2` |
| `wifiPassword` | empty | `connectionPriority` | `true` (ETH → Wi-Fi → LoRa) |
| `wifiAuthMode` | `psk` | `wifiEapUsername` | empty |
| `wifiEapIdentity` | empty | `sdLogEnabled` | `true` (microSD history on) |
| `staticIP` | `0.0.0.0` (DHCP) | `bmeCalibrationMode` | `true` |
| `thingsBoardToken` | empty | `externalSensorsEnabled` | `false` |
| `thingsBoardServer` | empty | `firmwareTitle` | `SENNSE` (fixed by the firmware) |
| `thingsBoardPort` | `1884` | `firmwareVersion` | `0.0.19` (fixed by the firmware) |
| `thingsBoardTls` | `false` (plain MQTT) | | |
| `maxMessageSize` | `1024` | `firmwareFailureRetries` | `12` |
| `loraEnabled` | `false` | `firmwarePacketSize` | `4096` |
| `loraDevEUI` | empty | `baseIntervalSeconds` | `300` (fixed) |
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

These signals take priority over the colours above (since 0.0.9):

| Signal | Meaning |
|---|---|
| White, steady | The USER button is held: keep holding for the factory reset |
| Red, three quick flashes, then red | Factory reset started: the button can be released |
| Magenta, blinking once a second | Setup portal active (network `SENNSE-XXXX`) |
| Green, steady | Settings saved; the node restarts after 12 s |

## Reset and reconfiguration

| Procedure | How | What is erased | What is kept |
|---|---|---|---|
| **Factory reset** | Hold the USER button until the LED, white while the button is held, flashes red three times (about 5 seconds; from deep sleep, the count starts when the node wakes up, so hold it a moment longer). | Configuration (NVS and `/config.json`), BSEC2 calibration states, the transmission queue, the record counter and the time reference. The whole NVS partition is erased. | microSD contents, firmware |
| **SPIFFS re-upload** | `pio run -e esp32_wroom -t uploadfs` | `/config.json`, replaced by `data/config.json` | All NVS data (queue, BSEC2 states, counter, backup configuration) |
| **ThingsBoard shared attributes** | Set the attributes on the device in ThingsBoard | Nothing. Only the listed parameters change (the MQTT transport `mqttTls`, `mqttPort`, `mqttServer` only as a trial that is rolled back if it fails). | Everything else |

After a factory reset or a template upload, the device opens the configuration portal at the next start.

> **Consequences.** A factory reset discards the BSEC2 calibration history and any samples still waiting in the queue. Samples that were never transmitted remain only on the microSD card. Use a factory reset only when all stored state must be removed. To change the configuration while keeping the calibration and the queue, use the SPIFFS re-upload, or shared attributes for the parameters they support.
>
> Neither procedure has been validated on the board as part of this release. Both are described from the source code.

You can also upload a `config.json` that already contains a complete configuration with `"onboardingCompleted": true`. The device then starts operating with it without opening the portal. Keep such a file out of version control.

## Further documentation

- [CHANGELOG.md](CHANGELOG.md): changes in each firmware release.
- [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md): firmware architecture, hardware driver APIs, sensors and BSEC2, power management, connectivity, data formats, configuration and OTA, known limitations and security considerations.
- [docs/build/BUILD.md](docs/build/BUILD.md): reproducible build environment.
- [docs/build/BUILD-VERIFICATION.md](docs/build/BUILD-VERIFICATION.md): build verification results and limits.
- [docs/build/dependency-manifest.json](docs/build/dependency-manifest.json): dependency versions, commits, hashes and license evidence.

The license of the SENNSE source code has not been defined yet. Third-party license texts are in `LICENSES/`. The license review of the distribution is not complete.

## Contact

Alberto Bucciero, CNR-ISPC: alberto.bucciero@cnr.it

## Funding

Built within the H2IOSC project – Humanities and Cultural Heritage Italian Open Science Cloud, funded by the European Union – NextGenerationEU, NRRP Mission 4 Component 2 Investment 3.1, project code IR0000029, CUP B63C22000730005.
