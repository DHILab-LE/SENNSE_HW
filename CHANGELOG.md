# Changelog

All firmware releases of the SENNSE node, newest first. Versions are compared by ThingsBoard as string prefixes, so no version may be a prefix of another (see [TECHNICAL_REFERENCE.md](TECHNICAL_REFERENCE.md)).

Source history in git: the initial commit is 0.0.2 with WPA2-Enterprise support. Releases 0.0.3 to 0.0.17 were developed and deployed without commits, so their sources are not in the history: their changes are summarized below and reach the repository together with 0.0.18. Cumulative patches of those stages are kept in [docs/](docs/) for reference.

Builds that were never releases: `0.0.9-wrap` (clock test), `phase-0.0.14` and `phase-0.0.15` (phase timing measurements), `m-0.0.18` (one-off migration of the four installed nodes to the production server; not kept, because it contained device tokens).

## 0.1.2 (2026-12-10, pre-release)

Pre-release: configuration over USB was tested on a second-generation board only; it becomes a release after a test on a third-generation node. Release assets per board (gen3, gen2, gen25): application, bootloader, partition table, `boot_app0.bin` and `SHA256SUMS`.

- Second-generation boards (AZ-Delivery ESP32 DevKit, Wi-Fi only), new PlatformIO environments with their own firmware titles and node names:
  - `esp32_gen2` (title `SENNSE-GEN2`, node `SENNSE_G2-XXXX`): AHT2x for temperature and humidity (DHT22 as fallback), ENS160 equivalent CO2 (its validity flag mapped to `data_co2Accuracy`), BH1750 illuminance; no pressure sensor, so `data_pressure` is never sent.
  - `esp32_gen25` (title `SENNSE-GEN25`, node `SENNSE_G25-XXXX`): DHT22 only and a 128x160 ST7735 TFT with a minimal driver (no graphics library); the screen keeps the last measurement during deep sleep.
  - No Ethernet, LoRaWAN, battery or microSD; `sensorModules` reports the board and its sensors. The third-generation image is unchanged by these environments.
- Console: the battery line was printed twice when neither the fuel gauge nor the charger answered.
- Configuration over USB: after a power-on or reset the node listens for 2 seconds on the serial port; a host can read its identity and write its complete configuration, without the setup portal (protocol in `docs/specs/serial-provisioning.md`, host tool `tools/provision_serial.py`). Prepares programming a node from the SENNSE platform in the browser.

## 0.1.1 (2026-12-10)

Includes every change of 0.1.0 below. Deployed by OTA on the four installed nodes on 2026-12-09. Decoder `tools/lorawan/sennse_codec.js` 2.0.0 must be installed on the LoRaWAN network server before the first node sends payload version 2.

- Wi-Fi: without a cached access point the node scans every channel and joins the strongest access point of the network, instead of the first one found in channel order. With several access points of the same network a node could join a distant one (-78 dBm instead of -63 dBm) and fail to transmit for long periods (about 50 minutes on one node).

## 0.1.0 (not released; ran on one node, superseded by 0.1.1)

Telemetry record version 2 (specification `docs/specs/telemetry-record-v2.md` in SENNSE_2.0). Every existing key keeps its meaning and unit.

- Record v2: `data_seq`, `data_tsSource` (`ntp`, `network`, `none`), `data_validity` (validity and saturation bits per quantity), `data_co2Accuracy` and `data_bsecStabilized` (BSEC2, minimum and all over the contributing channels), `data_channels` (channels in the averages), `data_cfgHash`.
- A value whose validity bit is clear is omitted from the JSON instead of being sent as 0 (environmental values, battery voltage, state of charge and rate, charger fields; `data_batteryPresent` only when the fuel gauge was read).
- Samples without a valid environmental reading are queued and sent on every transport, with battery, charger and microSD values.
- LoRaWAN payload version 2, 45 bytes: the 36 bytes of version 1, then sequence, validity, status and configuration hash. When the frame does not fit the data rate with the MAC answers in FOpts, the record is sent in the version 1 layout. Decoder `tools/lorawan/sennse_codec.js` 2.0.0 reads both versions; it must be deployed to the network server before the first 0.1.0 node.
- LoRaWAN `DeviceTimeReq` for nodes without NTP (after the join, then once a day): the clock is set from the network time (`data_tsSource = network`). Answered by the RAK7268V2 built-in network server in the test (clock within a few seconds of UTC); ChirpStack also answers it.
- New client attributes: `cfgCrc32`, `seqEpoch` (random identifier of the sequence counter, new after a factory reset), `sensorModules` (modules detected on each port, with the BME688 unique ID), `bsecVersion`. `bmeCalibrationMode` is no longer published; it is still read and has no effect.
- New shared attribute `sendChannelValues` (default false, configuration schema 7): per-channel values `data_ch_<int|e0|e1>_<quantity>` in the JSON over Wi-Fi and Ethernet, never over LoRaWAN. MQTT buffer at least 1536 bytes.
- BSEC2 state bound to the BME688 that produced it: its unique ID is stored with the state (`bmeId`), and a state saved by another sensor on the port is discarded. States saved by earlier firmware are restored once and then tagged.
- NVS queue schema 6 (BSEC2 accuracy and stabilization per channel, time source, configuration hash); schema 5 records are converted on read.
- microSD: records go to `records2_YYYY-MM.csv` with the provenance and per-channel columns; invalid fields are left empty. `tools/sd/sd_report.py` reads both file families.

LoRaWAN fixes (tested on one node with a RAK7268V2 gateway):

- LoRaWAN: the node transmits with LoRa modulation only. The FSK data rate (DR7) is removed from every channel after the join, after each downlink and before each uplink, so a network server cannot move the node to FSK, where LMIC never completed the TX/RX cycle.
- LoRaWAN: an uplink is attempted only when LMIC has nothing of its own pending (join, TX/RX, queued data or MAC answers), instead of failing with `TX_BUSY`.
- LoRaWAN: after a fresh join the MAC answers to the network (one uplink each, held by the 1% duty cycle) get up to 40 s on top of the attempt window, so the node no longer falls back to Wi-Fi; TX completion timeout 12 s to 15 s.
- LoRaWAN: the `TX complete` console line shows data rate, frequency and uplink counter, and marks MAC-only uplinks.
- Tested on one node with a RAK7268V2 gateway (built-in network server): join, uplinks at DR5, session resumed after deep sleep, backlog sent over LoRaWAN.

## 0.0.18 (2026-12-01)

- New setting `sdLogEnabled` (NVS schema 6, migration from schema 5): the local history on the microSD card can be switched off from the portal ("Local history on the microSD card") or with the shared attribute of the same name. When off, the card is never powered.
- `sdLogEnabled` published as a client attribute.
- Deployed by OTA on the four installed nodes.

## 0.0.17 (2026-11-30)

- Battery presence detection: a cell is present when the fuel gauge is valid and reads at least 2.5 V; on external power at 4.10 V or more the reading is ambiguous and the firmware briefly disables charging (at most 1.5 s, at most once an hour) to see whether the gauge keeps reading a cell.
- Without a cell, `batteryPresent` is false and voltage, state of charge and rate are sent as 0.

## 0.0.16 (2026-11-30)

- Node identifier `SENNSE-XXXX` (last two bytes of the Wi-Fi MAC address) in the start-up banner and as the `nodeId` attribute; the same name is used for the setup portal network.
- Fixed: when Ethernet was skipped, the attributes reported `connectionType = Ethernet` with an empty MAC and IP address, and the console showed an `esp_eth_ioctl` error. Each transport attempt now sets the current connection.

## 0.0.15 (2026-11-29)

- Shorter cycles, from phase-by-phase measurements: no pauses when switching Wi-Fi off, no second microSD mount when the card is missing, shorter MQTT flush. Transmission cycle 7.9 s to 5.0 s; first cycle after start-up 18.8 s to 15.1 s.

## 0.0.14 (2026-11-28)

- Fast Wi-Fi reconnection after deep sleep with the access point's BSSID and channel kept in RTC memory; the Wi-Fi driver no longer rewrites its copy in NVS.
- Removed fixed pauses in the queue upload, before the server connection and in the association polling. Transmission cycle 10 s to 8 s.

## 0.0.12 and 0.0.13 (2026-11-28)

- Fuel gauge temperature compensation (RCOMP) using the BME688 temperature.
- Charge restart threshold raised from 4.0 V to 4.18 V, so a charge stopped by the safety timer in the constant-voltage phase is completed.
- Ethernet without link is skipped by the following transmissions and retried about once an hour (only when Wi-Fi or LoRaWAN is configured).
- Without a ThingsBoard client the node goes to deep sleep instead of staying awake.
- Removed a log line printed at every cycle for a reserved PoE power domain.

## 0.0.11 (2026-11-28)

- The first cycle after a start-up (not a deep-sleep wake-up) transmits at once instead of after a full transmission interval.

## 0.0.10 (2026-11-28)

- Factory reset with the USER button also in short cycles: the node waits for the button to be released before deep sleep, so the 5-second count is no longer restarted by an immediate wake-up.

## 0.0.9 (2026-11-28)

- Status LED signals for reset and portal: white while the button is held, red flashes when the reset starts, magenta blinking while the portal is active, green after saving.
- Recursive mutex around the power-domain register shared by the button task and the main loop.
- Explicit answers to captive-portal checks.

## 0.0.7 and 0.0.8 (2026-11-28)

- LoRaWAN session kept in RTC memory and restored after deep sleep, instead of a new OTAA join at every transmission; a new join after a start-up, after a key change or when the stack asks for it.
- New setup portal: SENNSE and CNR-ISPC logos, node summary, list of visible Wi-Fi networks, Enterprise and LoRaWAN fields only when needed, send interval in minutes, summary page. Open access point without login (0.0.8), active only during onboarding and closed after 15 minutes without clients. Secrets are never sent back to the page.
- NTP request as soon as the node has an address, and a wait at the end of the session only when the clock is not reliable or was synchronized more than 6 hours earlier.

## 0.0.6 (2026-11-28)

- Binary records with CRC32 in the NVS transmission queue (155 bytes instead of up to 1,411 bytes of JSON), queue schema 5; old JSON records are still read.

## 0.0.5 (2026-11-28)

- System time is used only after an SNTP synchronization since the last start-up; until then records carry no timestamp (after an OTA update samples were dated 2019).
- BSEC clock restarted after every start-up that is not a deep-sleep wake-up.
- A session starts at the transmission interval even when the current sample is invalid, so a node with a faulty sensor still receives OTA updates.
- Device attributes sent in one message and only when changed; LoRaWAN AppKey no longer published; OTA window only when another version is assigned; Ethernet without link gives up after 6 s.

## 0.0.4 (2026-11-28)

- BSEC clock fixes: offsets in RTC memory reset after a software restart (an OTA update had moved the RTC variables), and a 64-bit clock so that BSEC keeps measuring after 49.7 days of continuous operation.

## 0.0.3 (2026-11-28)

- Charger safety timer set to 12 hours, and automatic charge restart (at most once an hour) when the charger stops with external power present, normal thermistor and the cell between 2.5 V and 4.0 V.

## Before 0.0.3 (2026-11-27 and 2026-11-28, still reported as 0.0.2)

- Partition table with two 1920 KB OTA slots and a 128 KB SPIFFS (`partitions_sennse.csv`).
- BSEC in ultra-low-power mode with a fixed 300-second sampling interval; BSEC state kept in RTC memory and saved to NVS every 6 hours, with its clock.
- NVS transmission queue as a ring buffer; Wi-Fi association retried only when the network, not the server, fails.
- Dead code removal; fixed the "Max Message Size" portal field, which never reached the device.
- Portal: "Show password" option and diagnostic log of the Enterprise credentials (lengths and flags only, never the password).

## 0.0.2 (initial commit)

- Original firmware with WPA2-Enterprise Wi-Fi (PEAP and TTLS with MSCHAPv2, optional CA certificate), configuration schema 5.
