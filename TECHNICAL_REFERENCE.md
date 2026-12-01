# SENNSE firmware 0.0.2 – Technical reference

This reference is for developers who maintain or extend the SENNSE firmware. It describes the implementation in the delivered source code. Building, flashing and day-to-day configuration are covered in the [README](README.md); the build environment is described in [docs/build/](docs/build/BUILD.md).

## Contents

1. [Validation status](#1-validation-status)
2. [Firmware architecture](#2-firmware-architecture)
3. [Hardware components and driver APIs](#3-hardware-components-and-driver-apis)
4. [Sensors and BSEC2](#4-sensors-and-bsec2)
5. [Power and battery management](#5-power-and-battery-management)
6. [Connectivity](#6-connectivity)
7. [Data management](#7-data-management)
8. [Configuration and OTA](#8-configuration-and-ota)
9. [Known limitations and security considerations](#9-known-limitations-and-security-considerations)

---

## 1. Validation status

This document separates three levels of evidence:

| Level | Meaning |
|---|---|
| **Implemented** | Behavior read from the source code of release 0.0.2. Unless marked otherwise, every statement in this document is at this level. |
| **Verified** | Confirmed by a test |
| **To be validated** | Depends on the hardware or the environment and has not been confirmed |

**Verified**

- The build of the `esp32_wroom` environment and of the SPIFFS image, as described in [docs/build/BUILD-VERIFICATION.md](docs/build/BUILD-VERIFICATION.md).
- The LoRaWAN decoder `tools/lorawan/sennse_codec.js` was checked against the firmware encoder by code comparison: offsets, types, scale factors, flags and keys match. It has not been tested against live frames of release 0.0.2.
- During development, earlier firmware builds completed an OTAA join and uplinks to a ChirpStack network server near the gateway (October 2026). Those builds used an earlier payload format, so this does not validate the 0.0.2 payload.
- MQTT over TLS (0.0.19), server side only: on the local ThingsBoard (`SENNSE/server/local`, MQTTS on 8883/8884 with a development CA) a Python client running the firmware's MQTT sequence (`tools/tb_node_test.py --tls`) connected with chain and name verification (TLS 1.2 offers `ECDHE-RSA-AES256-GCM-SHA384`, which mbedTLS 2.28 supports) and the shared attributes `mqttTls`/`mqttPort` came back in the attribute response; an unknown CA, a wrong name and TLS on the plain port were rejected. The date conversion of the certificate check was compared with `calendar.timegm` on 2007 dates. **The firmware's TLS path, the remote switch with rollback and OTA over TLS have not been run on a board yet.**

**To be validated on the board for release 0.0.2.** Runtime behavior in general, in particular:

- sensor acquisition and BSEC2 state handling;
- microSD logging;
- the Ethernet, Wi-Fi and LoRaWAN transports, and LoRaWAN range;
- ThingsBoard shared attributes and OTA;
- charger and fuel-gauge readings, battery detection and LED states;
- PoE operation;
- current consumption;
- the reset and reconfiguration procedures.

Wherever an item requires the board schematics or further hardware tests, this document says so and draws no conclusion.

---

## 2. Firmware architecture

### 2.1 Source organization

| Path | Content |
|---|---|
| `src/app/main.cpp` | Arduino `setup()` / `loop()`, delegating to `Application` |
| `src/app/application.cpp` | Start-up sequence and the acquisition cycle |
| `src/app/transmission.cpp` | Transport selection and fallback, ThingsBoard session, OTA check |
| `src/app/user_button.cpp` | USER button task, wake-hold detection, factory reset |
| `src/core/board_support.cpp`, `board_power.cpp` | Board initialization, power domains, interlocks, deep-sleep preparation |
| `src/core/*_driver.cpp` | Device drivers: TCA6408A, TCA6507, MAX17048, BQ25186, OPT3004 |
| `src/core/external_opt3004_access.cpp` | Guarded I²C session for the external OPT3004 sensors |
| `src/core/led_controller.cpp` | Status LED |
| `src/core/sensors.cpp` | BME688/BSEC2, OPT3004, power readings and aggregation into `Data` |
| `src/core/sd_card.cpp`, `sd_log.cpp` | microSD power, mount and CSV logging |
| `src/core/data_buffer.cpp`, `data_buffer_record.h` | NVS transmission queue, record sequence counter, telemetry publishing |
| `src/core/telemetry_record.cpp` | Common record: quantization, JSON and 36-byte binary encoding |
| `src/core/network.cpp` | Ethernet, Wi-Fi, ThingsBoard connection, NTP |
| `src/core/lora.cpp` | LMIC integration, OTAA join and uplink |
| `src/core/thingsboard_client.cpp`, `tb_controls.cpp`, `ota.cpp` | MQTT client, shared and client attributes, OTA |
| `src/core/cloud_transport.cpp`, `src/include/mqtt_ca_bundle.h` | MQTT transport: plain or TLS client, certificate verification and diagnostics, remote transport change with rollback (since 0.0.19); built-in root CAs |
| `src/core/onboarding.cpp` | Access point, captive DNS and setup portal pages (design source: `tools/portal_preview/`; stylesheet and logos compressed into `portal_assets.h` by `tools/portal_assets.py`) |
| `src/core/config.cpp` | `DeviceConfig`, defaults, SPIFFS/NVS persistence and migration |
| `src/core/serial_log.cpp` | Console summary of each sample |
| `src/include/` | Public headers; `*_registers.h` hold register maps (definitions only) |
| `include/lmic_project_config.h` | LMIC project configuration, selected through `ARDUINO_LMIC_PROJECT_CONFIG_H` |
| `include/customer_sd_log_filter.h` | Included in every compilation unit (`-include`). It suppresses the expected "no card" errors of the Arduino SD driver unless `SENNSE_DEBUG_LOGS` is defined. |

### 2.2 Pin assignment (`src/include/pins.h`)

| GPIO | Function | GPIO | Function |
|---:|---|---:|---|
| 0 | BOOT | 19, 21, 22 | RMII TXD0, TX_EN, TXD1 |
| 2 | EN_LAN (strapping pin) | 23 | RMII MDC |
| 4 | LoRa NSS | 25, 26, 27 | RMII RXD0, RXD1, CRS_DV |
| 5 | LoRa RESET | 32, 33 | I²C SDA, SCL |
| 12 | SD CS | 34, 35 | LoRa DIO1, DIO0 (input only) |
| 13, 14, 16 | SPI MISO, SCK, MOSI (SD and LoRa) | 36 | Ethernet PHY interrupt (input only; configured, not used) |
| 15 | USER button (active low, external pull-up) | 39 | Charger interrupt (input only) |
| 17 | RMII 50 MHz clock | 18 | RMII MDIO |

### 2.3 Application cycle

Every wake-up from deep sleep is a full restart: RAM contents are lost, except the variables in RTC memory: `cycleTick`, and two time-reference variables in `data_buffer.cpp` that are not used to time-stamp records.

**`Application::setup()`**

1. `beginConsole()`: serial console at 115200 baud and the wake cause (`TIMER`, `USER_BUTTON`, `POWER_ON_OR_RESET`). It also starts measuring a button press that woke the device.
2. `initializeBoard()`: I²C, power expander with every domain off, charger interrupt, LED blue, Ethernet PHY off. A failure halts the device.
3. `startUserButton()`: button task (factory reset).
4. `loadConfiguration()`: SPIFFS, then NVS (see [section 8](#8-configuration-and-ota)). Without a complete configuration, `runOnboarding()` serves the portal until the node restarts after a save, or until 15 minutes pass with no device connected (then `sleepUntilButton()`: deep sleep, woken by the USER button only).
5. `startServices()`: increments `cycleTick`, allocates the ThingsBoard client, initializes the fuel gauge and the charger (`sensorSetup()`) and configures NTP.

**`Application::loop()`**, one pass per wake-up:

```text
acquireSample()        sensors (internal, then E0 and E1 if enabled), sequence number, timestamp
processSample()        console -> microSD record -> NVS queue -> transmission when due
flushDeliveryEvents()  delivery log on the microSD card
enterDeepSleep()       BSEC2 state save -> all domains off -> timer + USER button wake-up
```

- A transmission is due when `cycleTick >= dataSendEvery`. After an attempt, successful or not, `cycleTick` returns to 0. `cycleTick` is kept in RTC memory. After a boot that is not a deep-sleep wake-up (power-on, factory reset, portal save, OTA), `startServices()` sets `cycleTick = dataSendEvery - 1`, so the first cycle transmits (log `[SCHEDULE] First cycle after start-up: transmitting now`; since 0.0.11).
- If the ThingsBoard client could not be allocated, `loop()` retries once and otherwise goes to deep sleep; the next wake-up boots again (since 0.0.13; before, it stayed awake in a 1 s loop).
- **Button held at sleep time (since 0.0.10).** `UserButton::waitForRelease()` runs before the power domains go off (and before the portal's 15-minute sleep). While the button is held it waits for the release, at most 7 s, so the button task can complete the 5-second factory-reset count. Before, a cycle without transmission (about 3 s awake) went to sleep with the button held; the EXT0 wake-up (low level) was immediate and the count restarted from zero, so a long press never reached the reset.
- A sample without a valid environmental reading (no valid BME688) is logged on the microSD card only. When a transmission is due, the samples already queued are still sent.
- The wake-up period is fixed at 300 s (`SAMPLE_INTERVAL_SECONDS`, BSEC2 ULP); the sleep time is 300 s minus the time spent awake. Wake sources are the timer and the USER button (EXT0, low level).

### 2.4 Timing of a cycle

The time spent awake adds to the sleep interval. The main bounds in the code are:

| Step | Bound |
|---|---|
| BME688/BSEC2 sample, per sensor | Up to 15 s (one ULP measurement) |
| OPT3004 conversion | About 100 ms; timeout 1 s (internal) or 1.5 s (external) |
| Ethernet | 6 s without link (no cable), otherwise 10 s for an IP address. After a session without link, Ethernet is skipped for about an hour (see section 6.1). |
| Wi-Fi | 3 attempts. Each waits up to 15 s for association, then up to 3 ThingsBoard connection attempts 2 s apart (only one after a rejected server certificate). |
| MQTT over TLS | Per connection: TCP connect up to 8 s, handshake up to 12 s (typically about 1-2 s, to be measured on the board). After a boot that is not a deep-sleep wake-up, up to 3 s more waiting for the first NTP answer before the handshake (the same wait otherwise happens at the end of the session). |
| Shared-attribute request | Up to 5 s |
| OTA assignment check | Only when the shared attributes report another firmware version (or do not arrive): 5.5 s, plus the full download time |
| LoRaWAN, per record | Join (first session after a boot that is not a deep-sleep wake-up): window boost 3.8 s; up to 3 attempts of 6 s, plus up to 12 s for the uplink to complete |

The worst case of a cycle with every transport failing is therefore much longer than the base interval. This has not been measured.

---

## 3. Hardware components and driver APIs

### 3.1 Common I²C layer (`i2c_bus.h`, namespace `BoardI2C`)

The bus runs at 400 kHz with a 50 ms timeout on GPIO32/GPIO33. Helpers: `begin()`, `probe()`, `probeRaw()`, `read8()`, `write8()`, `writeBlock()`, `read16BE()`, `write16BE()`, `write16BEWithResult()`, `scan()`.

| Address | Device | Present on the bus |
|---:|---|---|
| 0x21 | TCA6408A power expander | Always |
| 0x36 | MAX17048 fuel gauge | Always |
| 0x6A | BQ25186 charger | Always |
| 0x45 | TCA6507 LED driver | Always (shutdown while its EN line is low) |
| 0x45 | OPT3004 on port E1 | While E1 is powered |
| 0x44 | OPT3004, internal / port E0 | While the internal domain or E0 is powered |
| 0x76 | BME688, internal / port E0 | While the internal domain or E0 is powered |
| 0x77 | BME688 on port E1 | While E1 is powered |

**Address guard.** Every `BoardI2C` function refuses address 0x45 unless `BoardPower::tca6507AccessAllowed()` confirms that both external ports are off. `probeRaw()` then returns `ADDRESS_BLOCKED_RESULT` (6). The guard is checked again between the write and read phases of a transfer.

### 3.2 TCA6408A I/O expander (power domains)

| Item | Detail |
|---|---|
| Function | Enable lines of the switched power domains; input P7 = SUPPLY_STATUS |
| Files | `tca6408_registers.h`, `tca6408_driver.h/.cpp` (register level); `board_power.h/.cpp` (policy) |
| Register access | `Tca6408Driver`: `readRegister`, `writeRegister`, `readInput`, `readOutput`, `writeOutput`, `read/writeConfiguration`, `read/writePolarity`. Single-byte transfers through `BoardI2C`; the driver caches nothing. |
| Policy API | `BoardPower::begin`, `set(Domain, bool)`, `isEnabled`, `allOff`, `supplyStatus`, `getOutputState`, `isShadowValid`, `isReady`, `tca6507AccessAllowed`, `externalOpt3004AccessStateConfirmed` |

| Port | Net | `BoardPower::Domain` |
|---|---|---|
| P0 | EN_SD | `SD` |
| P1 | EN_LORA | `LORA` |
| P2 | EN_SENS_INT | `SENSOR_INTERNAL` |
| P3 | POE_MPS | `POE_MPS_RESERVED` (rejected by `set()`) |
| P4 | EN_SENS_E0 | `SENSOR_EXTERNAL_0` |
| P5 | EN_SENS_E1 | `SENSOR_EXTERNAL_1` |
| P6 | EN_LED | `LED` |
| P7 | SUPPLY_STATUS (input) | Read with `supplyStatus()` |
| GPIO2 | EN_LAN | `LAN` (not on the expander; `set()` rejects it, and the network code drives GPIO2 directly) |

`BoardPower::set()` writes the output register, reads it back and only then updates its cached state (*shadow*). It enforces these interlocks:

- Enabling INTERNAL turns E0 off, and enabling E0 turns INTERNAL off: they share addresses 0x44 and 0x76.
- E0 and E1 are mutually exclusive.
- Before an external port is enabled, the LED driver is put into shutdown, and address 0x45 stays reserved until the port is confirmed off on both the output latch and the pin level.

**Precautions.**

- Do not write the output register with `Tca6408Driver` directly while `BoardPower` is in use. This bypasses the interlocks and makes the shadow wrong.
- After any failure the shadow is marked invalid and `set()` refuses all changes; call `allOff()` to recover.
- The polarity and system-level meaning of SUPPLY_STATUS have not been confirmed, and the application does not use it.

### 3.3 TCA6507 LED driver

| Item | Detail |
|---|---|
| Function | RGB status LED (common anode): P0 blue, P1 green, P2 red |
| Files | `tca6507_registers.h`, `tca6507_driver.h/.cpp`; `led_controller.h/.cpp` (`StatusLed::set(Color)`, `setOverride(Color)`, `clearOverride()`); colour policy in `BoardSupport::showPowerState()` |
| Priority signals (0.0.9) | `setOverride()` takes priority over `set()`, which then only records the requested colour (shown again by `clearOverride()`); `set(OFF)` still switches the LED off and ends the override. Used by the USER button task (white while held, three red flashes and steady red when the factory reset starts) and by the setup portal (magenta blinking at 1 Hz, steady green after a save). |
| Concurrency | The USER button runs in its own FreeRTOS task. `BoardPower::begin/set/allOff` and the `StatusLed` functions hold one recursive mutex (`BoardPower::Lock`), because `BoardPower::set()` rewrites a cached output register and both modules call each other. Individual I²C transfers are serialized by the `Wire` library. |
| API | `probe`, `readRegister`, `writeRegister`, `setOutputs`, `writeSelect` (three Select registers in one auto-increment transfer), `allOff`, `setMaximumIntensity`, `setBlinkTiming` |
| Limitations | The EN pin is the `LED` power domain, not a driver function. `StatusLed::set()` returns `false` with no bus activity while an external port is powered. |
| Precautions | Every access is subject to the 0x45 guard. Do not drive the LED from code that runs while E0 or E1 is powered. The intensity depends on the channel resistors fitted on the board, which are not documented here. |

### 3.4 MAX17048 fuel gauge

| Item | Detail |
|---|---|
| Function | Cell voltage, state of charge (SOC), charge/discharge rate, alerts |
| Files | `max17048_registers.h`, `max17048_driver.h/.cpp` |
| Used by the application | `begin()` (VERSION read only), `read()` (VCELL, SOC, CRATE, STATUS), `setRcomp()` (temperature compensation, since 0.0.12) |
| Typed API | `readVoltageVolts`, `readStateOfChargePercent` (not clamped, range about 0–256 %), `readRatePercentPerHour`, `readDeviceVersion`, `readStatus`; alert configuration: `setLowSocAlertThresholdPercent`, `setVoltageAlertThresholdsMillivolts`, `setVresetAlertEnabled`, `setVresetThresholdMillivolts`, `setVresetComparatorEnabled`, `setSocChangeAlertEnabled`, `clearAlertOutput`, `clearStatusFlag`, `setHibernateThresholds` |
| Commands | `requestQuickStart()` and `requestPowerOnReset()` return `Max17048CommandResult`. An ACK does not prove execution; for POR the datasheet expects no ACK. |
| Raw access | `readRegister`/`writeRegister` (typed; refuse read-only, mixed and special entries) and `readRegisterRaw`/`writeRegisterRaw` (no validation) |
| Temperature compensation | Every cycle with a valid BME688 reading, `compensateFuelGaugeTemperature()` (`sensors.cpp`) sets CONFIG.RCOMP with the datasheet formula and the generic-model values: RCOMP = 0x97 + (T − 20) × (−0.5) above 20 °C, 0x97 + (T − 20) × (−5.0) below, clamped to 0–255 and rounded. T is the board temperature, used as an estimate of the cell temperature. The register is written only when the value changes (log `[POWER] Fuel gauge RCOMP set to 0x95 for 23.2 C`); a gauge POR restores 0x97. |
| Limitations | The firmware loads no custom battery model, so the gauge runs on its generic model. The MAX17048 does not use the cell capacity: SOC comes from the voltage model. A model for a specific cell is produced by the manufacturer's characterization and cannot be derived by the firmware. During the 300 mA charge of 28/11/2026 (constant current, so the true SOC should rise linearly) the reported SOC rose at about 9, 13 and 5 %/h in three voltage ranges. The TABLE window (0x40–0x7F) and its unlock keys are not handled by any API. |
| Precautions | See [section 9](#9-known-limitations-and-security-considerations), *MAX17048 ModelGauge*. |

### 3.5 BQ25186 charger

| Item | Detail |
|---|---|
| Function | Single-cell charger and power path; reports input power good, charge state and faults |
| Files | `bq25186_registers.h` (TI datasheet Rev. A), `bq25186_driver.h/.cpp` |
| Used by the application | At every wake-up, `begin(4200, 300)` disables the I²C watchdog and sets the charge voltage to 4.20 V and the fast-charge current to 300 mA (two 2900 mAh 18650 cells in parallel, about 0.05C per cell; 100 mA until 27/11/2026, too low for the board's load). The input current limit stays at the chip default (500 mA) and is shared with the load. The safety timer is raised from the factory 6 h to the 12 h maximum (written only when different). A full charge of both cells takes about 20 h, so when the charger reports "not charging" with VIN power-good, thermistor normal and the cell between 2.5 V and 4.18 V (4.0 V until 0.0.11; the 12 h timer can expire in the constant-voltage phase, seen at 4.185 V, and the automatic recharge does not resume a timed-out charge; a cell that finished normally reports "charge done" and is not restarted), the firmware toggles `CHG_DIS` to restart the charge, at most once an hour (`restartStalledCharge()` in `sensors.cpp`, log line `[POWER] Charger: not charging ... restart sent`). `read()` runs at start-up and after the sensor acquisition; STAT1 is therefore read twice per cycle and its read-to-clear bits (safety timer flag) are usually consumed by the first read. |
| Status API | `readLiveStatus` (STAT0; no side effects), `readAndClearStatus1` (STAT1; consumes RC bits), `readAndClearFlags` (FLAG0; read-to-clear), `readDeviceId`, `readConfiguration`, `readInterruptMasks` |
| Configuration API | `setChargeVoltageMillivolts`, `setFastChargeCurrentMilliamps`, `setChargingEnabled`, `setPrechargeMultiplier`, `setTerminationCurrent`, `setPrechargeVoltage`, `setRechargeThreshold`, `setInputCurrentLimitMilliamps`, `setSafetyTimer`, `setWatchdog`, `setThermalRegulation`, `setSafetyTimerSlowEnabled`, `setSysRegulation`, `setSysMode`, `setThermistorThresholds`, thermistor options, `setInterruptMasked` |
| Mode commands | `enterShipMode`, `enterShutdownMode`, `requestSoftwareReset`, `requestHardwareReset`. All return `Bq25186CommandResult`; an ACK confirms only the I²C write. |
| Raw access | `readRegister` (typed), `writeRegister` (normal RW registers only), `readRegisterRaw`/`writeRegisterRaw` (no validation) |
| Interrupt | CHG_INT on GPIO39, falling edge, sets a pending flag. FLAG0 is read only when that flag is set; otherwise only STAT0 and STAT1 are read. |
| Precautions | See [section 9](#9-known-limitations-and-security-considerations), *BQ25186*. The charge settings must match the installed cell; the cell type is not defined by the firmware. |

### 3.6 OPT3004 ambient light sensors

| Item | Detail |
|---|---|
| Function | Illuminance in lux. Single-shot conversion of 100 ms with automatic full-scale range; the sensor returns to shutdown afterwards. |
| Files | `opt3004_registers.h`, `opt3004_driver.h/.cpp`, `external_opt3004_access.cpp`, `i2c_bus.h` (`ExternalOpt3004Access`) |
| Internal sensor (0x44) | `Opt3004Driver::begin()` (checks the manufacturer ID) and `readLux()`, through the regular `BoardI2C` API |
| External sensors | E0 at 0x44, E1 at 0x45. `readExternalIds()` and `readLuxExternal()` take a `BoardI2C::ExternalOpt3004Access` session. |
| Register access | Every documented register can be read. Only Configuration, Low Limit and High Limit can be written. Reading Configuration can clear its interrupt flags. |
| Limitations | A conversion with the overflow flag set is reported as a failure. The sensor's interrupt output is not used. |

**External access session.** `ExternalOpt3004Access::begin(externalConfigured, address)` succeeds only when all of the following hold:

- external sensors are enabled in the configuration;
- exactly one external port is on, confirmed on both the output latch and the pin, and it matches the address;
- the internal domain is off;
- the LED driver is in shutdown.

A session object can be started once, and it allows one `probe()`, which must come before any register access. Every transaction re-checks the conditions. Any failure *revokes* the session, permanently for that object, and the regular `BoardI2C` functions stay blocked for 0x45 throughout. Revoking a session switches no power and stops no conversion: the caller must switch the port off with `ExternalSensorPorts::off()` or `BoardPower`.

### 3.7 BME688 environmental sensors

| Item | Detail |
|---|---|
| Function | Temperature, relative humidity, pressure and CO2-equivalent, through the Bosch BSEC2 library |
| Files | `sensors.h/.cpp` |
| Libraries | Bosch BME68x Sensor Library 1.3.40408, Bosch BSEC2 1.10.2610 (algorithm 2.6.1.0) |
| Addresses | Internal and E0: 0x76; E1: 0x77 |
| Public API | `sensorSetup()`, `sensorRead()`, `saveBsecConfig()`, `checkBmeStatus()`. The BSEC2 instances are internal to `sensors.cpp`. |
| Limitations | See [section 4](#4-sensors-and-bsec2) |

### 3.8 SX1276 LoRa radio

| Item | Detail |
|---|---|
| Function | LoRaWAN EU868 transceiver |
| Files | `lora.h/.cpp`, `include/lmic_project_config.h`, LMIC flags in `platformio.ini` |
| Stack | MCCI LoRaWAN LMIC 4.1.1: `CFG_eu868`, `CFG_sx1276_radio`, `DISABLE_PING`, `DISABLE_BEACONS` (class A only) |
| Pins | NSS GPIO4, RESET GPIO5, DIO0 GPIO35, DIO1 GPIO34; no RX/TX switch pin; SPI at 1 MHz on the bus shared with the SD card |
| API | `loraBegin()`, `loraBoostJoinWindow()`, `loraJoinAndSend(record, attempts, perAttemptMs)`, `loraEnd()`, `loraIsInitialized()` |
| Register access | None. The radio is accessed only by LMIC through its HAL. |
| Precautions | See [section 6.4](#64-shared-spi-bus-lora-and-microsd) and [section 9](#9-known-limitations-and-security-considerations), *SX1276* |

### 3.9 LAN8720A Ethernet PHY

| Item | Detail |
|---|---|
| Function | 10/100 Mbit/s Ethernet through the ESP32 RMII MAC |
| Files | `network.h/.cpp` |
| Configuration | `ETH_PHY_LAN8720`, PHY address 0, MDC GPIO23, MDIO GPIO18, `ETH_CLOCK_GPIO17_OUT` (the ESP32 provides the 50 MHz RMII clock on GPIO17), no PHY power pin. The PHY supply is switched by GPIO2 (EN_LAN). |
| API | `startEthernetForTransmission(timeoutMs)`, `stopEthernetAfterTransmission()`, `setupNetworkConnection()`; link events in `WiFiEvent()` |
| Register access | None. The PHY is managed by the Arduino `ETH` class and the ESP-IDF Ethernet driver. |
| Limitations | See [section 9](#9-known-limitations-and-security-considerations), *LAN8720A* |

---

## 4. Sensors and BSEC2

### 4.1 Acquisition sequence (`sensorRead()`)

1. **Internal.** The `SENSOR_INTERNAL` domain is selected (all others confirmed off first). The internal BSEC2 instance is initialized and a sample is acquired, then the OPT3004 is measured. The domain is switched off and the switch-off is confirmed.
2. **External, only if `externalSensorsEnabled` is set and step 1 confirmed the internal domain off.** All sensor domains are confirmed off and the LED driver is put into shutdown. Then **E0** is powered, its BME688 (0x76) and OPT3004 (0x44) are acquired, and E0 is switched off. After E0 is confirmed off, the same is done for **E1** (BME688 0x77, OPT3004 0x45). If a power-off cannot be confirmed, the following acquisition is skipped.
3. A final best-effort switch-off of every sensor domain.
4. **Aggregation.** The temperature, humidity, pressure and CO2-equivalent values are averaged over the channels with a valid BME688 sample. The dew point is computed from the averaged temperature and humidity (Magnus formula, a = 17.62, b = 243.12 °C). Brightness is the average of the valid light sensors.
5. The fuel gauge and charger readings are added (section 5).

Per channel, `SensorChannelData` records `configured`, `present`, `bmeAvailable`, `bmeValid`, `lightAvailable`, `lightValid` and the values. Only the aggregated values are transmitted; the per-channel values are kept on the console and in the NVS queue.

A BME688 sample is **valid** when all four outputs were produced inside the acquisition window and are plausible:

- temperature between −40 and 85 °C;
- humidity between 0 and 100 %;
- pressure between 300 and 1100 hPa;
- CO2-equivalent at least 0.

### 4.2 BSEC2 configuration

- Configuration blob: `bme688_sel_33v_300s_4d` from the BSEC2 package (BME688, 3.3 V, 300 s ultra-low-power rate, 4-day calibration history). Until 27/11/2026 the 3 s low-power blob was used; its CO2-equivalent never left the initial 500 ppm (accuracy 0).
- Subscribed outputs, at `BSEC_SAMPLE_RATE_ULP`:
  - heat-compensated temperature;
  - heat-compensated humidity;
  - raw pressure;
  - CO2-equivalent;
  - stabilization status (subscribed but not used to judge validity).
- One BSEC2 instance per sensor. The internal instance uses static memory; the E0 and E1 instances are allocated on first use.
- **Each wake-up starts BSEC2 from scratch:** `begin()`, `setConfig()`, then the saved state is restored (from RTC memory after deep sleep, from NVS otherwise; NVS is written every 6 h) and BSEC2 runs until one valid output is produced (timeout 15 s).
- **Time base:** BSEC2 requires increasing timestamps. `beginBsec()` passes `bsecClockMs()`, the RTC timer in milliseconds, which counts from power-on through deep sleep (Bsec2's default `millis()` restarts at every wake-up). The clock is kept in 64 bits (`bsecClock64Ms()`, RTC timer plus `bsecClockOffsetMs`) and handed to Bsec2 modulo 0xFFFFFFFF. Bsec2 adds 0xFFFFFFFF ms per overflow it sees, but its counter restarts at 0 with every boot, so after each `begin()` `bsecPrimeOverflowCounter()` brings it to the right value through the public `getTimeMs()`; without it BSEC would see time go back after 49.7 days and stop measuring. The clock value is saved with each NVS state write (key `clock`); after a boot that is not a deep-sleep wake-up the RTC offset is reset (RTC memory survives a software restart, but a new image can move its variables) and the clock resumes from the saved value plus 300 s. The I²C callbacks are the BME68x library's `bme68xI2cRead/Write`.
- **Cycle:** the sample interval is fixed at `SAMPLE_INTERVAL_SECONDS` = 300 s, measured from wake-up to wake-up (the sleep time is 300 s minus the time spent awake), to match the ULP rate.
- The console prints `BSEC: CO2eq accuracy N/3 | stabilization | status | time` after each acquisition. Accuracy rises from 0 to 3 as BSEC2 calibrates (the 4-day configuration needs days of operation).

### 4.3 BSEC2 state handling

| Item | Detail |
|---|---|
| Storage | NVS. Namespace `bsec2m2_i` (internal), `bsec2m2_e0` (E0) or `bsec2m2_e` (E1); key `record` |
| Record | Magic `SNM2`, schema 1, sensor address, BSEC version (4 bytes), state size, CRC-32 of the configuration blob, CRC-32 of the state, state blob |
| Load | At every initialization. The record is rejected, and a fresh state used, on a size, magic, schema, address, BSEC-version, state-size, configuration-CRC, empty-state or state-CRC mismatch. If BSEC2 rejects a valid record, the instance is re-initialized with a fresh state. |
| Save | Before deep sleep, for each initialized instance that produced a valid sample in this cycle. An empty state is never written, and a failed save leaves the previous record in place. |
| Erase | By a factory reset (the whole NVS partition) |

The state is bound to the **port and address**, not to a physical sensor module. A module moved to another port or board does not take its calibration history along, and a replaced sensor inherits the previous state.

### 4.4 `bmeCalibrationMode`

The flag is stored in the configuration, editable in the portal ("Enable BSEC Calibration State Save/Export") and through the ThingsBoard shared attribute `bmeCalibrationMode`, and published as a client attribute. **No code in release 0.0.2 reads it to change behavior:** the BSEC2 state is saved, and samples are acquired, in the same way whatever its value. The portal label does not describe the current behavior.

### 4.5 External ports E0 and E1

- `externalSensorsEnabled` enables both ports. There is no per-port enable: legacy per-port settings (`e0Enabled`, `e1Enabled`) and `hasTwoBME` are migrated to the single flag.
- Ports are powered one at a time with `ExternalSensorPorts::select(Port)`, which confirms every other domain off first, and switched off with `ExternalSensorPorts::off()`.
- A port is reported `present` when its BME688 or its OPT3004 answers.

### 4.6 I²C address conflicts

| Conflict | How the firmware handles it |
|---|---|
| Internal and E0 BME688 (0x76) and OPT3004 (0x44) | The INTERNAL and E0 domains are never powered together |
| E1 OPT3004 and TCA6507 (0x45) | The LED driver is in shutdown, and the `BoardI2C` guard blocks 0x45, while E1 is powered. External OPT3004 access requires an `ExternalOpt3004Access` session. |
| E0 and E1 | Never powered together. This is an interlock of the firmware; their BME688 addresses differ. |

The sensor types and addresses actually fitted on external modules must match the table above. Other modules have not been considered.

---

## 5. Power and battery management

### 5.1 Power domains

See the table in [section 3.2](#32-tca6408a-io-expander-power-domains). Every domain is off outside its use and before deep sleep. `BoardSupport::prepareForDeepSleep()` does the following:

- switches the sensor domains off and confirms it;
- turns the LED off and confirms every domain off, retrying every second until it succeeds;
- sets the SPI and LoRa pins to inputs, so that unpowered peripherals are not back-powered.

### 5.2 Supply sources: USB, PoE and battery

The firmware does not distinguish between USB and PoE supply. "External power" is the BQ25186 **VIN power-good** bit (STAT0). Which inputs feed VIN, and how PoE is connected to the power path, depends on the board schematics and is not documented here.

- **PoE maintain-power-signature (MPS) load.** `BoardSupport::startPoeMps()` deliberately does nothing: the pulse waveform has not been characterized on the hardware. `stopPoeMps()` only clears its flag (until 0.0.12 it asked `BoardPower::set()` for the reserved domain, which always refused and logged `Domain update failed domain=POE_MPS_RESERVED` at every cycle). Whether a PoE source keeps supplying the board while it sleeps at low current has not been verified.
- **SUPPLY_STATUS** (expander P7) can be read with `BoardPower::supplyStatus()`, but the application does not use it (see [section 3.2](#32-tca6408a-io-expander-power-domains)).

### 5.3 MAX17048 and BQ25186 in the application

| Value | Source | Validity |
|---|---|---|
| `batteryVoltage` | MAX17048 VCELL | `fuelGaugeValid` (the four registers were read) |
| `batteryStateOfCharge` | MAX17048 SOC, normalized | `batterySocValid` |
| `batteryRatePercentPerHour` | MAX17048 CRATE | `fuelGaugeValid` |
| `batteryPresent` | Gauge valid, VCELL ≥ 2.5 V and, on external power at ≥ 4.10 V, the CHG_DIS test | See section 5.6 |
| `chargerState` | BQ25186 STAT0 CHG_STAT | `chargerValid` |
| `externalPowerPresent` | BQ25186 STAT0 VIN power good | `chargerValid` |
| `chargerFault` | STAT1 ≠ 0, or FLAG0 ≠ 0 when FLAG0 was read | `chargerValid` |

### 5.4 SOC normalization

`normalizeBatterySoc()` (`Data.h`) rejects non-finite or negative values (SOC invalid, value NaN) and clamps values above 100 % to 100 %. The MAX17048 register itself can report up to about 256 %.

### 5.5 Charger states and faults

| `chargerState` | BQ25186 CHG_STAT |
|---:|---|
| 0 | Not charging |
| 1 | Constant-current charge |
| 2 | Constant-voltage charge |
| 3 | Charge done, or charging disabled |

`chargerFault` is set by **any** non-zero bit of STAT1, or of FLAG0 when FLAG0 was read. STAT1 includes thermistor status, safety-timer and wake flags as well as fault conditions, so `chargerFault` means "the charger reported a status or fault flag", not necessarily a fault. FLAG0 is read, and cleared, only after a falling edge on the charger interrupt has been seen while the device was awake. The interrupt is not a wake source, so events latched during deep sleep are not necessarily reported in the next sample. FLAG0 events consumed by a read that then failed are kept and reported as "deferred" in the next complete reading.

The LED shows red for `chargerFault`, yellow for external power with `chargerState` ≠ 0, green for external power with state 0 and blue otherwise. The LED is off while an external port is powered.

### 5.6 Invalid acquisitions and battery detection

- If the fuel gauge cannot be read, voltage, SOC and rate are NaN and `batteryPresent` is false. If the charger cannot be read, its fields stay 0/false. See [section 7.7](#77-representation-of-invalid-values) for how these appear in the outputs.
- **Battery presence (since 0.0.17).** Without a cell, on external power the BQ25186 holds BAT at the 4.20 V regulation voltage and the MAX17048, powered from BAT, reads it as a full battery (up to 0.0.16 such nodes reported `batteryPresent = true` and 100 %). The firmware now treats a gauge reading as a cell when the gauge is valid and VCELL ≥ 2.5 V, except on external power at VCELL ≥ 4.10 V, where the reading is ambiguous. In that case it disables charging (CHG_DIS) for up to 1.5 s and polls the gauge every 50 ms: with a cell the gauge keeps reading the cell; without one BAT collapses in about 0.5 s and the gauge stops answering (then the gauge is given 600 ms to restart). The result is kept in RTC memory and the test repeats at most once an hour, because toggling CHG_DIS also restarts the charger safety timer. Measured on four boards with `tools/battery_probe/`. When `batteryPresent` is false, voltage, SOC and rate are sent as 0. A full cell fitted while external power is present can be reported absent for up to one hour.

---

## 6. Connectivity

### 6.1 Transport order and fallback (`Transmission::sendWithFallback`)

1. **Ethernet** is tried first. After a session in which the cable link never came up, the following sessions skip it and it is probed again about once an hour (`ethernetSkipsLeft` in RTC memory, `transmission.cpp`: 5 skipped sessions with a 10-minute send interval; log `[NETWORK] Ethernet skipped (...)`). This saves about 6 s per session without a cable. A link without an IP address does not cause skips, every boot that is not a deep-sleep wake-up probes Ethernet, and Ethernet is never skipped when neither Wi-Fi (SSID) nor LoRaWAN is configured (since 0.0.13).
2. `connectionPriority = true`: then **Wi-Fi**, then **LoRaWAN** (if enabled).
3. `connectionPriority = false`: then **LoRaWAN** (if enabled), then **Wi-Fi**.

The first transport that delivers the data ends the sequence. Each transport is powered only during its attempt. Over Ethernet or Wi-Fi, a ThingsBoard session runs in this order:

1. shared-attribute request (and saving of any changes);
2. client-attribute publication;
3. queued records, oldest first, with no pause between them (300 ms per record until 0.0.13);
4. the current record, if it was not queued;
5. MQTT flush (two client loops 50 ms apart; three 100 ms pauses until 0.0.14);
6. OTA check, only if another firmware version is assigned; otherwise the firmware status report.

After the session the MQTT connection is closed and Wi-Fi is switched off with no settling pauses: the driver calls are synchronous. Until 0.0.14 fixed pauses (500 + 1000 + 500 ms) made the Wi-Fi shutdown last about 2.1 s per session.

The session also runs at the transmission interval when the current sample is invalid (no valid BME slot), with or without queued records: it is the only way for a node whose sensor fails to receive shared attributes and an OTA update.

### 6.2 Ethernet and Wi-Fi

| Item | Ethernet | Wi-Fi |
|---|---|---|
| Addressing | DHCP only. The static-address code for Ethernet exists, but is not called. | DHCP, or `staticIP` with a /24 subnet, gateway `x.x.x.1`, DNS 1.1.1.1 / 1.0.0.1 |
| Security | — | WPA/WPA2-Personal (`wifiAuthMode = psk`) or WPA2-Enterprise with EAP-PEAP or EAP-TTLS, MSCHAPv2 inner method (`peap`, `ttls`). For Enterprise, an optional CA certificate (`/wifi_ca.pem` on SPIFFS) validates the RADIUS server. EAP-TLS (client certificates) is not supported. |
| Conflict detection | — | Ping test of the requested address, with up to 50 alternatives. The test runs before the association, so its effectiveness has not been established. |
| Timeouts | 6 s for a link, 10 s for an IP address | 15 s association per attempt (25 s with WPA2-Enterprise), 3 attempts; 6 s for a fast-reconnect attempt (WPA-Personal) |
| Fast reconnect (since 0.0.14) | — | After a successful association the AP's BSSID and channel are kept in RTC memory (`WiFiFastConnect`, checked with a magic value and a hash of the SSID) and, after a deep-sleep wake-up, passed to `WiFi.begin()` so the station joins that AP without a full scan. A failed targeted attempt drops the cache, so the next attempt scans. `WiFi.persistent(false)` keeps the driver from rewriting its own NVS copy of the station settings. Log lines `[WIFI] Fast reconnect: ...` and `[WIFI] Associated in N ms (...)`. |
| Diagnostics | — | Every station disconnection is logged on the console with its reason code, for example `201` (SSID not found, e.g. a 5 GHz-only network), `202`/`23` (authentication rejected), `15`/`204` (handshake timeout). |
| Host name | `SENNSE_CNR_TEST` | Framework default |
| Attributes sent on connection | None: the device attributes are published by `publishConfigAttributes()` (section 8.5) | `wifiRSSI` at every session; the rest as for Ethernet |

Both transports use one MQTT client (`thingsboard_client.cpp`) to `thingsBoardServer:thingsBoardPort`, authenticated with the device token. The send and receive buffers are both `maxMessageSize` bytes. `CloudTransport::connect()` (`cloud_transport.cpp`) binds the client, at every connection, to a plain `WiFiClient` or, with `thingsBoardTls`, to a `WiFiClientSecure`. Both open lwIP sockets, so the same objects serve Wi-Fi and Ethernet; there is no separate Ethernet TLS client.

**MQTT over TLS (since 0.0.19).**

| Item | Behavior |
|---|---|
| Verification | Always on (`MBEDTLS_SSL_VERIFY_REQUIRED`); `setInsecure()` is never used for the MQTT connection. Trusted CAs: ISRG Root X1 and ISRG Root X2 (Let's Encrypt), built into `mqtt_ca_bundle.h`, plus the optional `/mqtt_ca.pem` (PEM, at most 4096 bytes, one or more certificates) installed from the portal or with `tools/provision_node.py --mqtt-ca`. A custom file that does not parse is ignored with a log line. |
| Server name | The configured server is the name checked (and sent as SNI). mbedTLS 2.28 compares it only with DNS names (SAN dNSName, or CN without SAN), never with iPAddress entries: with a public CA the server must be a host name. A test certificate can list an address also as a DNS name (`SENNSE/server/local/mqtt-tls.sh` does). |
| Dates | The framework's mbedTLS is built without `MBEDTLS_HAVE_TIME_DATE`, so it never checks validity dates and the handshake does not depend on the clock. The firmware checks the leaf certificate's `valid_from`/`valid_to` itself after the handshake, before any MQTT packet is sent, when the system time is trusted (`isSystemTimeSynced()`); after a boot that is not a deep-sleep wake-up it first waits up to 3 s for the NTP answer requested when the address was obtained (`waitForTimeSync()`). If the time is still not trusted, the dates are not checked for that connection (log line). One hour of tolerance on `valid_from`; a warning when fewer than 10 days are left. |
| Protocol | TLS 1.2 (the framework's mbedTLS has no TLS 1.3). No session resumption: every connection makes a full handshake. |
| Errors | Lines with the `[MQTT]` prefix: DNS failure, no TCP connection, TLS handshake failure (with the mbedTLS code and text, and a hint for a plain port or a TLS alert), rejected certificate, insufficient memory (free heap and largest block), MQTT refused after a successful TLS session (token). A rejected certificate is not retried in the same session and is explained once per boot: a second connection without verification reads the chain the server presents, prints subject, issuer and dates of each certificate and verifies it offline against the trusted CAs to print the reason (`mbedtls_x509_crt_verify_info`). That diagnostic connection is closed right after the handshake: no MQTT packet, token or data is sent on it. |
| Memory | The image grows by 43,904 bytes (0.0.18 → 0.0.19: 1,346,944 → 1,390,848 bytes; 70.3% of the 1920 KB slot) and static RAM by 1,304 bytes. The loop task stack goes from 8 KB to 16 KB (`SET_LOOP_TASK_STACK_SIZE` in `main.cpp`), because the handshake runs at the end of a deep call chain: 8 KB more heap, allocated once at boot. At run time an open TLS session holds the mbedTLS record buffers (16 KB in and 16 KB out, `CONFIG_MBEDTLS_SSL_MAX_CONTENT_LEN` = 16384 without asymmetric buffers) plus contexts and the parsed certificates: about 40-50 KB of heap, released when the session closes. The connection log prints the free heap before and after the handshake and the lowest free stack of the loop task, and the end of the session the lowest free heap since boot; **the real values are still to be measured on the board.** |
| OTA | The firmware chunks travel on the same MQTT session, so OTA works unchanged over TLS. During a download the MQTT buffer grows to `firmwarePacketSize` + 50 bytes (4146 bytes) on top of the TLS buffers; a 4096-byte chunk fits in one TLS record. |

**Remote transport change.** The shared attributes `mqttTls` (boolean, also `"true"`/`"false"`/0/1), `mqttPort` (1-65535, number or string) and `mqttServer` (host name, at most 63 characters) request a change of the MQTT transport. Without `mqttPort`, switching TLS on changes port 1883/1884 to 8884 and switching it off changes 8883/8884 to 1884; other ports are kept. A request that differs from the running settings is a trial: the running settings (which just worked, since the request arrived on them) are stored as the fallback in the NVS namespace `mqtt_xport`, the new ones are saved in the configuration and used from the next session. A successful connection confirms them. Each attempt with them is counted and saved *before* it is made, so an attempt that never returns (crash, power loss) also counts. After 3 attempts (`TRIAL_MAX_FAILURES`; Wi-Fi makes up to 3 per session, one after a rejected certificate) the fallback is restored and tried at once. If the fallback works, the failed request is remembered and not applied again until the platform asks for something else (asking for the running settings clears it); if the fallback fails too, the server is probably down and the request is tried again when the node next reads it. The client attribute `mqttTransportStatus` reports `trial tls:8884`, `trial tls:8884, 1 failed`, `ok tls:8884` or `reverted: <reason>` (`connection never completed` if the attempts did not return). Saving the portal clears the trial and the remembered request.

**Time synchronization.** SNTP (`pool.ntp.org`) is started at boot (`beginTimeSync()`) and requested again as soon as Ethernet or Wi-Fi has an address (`requestTimeSync()`); completion is signalled by the SNTP callback. At the end of a ThingsBoard session `completeTimeSync(5000)` keeps the link up until the answer arrives (at most 5 s from the request), but only when the time is not yet trusted or the last sync is more than 6 hours old (the RTC slow clock drifts in deep sleep); otherwise the session ends without waiting. The answer usually takes longer than the 3 s of a normal session. The system time is trusted (`isSystemTimeSynced()`) only after a sync since the last boot that was not a deep-sleep wake-up: after a software restart (OTA, portal, crash) ESP-IDF's RTC time bookkeeping can be read from the wrong address if the new image has a different RTC memory layout, which gave a 2019 date on 28/11/2026. Until then records carry no timestamp. The ESP32 keeps the system time through deep sleep but loses it when power is removed. The configured offset (UTC+1, plus a fixed 1 h daylight offset) affects local-time functions only: every recorded timestamp is UTC. **A device that transmits only over LoRaWAN never synchronizes its clock.** Its records then carry no timestamp, unless the clock was set by an earlier ThingsBoard session and power has not been interrupted since.

### 6.3 LoRaWAN

| Item | Detail |
|---|---|
| Region and class | EU868, class A. Ping slots and beacons are disabled. |
| Activation | OTAA with DevEUI, AppEUI/JoinEUI and AppKey from the configuration (hex, MSB first; converted to the byte order LMIC expects) |
| Data rate and power | ADR enabled. Initial setting SF9 at 14 dBm (`LMIC_setDrTxpow`). Clock error tolerance 1 %. |
| Uplink | Unconfirmed, FPort `loraAppPort` (2 if 0), one 36-byte record per uplink |
| Downlinks | Not processed (their size is printed in debug builds only) |
| Session | Since 0.0.7, kept across deep sleep in RTC memory (`LoraRtcSession` in `lora.cpp`): network ID, DevAddr, session keys, uplink and downlink counters, data rate, ADR TX power, link-check counter (`adrAckReq`), RX2 and RX1 parameters, channels. Saved on `EV_JOINED` and at the end of every LoRaWAN session (`loraEnd()`), restored with `LMIC_setSession()` at the next deep-sleep wake-up. A new OTAA join happens after any boot that is not a deep-sleep wake-up, when DevEUI, AppEUI or AppKey change, and when LMIC itself decides to rejoin (link check: ADRACKReq after 64 uplinks without a downlink, lower data rate every 32 further uplinks, rejoin at the lowest one). Log: `[LORA] Session restored | DevAddr … | uplink counter N`. **Not yet tested over the air.** Before 0.0.7 every LoRaWAN cycle performed a new OTAA join. |
| Duty cycle | Enforced by LMIC. Queued records are sent one per uplink, oldest first. |

**Retry handling.** `loraJoinAndSend()` makes up to 3 attempts of 6 s. In each attempt it services LMIC, joins if needed and queues the uplink as soon as LMIC is idle. After queuing, it waits up to 12 s for `EV_TXCOMPLETE`. A queuing rejection is reported with the LMIC error code. When a record fails, the remaining records stay queued and the radio is switched off.

**Limits of the delivery confirmation.** Success means that LMIC finished its local transmit and receive-window procedure (`EV_TXCOMPLETE`) for an **unconfirmed** uplink. It does not prove that a gateway or the network server received the frame. The record is nevertheless removed from the queue and logged as `SENT`. A frame lost on air is not retransmitted.

Before 0.0.7 the join at every cycle also used a random 16-bit DevNonce (`os_getRndU2()` at `LMIC_reset()`); network servers following LoRaWAN 1.0.3 reject a DevNonce already used, so with one join every 10 minutes repeated nonces become likely within days. With the saved session a join happens only after a power-up, a restart or a dead link.

### 6.4 Shared SPI bus: LoRa and microSD

The SX1276 is connected directly to the SPI lines (SCK GPIO14, MISO GPIO13, MOSI GPIO16) and to its chip select. The microSD card is isolated by a level translator whose output enable is EN_SD. According to the hardware analysis recorded in `sd_card.cpp`:

- while EN_LORA is low, the LoRa load switch pulls the radio supply to ground;
- the radio's ESD diodes then clamp every SPI line near 1 V, and the card cannot be initialized.

The firmware therefore keeps **VCC_LORA on, with the radio deselected (NSS high), for the whole duration of each microSD session**. It switches it off again afterwards, if the SD code was the one that turned it on.

Further constraints for code that uses either device:

- Deassert both chip selects (GPIO4 and GPIO12) before using the bus.
- Do not use the LoRa radio while EN_SD is high. According to the same hardware analysis, the translator then drives MISO continuously. The firmware unmounts the card and removes its power after each logging session, before any LoRaWAN activity.
- Do not leave the SD or radio supply on outside a session.

These constraints come from the hardware design. The behavior with the current release has not been validated on the board.

---

## 7. Data management

### 7.1 Common data model

`Data` (`Data.h`) holds one acquisition:

- the sequence number and timestamp;
- the aggregated environmental values and their validity;
- brightness and its validity;
- three per-channel blocks (internal, E0, E1);
- battery, charger and microSD statistics with their validity flags.

`TelemetryRecord::fromData()` (`telemetry_record.h`) turns it into the **telemetry record**: the aggregated values only, quantized to the transmission resolution. Ethernet, Wi-Fi, LoRaWAN and the microSD log therefore all deliver the same numbers. Values outside a field's range are clamped; non-finite values become 0.

### 7.2 ThingsBoard telemetry

The firmware publishes to the MQTT topic `v1/devices/me/telemetry`. With a valid timestamp the message is `{"ts": <ms>, "values": {...}}`. Without one it is a flat object, and ThingsBoard uses the arrival time.

| Key | Unit / resolution | Key | Unit / resolution |
|---|---|---|---|
| `data_temperature` | 0.01 °C | `data_batterySOC` | 0.01 % |
| `data_humidity` | 0.01 % | `data_batteryRate` | 0.01 %/h |
| `data_dew_point` | 0.01 °C | `data_chargerState` | 0–3 (section 5.5) |
| `data_pressure` | 0.1 hPa | `data_externalPower` | boolean |
| `data_co2` | 1 ppm (CO2-equivalent) | `data_chargerFault` | boolean |
| `data_brightnessValid` | boolean | `data_sdValid` | boolean |
| `data_brightness` | 0.1 lx, only when valid | `data_sdPercentage` | 0.01 %, only when valid |
| `data_batteryVoltage` | 0.001 V | `data_sdUsedKiloBytes` | KiB, only when valid |
| `data_batteryPresent` | boolean | `data_sdTotalKiloBytes` | KiB, only when valid |
| `data_sampleOrigin` | `LIVE` or `BUFFERED` | `data_currentConnection` | `Ethernet`, `WiFi`, `LoRa` |
| `data_recordVersion` | 1 | | |

**`data_sampleOrigin`.** In this release every valid sample is written to the NVS queue before transmission, and the queue is sent first. A sample is therefore normally delivered as `BUFFERED`, even in the cycle in which it was acquired; `LIVE` appears only when queuing failed. Use `ts` (or the microSD log), not this key, to tell late deliveries apart.

### 7.3 LoRaWAN payload, version 1 (36 bytes, big-endian)

| Offset | Size | Field | Encoding |
|---:|---:|---|---|
| 0 | 1 | Format version | `1` |
| 1 | 1 | Flags | 0x01 timestamp valid, 0x02 brightness valid, 0x04 microSD valid, 0x08 battery present, 0x10 external power, 0x20 charger fault, 0x40 buffered record |
| 2 | 4 | Timestamp | uint32, Unix seconds (0 when invalid) |
| 6 | 2 | Temperature | int16, 0.01 °C |
| 8 | 2 | Humidity | uint16, 0.01 % |
| 10 | 2 | Dew point | int16, 0.01 °C |
| 12 | 2 | Pressure | uint16, 0.1 hPa |
| 14 | 2 | CO2-equivalent | uint16, ppm |
| 16 | 3 | Brightness | uint24, 0.1 lx |
| 19 | 2 | Battery voltage | uint16, mV |
| 21 | 2 | State of charge | uint16, 0.01 % |
| 23 | 2 | Charge rate | int16, 0.01 %/h |
| 25 | 1 | Charger state | uint8 |
| 26 | 2 | microSD usage | uint16, 0.01 % |
| 28 | 4 | microSD used | uint32, KiB |
| 32 | 4 | microSD capacity | uint32, KiB |

Thirty-six bytes fit within the smallest EU868 application payload limit (51 bytes at DR0–DR2). Any change to the layout requires a new format version and a matching decoder.

### 7.4 Decoder `tools/lorawan/sennse_codec.js`

- Entry points: `decodeUplink(input)` (ChirpStack v4, The Things Stack) and `Decode(fPort, bytes, variables)` (ChirpStack v3). It is also usable as a Node.js module.
- It rejects payloads that are not 36 bytes long or have a format version other than 1. It does not check the FPort.
- It returns the same keys and values as the ThingsBoard telemetry. `ts` (ms) is present only when the timestamp flag is set; `data_currentConnection` is `"LoRa"`.
- For ThingsBoard to store buffered records at their acquisition time, the uplink converter must use `ts` as the telemetry timestamp (see the comment at the top of the file).

### 7.5 microSD logging

Files are kept in the `/sennse` directory, are append-only and use CRLF line endings. Every acquisition is written before any transmission attempt; the card is mounted for each session only.

| File | Content |
|---|---|
| `records_YYYY-MM.csv` | One line per acquisition, including invalid ones. The month is taken from the record's UTC timestamp. |
| `records_undated.csv` | Acquisitions without a valid clock |
| `delivery_YYYY-MM.csv` | One line per delivery event (`SENT` or `DISCARDED`), filed under the month of the event |

`records_*.csv` columns:

```text
sequence,timestamp_utc,ts,data_environmentalValid,data_temperature,data_humidity,data_dew_point,
data_pressure,data_co2,data_brightnessValid,data_brightness,data_batteryVoltage,data_batteryPresent,
data_batterySOC,data_batteryRate,data_chargerState,data_externalPower,data_chargerFault,data_sdValid,
data_sdPercentage,data_sdUsedKiloBytes,data_sdTotalKiloBytes,data_recordVersion
```

`delivery_*.csv` columns:

```text
sequence,record_timestamp_utc,record_ts,event,transport,event_timestamp_utc,event_ts
```

- Booleans are written as `true`/`false`. Timestamps appear as ISO 8601 UTC and as milliseconds.
- Values whose source is invalid are left empty: brightness, battery fields, charger fields and microSD statistics.
- The environmental values of an invalid sample are written as zero, with `data_environmentalValid` set to `false`.
- `SENT` means that the record was handed to the MQTT client or completed a LoRaWAN uplink. `DISCARDED` means it was dropped from a full queue.
- Delivery events are collected in RAM, up to 16 per cycle, and written after the transmission attempt. Events are lost if power fails before they are written.
- Format the card as FAT32 (FAT16 for small cards) with the standard cluster size, 32 KB for cards above 32 GB. exFAT has not been tested. A 54 GB card formatted FAT32 with 512-byte clusters was never mounted (29/11/2026); after reformatting with 32 KB clusters it worked.
- The board has no card-detect line: without a card, a mount attempt fails after about 0.64 s. When the record of a cycle could not be logged because the card did not mount, the delivery events of that cycle are dropped without a second attempt (since 0.0.15). The card is tried again at the next wake-up.
- When the card is at least 90 % full, whole monthly files (records and delivery) of the oldest month are deleted until usage falls below 85 %. At most 24 months are deleted per session. The current month, the newest month on the card and `records_undated.csv` are never deleted.
- The microSD statistics in a record are read just before the record is written, so the card and the transmission report the same values.

### 7.6 NVS transmission queue

| Item | Detail |
|---|---|
| Namespace | `data_buffer`; keys `schema` (currently 5), `head` (slot of the oldest record), `count`, `b0` … `b4` (binary records), `d0` … `d4` (JSON records written by firmware before 0.0.6) |
| Content | Since 0.0.6 (schema 5): a 155-byte binary record of the complete `Data` (`serializeBinary()` in `data_buffer_record.h`): version, flags (including the fuel-gauge, SOC and charger validity flags that the JSON record lost), sequence, timestamp, aggregated values, the three channels, battery values and microSD statistics, little-endian, with a CRC-32. Floats are stored as IEEE bits, so NaN and infinities survive. The JSON record of schema 4 took up to about 1.4 KB, about 46 NVS entries instead of about 6. |
| Capacity | **5 samples** |
| Policy | Circular queue of 5 slots: adding or removing a sample rewrites one slot and one index. FIFO. Only samples with a valid environmental reading are queued. When the queue is full, the oldest sample is discarded (logged `DISCARDED`) before the new one is added. |
| Sending | Oldest first. The first failure stops the transfer, so that a later sample never overtakes an earlier one. Delivered samples are then removed. |
| Compatibility | A slot is read from `bN` if present, otherwise from the JSON key `dN`; writing a slot removes its `dN`. JSON records of schema 2 and 3 are converted when read: their sequence number is 0, and schema 2 brightness is recomputed. When the stored schema is 2–4 (a queue written by older firmware, or after a downgrade), leftover `bN` records are deleted as stale. Firmware before 0.0.6 does not know schema 5 and deletes the queue (the samples stay on the microSD card). Any other unreadable backlog is deleted the first time the queue is accessed. A record that fails its CRC or size check is reported as `[BUFFER][ERROR] Record N rejected`. |
| Record counter | Namespace `record_seq`, key `next`. It increases by one per acquisition; 0 means unknown. |

**Records that are not transmitted** stay in the queue until they are delivered or displaced by newer samples. Once displaced, they exist only on the microSD card. With the default timing (300 s acquisitions, transmission every second cycle), five queued samples cover about 25 minutes of outage. A factory reset erases the queue and restarts the record counter at 1, so sequence numbers on the card can repeat after a reset.

### 7.7 Representation of invalid values

| Output | Invalid environmental sample | Invalid fuel gauge or charger | No valid light sensor | Card unavailable |
|---|---|---|---|---|
| ThingsBoard / LoRaWAN | Not queued or transmitted (the session still runs, section 6.1) | Values sent as **0** or `false`, with no validity indication | `data_brightnessValid = false`; brightness omitted (LoRaWAN: 0, flag clear) | `data_sdValid = false`; statistics omitted (LoRaWAN: 0, flag clear) |
| microSD CSV | Written; `data_environmentalValid = false`, values 0 | Fields empty | `data_brightness` empty | Not written |

The record format has no validity flag for the environmental values, the battery values or the charger values. A transmitted 0 V battery voltage or 0 % SOC can therefore mean either a real reading or a failed reading. Only the microSD log distinguishes them.

### 7.8 `tools/sd/sd_report.py`

The tool reports which acquisitions reached the server. It needs Python 3.7 or later and no extra packages.

```shell
python tools/sd/sd_report.py <folder>                 # summary
python tools/sd/sd_report.py <folder> -o report.csv   # also every record with its delivery status
python tools/sd/sd_report.py <folder> --not-sent      # also list the records that were not delivered
```

`<folder>` is the `/sennse` directory of the card, or a copy of it. A record is `SENT` when the delivery files contain at least one `SENT` event with its sequence number. It is `DISCARDED` when it left a full queue, and `NOT_SENT` otherwise. "Sent" carries the limits of [section 6.3](#63-lorawan) and [section 7.2](#72-thingsboard-telemetry). Records with sequence 0, and sequence numbers repeated after a factory reset, cannot be attributed reliably.

---

## 8. Configuration and OTA

### 8.1 `DeviceConfig` parameters

| # | Key (`config.json`) | Type / limit | Default | Portal | Shared attribute | Notes |
|---:|---|---|---|---|---|---|
| 1 | `onboardingCompleted` | bool | `false` | Set by Save | — | Must be `true`, with a valid transport, for normal operation |
| 2 | `wifiSSID` | ≤ 31 chars | empty | Yes | — | |
| 3 | `wifiPassword` | ≤ 63 chars | empty | Yes | — | Shared password (Personal) or account password (Enterprise) |
| 4 | `staticIP` | IPv4 | `0.0.0.0` (DHCP) | Yes | `staticIP` | Wi-Fi only |
| 5 | `thingsBoardToken` | ≤ 31 chars | empty | Yes | — | MQTT device token |
| 6 | `thingsBoardServer` | ≤ 63 chars | empty | Yes | `mqttServer` (trial, section 6.2) | Host name for TLS (the certificate must name it) |
| 7 | `thingsBoardPort` | uint16 | `1884` | Yes | `mqttPort` (trial, section 6.2) | 1884 for plain MQTT, 8884 for MQTT over TLS (production: host 8884 → ThingsBoard 8883). The portal fills in the default of the chosen transport when the field is empty. |
| 8 | `maxMessageSize` | uint32 | `1024` | Yes | — | MQTT buffer in bytes. The telemetry JSON can be up to 768 bytes, plus about 30 bytes of MQTT overhead. |
| 9 | `loraEnabled` | bool | `false` | Yes | `loraEnabled` | |
| 10 | `loraDevEUI` | 16 hex | empty | Yes | `loraDevEUI` | |
| 11 | `loraAppEUI` | 16 hex | empty | Yes | `loraAppEUI` | JoinEUI |
| 12 | `loraAppKey` | 32 hex | empty | Yes | `loraAppKey` | Secret |
| 13 | `loraAppPort` | uint8 | `2` | 1–223 | 1–255 | 0 is sent as 2 |
| 14 | `connectionPriority` | bool | `true` | Yes | `connectionPriority` | `true`: ETH → Wi-Fi → LoRa; `false`: ETH → LoRa → Wi-Fi |
| 15 | `bmeCalibrationMode` | bool | `true` | Yes | `bmeCalibrationMode` | No effect (section 4.4) |
| 16 | `externalSensorsEnabled` | bool | `false` | Yes | `externalSensorsEnabled` (legacy: `e0Enabled`, `e1Enabled`, `hasTwoBME`) | |
| 17 | `firmwareTitle` | ≤ 31 chars | `SENNSE` | — | — | Fixed by the firmware; stored values are ignored |
| 18 | `firmwareVersion` | ≤ 15 chars | `0.0.19` | — | — | Fixed by the firmware; stored values are ignored |
| 19 | `firmwareFailureRetries` | uint8 | `12` | — | — | OTA chunk retries |
| 20 | `firmwarePacketSize` | uint16 | `4096` | — | — | OTA chunk size in bytes |
| 21 | `baseIntervalSeconds` | uint32 | `300` | fixed | ignored | Fixed at 300 s (BSEC2 ULP); stored values are overwritten at boot |
| 22 | `dataSendEvery` | uint16 | `2` | 1–1000 | 1–1000 | Transmission every N acquisitions; 0 is treated as 1 |
| 23 | `wifiAuthMode` | `psk`, `peap`, `ttls` | `psk` | Yes | — | Wi-Fi security. Unknown values are treated as `psk`. |
| 24 | `wifiEapUsername` | ≤ 64 chars | empty | Yes | — | Enterprise account (inner identity). Required for `peap`/`ttls`. |
| 25 | `wifiEapIdentity` | ≤ 64 chars | empty | Yes | — | Enterprise outer (anonymous) identity; empty = username |
| 26 | `sdLogEnabled` | bool | `true` | Yes | `sdLogEnabled` | Local history on the microSD card (since 0.0.18). When `false`, the card is never powered, nothing is written to it and `data_sdValid` is `false`. |
| 27 | `thingsBoardTls` | bool | `false` | Yes ("Encrypted connection (TLS)") | `mqttTls` (trial, section 6.2) | MQTT over TLS (since 0.0.19). `false` keeps plain MQTT, as before 0.0.19. |

The optional RADIUS CA certificate is not part of `DeviceConfig`: it is stored as the PEM file `/wifi_ca.pem` on SPIFFS (at most 4096 bytes), set or removed from the portal or included in the SPIFFS image, and deleted by a factory reset. The optional custom CA for MQTT over TLS is stored the same way as `/mqtt_ca.pem` (portal: *SENNSE platform > Advanced > Server CA certificate*).

**Ways to change the configuration**

1. The onboarding portal: only when no complete configuration is stored. The release firmware does not start the Ethernet configuration server (`startOperationalWebServer()` is present but not called).
2. `config.json` in the SPIFFS image (`uploadfs`), which takes effect at the next start.
3. ThingsBoard shared attributes, for the parameters marked above.
4. A factory reset, which restores the defaults.

Portal and attribute values are range-checked as shown. Since 0.0.7 the portal validates the LoRaWAN values as hexadecimal; `config.json` does not, and shared attributes check only their length. A configuration counts as complete (`isConfigValid()`) when `onboardingCompleted` is true and either the ThingsBoard server, token and a non-zero port are set, or LoRaWAN is enabled with a hexadecimal DevEUI, AppEUI and AppKey of the right lengths and a port no greater than 223.

### 8.2 SPIFFS and NVS precedence

`loadConfig()` reads `/config.json` from SPIFFS first:

- The file is accepted if it is at most 3072 bytes, parses as JSON and contains `onboardingCompleted`. Missing keys take their defaults. An accepted file is used even if it is incomplete, for example the template. The NVS copy is then not consulted, and the portal opens.
- If the accepted configuration is complete, it is also copied to NVS (namespace `device_config`, key `config`, binary `DeviceConfig`, schema key `cfgSchema` = 7).
- If the file is missing or not accepted, the NVS copy is used, and SPIFFS is rewritten from it. If neither is usable, the defaults apply.
- `saveConfig()` writes both copies.
- At boot, SPIFFS is mounted with formatting on failure, so a corrupted or missing file system is recreated empty.

The NVS copy is a binary image of the `DeviceConfig` structure. Any change to the structure requires a new `cfgSchema` value and a migration path in `loadConfig()`.

### 8.3 Compatibility with earlier configurations

- **NVS.** Schema 1 (before external sensors; `hasTwoBME`), schema 2 (`e0Enabled`/`e1Enabled`) schema 3, schema 4 (before WPA2-Enterprise; Wi-Fi mode set to `psk`), schema 5 (before `sdLogEnabled`, set to `true`) and schema 6 (before `thingsBoardTls`, set to `false`) are migrated to schema 7 and saved. Other layouts are ignored, and the defaults apply.
- **SPIFFS.** Without `thingsBoardTls`, plain MQTT is used. Without `sdLogEnabled`, the microSD log is on. Without `wifiAuthMode`, Wi-Fi is WPA/WPA2-Personal. Without `externalSensorsEnabled`, the value is derived from `e0Enabled`/`e1Enabled`, or else from `hasTwoBME`, and the file is rewritten.
- **Firmware identity.** `firmwareTitle` and `firmwareVersion` are always taken from the firmware's built-in defaults, whatever earlier configurations contain.

### 8.4 ThingsBoard attributes

- **Shared attributes** are requested at the start of every ThingsBoard session (up to 5 s wait): `baseIntervalSeconds`, `dataSendEvery`, `bmeCalibrationMode`, `connectionPriority`, `externalSensorsEnabled`, `sdLogEnabled` (since 0.0.18), `e0Enabled`, `e1Enabled`, `hasTwoBME`, `loraEnabled`, `loraAppPort`, `loraDevEUI`, `loraAppEUI`, `loraAppKey`, `staticIP`, `mqttTls`, `mqttPort`, `mqttServer` (since 0.0.19; applied as a trial with rollback, section 6.2), plus `fw_title` and `fw_version` (the firmware assigned for OTA). Values that differ from the running configuration are applied and saved immediately. Settings already used earlier in the cycle take effect at the next wake-up. `baseIntervalSeconds` is ignored: the interval is fixed at 300 s.
- **Client attributes** are published in one JSON message, only when they changed since the last publication (CRC kept in RTC memory; after any boot that is not a deep-sleep wake-up they are published once): `nodeId` (`SENNSE-XXXX`, since 0.0.16), `macAddress` and `ipAddress` of the interface used, `connectionType`, `bmeCalibrationMode`, `connectionPriority`, `externalSensorsEnabled`, `sdLogEnabled` (since 0.0.18), `baseIntervalSeconds`, `dataSendEvery`, `loraEnabled`, `loraAppPort`, `loraDevEUI`, `loraAppEUI`, `staticIP`, `firmwareVersion`, and since 0.0.19 `mqttTls`, `mqttPort`, `mqttCa` (`builtin` or `builtin+custom`) and `mqttTransportStatus` (state of the last remote transport change, empty if none). `wifiRSSI` is sent at every Wi-Fi session. The LoRaWAN AppKey is not published. From 0.0.13 to 0.0.15, sessions that skipped Ethernet reported `connectionType = Ethernet` with MAC `00:00:00:00:00:00` and IP `0.0.0.0` (the transport was set only by an event handler registered with the Ethernet driver), and the console showed `esp_eth_ioctl(356): ethernet driver handle can't be null`; since 0.0.16 each transport attempt sets it. When no OTA check runs, the device reports `current_fw_title`, `current_fw_version` and, if it runs the assigned version, `fw_state = UPDATED` (once per assignment).

### 8.5 Firmware identity and version 0.0.2

The identity reported to ThingsBoard and used for OTA is `firmwareTitle` = `SENNSE`, `firmwareVersion` = `0.0.2`. It comes from `DEFAULT_CONFIG` in `src/core/config.cpp`, not from the stored configuration. **For a new release, update `firmwareVersion` in `DEFAULT_CONFIG`.** Keep `data/config.json` consistent, although its value is not used.

### 8.6 OTA

| Item | Detail |
|---|---|
| Mechanism | ThingsBoard client SDK 0.15.0, firmware API over MQTT |
| When | After telemetry, in every Ethernet or Wi-Fi session. There is no OTA over LoRaWAN. |
| Procedure | Runs only when the shared attributes carry a `fw_version` different from the running one (same `fw_title`), or when they did not arrive. Requests the assigned firmware and subscribes to changes, then waits 5.5 s for an update to start. During a download the session stays open; the chunk size is `firmwarePacketSize` and the retry count `firmwareFailureRetries`. On success the device restarts. If MQTT disconnects during the download, the update is stopped. |
| Acceptance rule (SDK) | An assignment is ignored when its title and version both equal the current ones (already up to date), or when its title differs from the current title. Both comparisons cover only the length of the **current** string: an assigned version that begins with the running version (for example `0.0.14-test` while `0.0.14` runs) is taken as already installed, and the SDK reports `UPDATED` without downloading (seen on 29/11/2026). Choose versions in which no version is a prefix of another (for example not `0.0.1` and `0.0.14`). The firmware's own check (`firmwareUpdateOffered()`) compares whole strings, so it does start the OTA check in that case. |
| Integrity | Checked by the SDK against the checksum and algorithm supplied by ThingsBoard. There is no signature verification, and the transport is not encrypted. |
| Partitions | `partitions_sennse.csv` (from 28/11/2026): nvs 20 KB at 0x9000, otadata at 0xE000, two OTA application slots of 1,966,080 bytes (1920 KB) at 0x10000 and 0x1F0000, SPIFFS 128 KB at 0x3D0000, coredump 64 KB. The partition table can be changed only over USB. Until then the default table (two 1,310,720-byte slots, 1408 KB SPIFFS) was used; a board still on it cannot receive an image larger than 1,310,720 bytes over OTA. Current images are larger than that (0.0.18: 1,346,944 bytes; 0.0.19: 1,390,848 bytes), so such a board needs one USB upload. |
| Over TLS | With `thingsBoardTls` the download runs on the TLS session like any other MQTT traffic (section 6.2); the chunk buffer (4146 bytes) is added to the TLS buffers. Not yet run on a board. |
| Assigned version wins | When ThingsBoard has a firmware assigned to the device (or its profile) and the running version differs, the device downloads the assigned one, also when the running image is newer (seen on 28/11/2026: 0.0.12 loaded over USB was replaced by the assigned 0.0.11 in the first session). Upload and assign a new release as an OTA package instead of loading it over USB, or update the assignment afterwards. |
| Validation | Verified on the test board on 28-29/11/2026 from 0.0.2 to 0.0.15 (mock server `tools/mock_tb_ota.py` and a local ThingsBoard). Not validated for release 0.0.2, including the combination of the default 1024-byte MQTT buffer with 4096-byte chunks. |

### 8.7 Transition from "TEST" to "SENNSE"

Earlier development builds identified themselves with the firmware title `TEST` (version 0.0.1). Because the SDK ignores assignments with a different title, a device that runs release 0.0.2 accepts only packages titled `SENNSE` with a version other than `0.0.2`. Whether a device that still runs an earlier `TEST` build would accept a `SENNSE` package depends on that build's code, and **has not been verified**. Install 0.0.2 on such devices over USB, and title later OTA packages `SENNSE`. ThingsBoard OTA package assignments and dashboards that refer to the old title must be updated by the server administrator.

---

## 9. Known limitations and security considerations

The following limitations are known and are retained in release 0.0.2. **The security measures must be assessed, and if necessary strengthened, for the customer's application, network and threat model before deployment.**

### Onboarding and the web interface

Since 0.0.8 (portal rewritten on 28/11/2026; open network chosen by the project):

- **Open access point, no login.** The access point `SENNSE-XXXX` (last two bytes of the MAC address) has no Wi-Fi password and the portal has no login. The portal runs only while no complete configuration is stored (first start, factory reset with the button held for 5 s, invalid configuration) and stops after 15 minutes without a connected device. While it runs, anyone within range can open it, and the radio link and HTTP are unencrypted: what is typed, including the Wi-Fi password (for WPA2-Enterprise, a personal account password), the device token and the LoRaWAN AppKey, can be captured by anyone in range without connecting. Configure nodes where nobody else is within Wi-Fi range. (Version 0.0.7, never deployed, used a WPA2 access point and a login with a shared password.)
- **Credentials not shown.** The Wi-Fi password, the device token and the LoRaWAN AppKey are never sent back to the browser; an empty field keeps the stored value. SSID, server, EUIs and Enterprise identities are shown, HTML-escaped.
- **Validation.** The node checks every value before saving (Wi-Fi password length, Enterprise username, static address, port ranges, hexadecimal LoRaWAN identifiers and key, CA certificate format) and saves nothing if any check fails.
- **No restart endpoint.** After a successful save the node restarts by itself after 12 s; the former `/restart` endpoint is gone.
- **Idle timeout.** With no device connected for 15 minutes, the portal stops and the node sleeps until the USER button is pressed (not in the recovery image built with `SENNSE_FORCE_ONBOARDING`).

Before 0.0.7 the access point `SENNSE_CNR_Setup` had the same name on every node, the password `sennse` was fixed in the code, a fixed cookie (`auth=sennse_authenticated`) bypassed it, the stored credentials were sent back in the page, `/restart` needed no login and LoRaWAN values were not checked.

### Communication

- **MQTT without TLS by default.** Unless `thingsBoardTls` is on (since 0.0.19), telemetry, attributes, the device token and OTA images travel unencrypted over TCP. Nodes are migrated with TLS off; switch them as described in the README (*Moving installed nodes to MQTT over TLS*) and then close the plain port on the server.
- **MQTT over TLS: trust and revocation.** The node trusts the built-in Let's Encrypt roots (ISRG Root X1, valid until 2035, and X2, until 2040) and the optional custom CA. Revocation is not checked (no CRL, no OCSP). If Let's Encrypt starts issuing from roots that do not chain to X1 or X2, the bundle must be updated by OTA beforehand. The certificate dates are checked only once the clock is synchronized (section 6.2). The client is not authenticated by a certificate: the device token remains the credential, now inside TLS.
- **Remote transport change.** Anyone who can set shared attributes can point the node to another MQTT server (`mqttServer`); with TLS the node still verifies that server's certificate. The device token would then be sent to that server: restrict who can edit shared attributes on the platform.
- **LoRaWAN credentials through ThingsBoard.** The firmware publishes DevEUI and AppEUI as client attributes; the AppKey is no longer published (since 0.0.5), but a value published by older firmware stays on the server until deleted there. The firmware still accepts new values for all three as shared attributes: anyone who can set shared attributes can replace the AppKey, and the unencrypted MQTT traffic exposes it when it is set this way.
- **OTA.** No signature verification; the integrity check relies on the checksum supplied by the server.

### Storage of credentials

All credentials are stored in plain text in NVS, as a binary structure, and in `/config.json` on SPIFFS. Flash encryption and secure boot are not enabled. Anyone with physical access to the serial port can read the flash. The firmware never prints credentials on the console, even with `SENNSE_DEBUG_LOGS`. Keep real values out of `data/config.json` in version control.

### WPA2-Enterprise

- **Server validation is optional.** Without `/wifi_ca.pem` the device does not verify the RADIUS server and sends the account credentials (protected only by the PEAP/TTLS tunnel) to any access point that advertises the SSID. Install the CA certificate of the institution's RADIUS server. Prefer a service account dedicated to the device over a personal account.
- **Certificate dates before the first NTP sync.** While the system clock is not set (first start, or after a power loss), the validity period of the server certificate is not checked; the chain is. After the first NTP synchronization, the clock is kept across deep sleep and the dates are checked.
- **Flash usage.** The EAP supplicant increases the application image by about 140 KB; with the default partition table the image uses about 99% of the 1.25 MB application slot. Further features, or an OTA image larger than the slot, require a larger application partition, which can only be installed by USB.

### Hardware access

- **LAN8720A.** The firmware offers no API for direct PHY register access over MDIO. Diagnostics are limited to the link events, speed and duplex reported by the Arduino `ETH` class. Any direct register access would have to go through the ESP-IDF Ethernet driver; that has not been implemented or validated.
- **SX1276.** LMIC owns the radio, its timing (receive windows) and its interrupts; LMIC must be serviced with `os_runloop_once()` while it is active. Do not access radio registers outside LMIC. Observe the shared-bus rules of [section 6.4](#64-shared-spi-bus-lora-and-microsd): never with the card enabled, never with the radio unpowered, chip selects deasserted, and no long blocking during a transmission.
- **BQ25186.**
  - STAT1 contains read-to-clear bits and FLAG0 is read-to-clear in its entirety. Every read consumes events, including reads made by `readRegister()`/`readRegisterRaw()` or by `read()`.
  - The typed `writeRegister()` refuses read-only, mixed and read-to-clear registers. The raw functions perform no validation.
  - `SHIP_RST` writes and the mode commands can disconnect the system supply or reset the charger. An ACK proves only the I²C transfer.
  - The firmware disables the charger's I²C watchdog at every start, because the host sleeps longer than any watchdog period. If the watchdog were enabled, the charger would return to its default charge settings when it expired.
  - The `VBAT_CTRL` write sets bit 7 to 0. The datasheet labels that bit RESERVED in one place and PG_MODE in another, and the firmware does not interpret it.
  - Charge voltage and current must be chosen for the installed cell.
- **MAX17048 ModelGauge.**
  - The generic model is used; no custom model is loaded. RCOMP follows the board temperature (section 3.4).
  - `requestQuickStart()` restarts the SOC estimate from an instantaneous voltage and should be used only with a relaxed cell.
  - `requestPowerOnReset()` resets the device configuration and state, and its completion cannot be confirmed over I²C.
  - The STATUS alert flags are cleared by writing 0. The driver writes the other flags as 1, so that they are preserved.
  - Do not write reserved or undocumented addresses. The model TABLE needs an unlock procedure that is not implemented.
- **Battery detection.** On external power with VCELL ≥ 4.10 V it relies on a CHG_DIS test repeated at most hourly (section 5.6): a change of cell in that state is seen with up to one hour of delay.

### Sensors

- **`bmeCalibrationMode` has no effect** (section 4.4).
- **BSEC2 operating mode.** BSEC2 runs in ULP mode (300 s) with a 64-bit RTC time base that survives power-on, OTA restarts and Bsec2's 32-bit overflow (section 4.2). Its state is bound to the port, not to the module (section 4.3).
- **CO2-equivalent** is an estimate computed by BSEC2, not a direct CO2 measurement.

### Timing of the acquisition cycle and deep sleep

- The real acquisition period is the base interval **plus** the time awake. The time awake grows with failed transports, the OTA check and queued LoRaWAN uplinks (section 2.4).
- The portal accepts base intervals from 15 to 3600 s, shared attributes from 1 to 86,400 s. Very short intervals keep the device awake for most of the period.
- `cycleTick` lives in RTC memory, so a power cycle restarts the transmission schedule.
- The clock survives deep sleep but not a power loss, and it is synchronized only through ThingsBoard sessions (section 6.2).
- The USER button wakes the device and starts an additional acquisition cycle.

### Build options

| Macro | Status |
|---|---|
| `SENNSE_DEBUG_LOGS` | **Supported** development option. Add `-D SENNSE_DEBUG_LOGS` to `build_flags`. It enables detailed logs and an I²C scan at start-up, and stops suppressing the "no card" errors of the SD driver. Do not use it in release builds. |
| `SENNSE_FORCE_ONBOARDING` | **Not supported.** It forces the portal at every start, with the stored credentials pre-filled, and the device never measures. The corresponding build environment is not distributed. |
| `SENNSE_PHASE_TIMING` | **Not supported.** The timing-mark implementation is not distributed: defining the macro makes the link fail. Without it, the `PHASE_*` macros generate no code. |
| `SENNSE_PROFILE_TRANSPORT` | **Not supported.** The default `-1` selects the normal behavior; other values force a fixed transport and a transmission at every cycle. |

### Reconfiguration without the recovery build

A dedicated configuration-recovery build is not part of the distribution. The release firmware offers these alternatives, described from the source code and not validated on the board:

| Procedure | Effect | Consequences |
|---|---|---|
| Factory reset (USER button, 5 s) | Erases the configuration, `/config.json` and the whole NVS partition; the portal opens at the next start | BSEC2 calibration states, queued samples, record counter and time reference are lost |
| `uploadfs` with the template | Replaces `/config.json`; the portal opens at the next start | NVS (queue, BSEC2 states, counter) is kept; all settings must be entered again |
| `uploadfs` with a complete `config.json` | Applies that configuration directly at the next start | The file contains credentials and must be handled accordingly |
| ThingsBoard shared attributes | Changes the parameters listed in section 8.4 | Requires a working ThingsBoard connection; Wi-Fi and ThingsBoard credentials cannot be changed this way |

### Fixed values in the code

The NTP server (`pool.ntp.org`) and time offsets, the Ethernet host name (`SENNSE_CNR_TEST`), the access point address (192.168.4.1; the name `SENNSE-XXXX` is derived from the Wi-Fi station MAC address and also appears in the boot banner and in the `nodeId` attribute), the portal timeout (15 min), the charge settings (4.20 V, 100 mA) and the queue capacity (5) are constants in the source code.
