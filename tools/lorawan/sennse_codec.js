/**
 * SENNSE telemetry record - LoRaWAN payload decoder (record format versions 1 and 2).
 *
 * Decodes the uplink produced by the firmware (src/include/telemetry_record.h)
 * into the same keys and values that the firmware sends to ThingsBoard over
 * Ethernet and Wi-Fi, so that the device telemetry is identical on every transport.
 * The format version in byte 0 selects the layout:
 *   - version 1, 36 bytes: firmware up to 0.0.19, and firmware 0.1.0 when a
 *     version 2 frame does not fit the data rate (all values present, as in v1);
 *   - version 2, 45 bytes: firmware 0.1.0 and later. A value whose validity bit
 *     is clear is omitted, never returned as 0.
 *
 * Deploy this decoder to the network server BEFORE the first node with
 * record version 2 is installed. CODEC_VERSION is returned as
 * data_decoderVersion with every record.
 *
 * Installation: ChirpStack > Device profile > Codec > JavaScript functions.
 *   - ChirpStack v4 (and The Things Stack): decodeUplink(input)
 *   - ChirpStack v3: Decode(fPort, bytes, variables)
 *
 * Timestamp: "ts" holds the acquisition time in milliseconds (present only when
 * the device clock was synchronized). Buffered records are acquired before they
 * are sent, so ThingsBoard must store them at "ts":
 *   - ThingsBoard ChirpStack integration (uplink converter): return
 *     telemetry: { ts: decoded.ts, values: decoded-without-ts };
 *   - ChirpStack ThingsBoard integration: the keys become telemetry stored at
 *     arrival time; "ts" is then available as a regular key.
 *
 * Payload layout (big-endian):
 *   0  u8   format version (1 or 2)
 *   1  u8   flags: 0x01 timestamp valid, 0x02 brightness valid, 0x04 microSD valid,
 *               0x08 battery present, 0x10 external power, 0x20 charger fault,
 *               0x40 buffered record
 *   2  u32  timestamp, Unix seconds
 *   6  i16  temperature, 0.01 degC
 *   8  u16  relative humidity, 0.01 %
 *   10 i16  dew point, 0.01 degC
 *   12 u16  pressure, 0.1 hPa
 *   14 u16  CO2 equivalent, ppm
 *   16 u24  brightness, 0.1 lux
 *   19 u16  battery voltage, mV
 *   21 u16  state of charge, 0.01 %
 *   23 i16  charge rate, 0.01 %/h
 *   25 u8   charger state
 *   26 u16  microSD usage, 0.01 %
 *   28 u32  microSD used, KiB
 *   32 u32  microSD capacity, KiB
 * Version 2 only:
 *   36 u32  sequence number (data_seq)
 *   40 u16  validity bitmask (data_validity):
 *               0x0001 temperature, 0x0002 humidity, 0x0004 pressure, 0x0008 CO2eq valid,
 *               0x0010 battery voltage, 0x0020 state of charge and rate, 0x0040 charger valid,
 *               0x0080..0x0400 temperature, humidity, pressure, CO2eq saturated,
 *               0x0800 fuel gauge read (batteryPresent meaningful)
 *   42 u8   status: bits 0-1 time source (0 none, 1 ntp, 2 network),
 *               bits 2-3 CO2eq accuracy, bit 4 BSEC2 stabilized,
 *               bits 5-7 channels (internal, E0, E1)
 *   43 u16  configuration hash (data_cfgHash)
 */

var CODEC_VERSION = "2.0.0";
var RECORD_SIZE_V1 = 36;
var RECORD_SIZE_V2 = 45;
var TIME_SOURCES = ["none", "ntp", "network", "none"];

function u8(b, i) { return b[i] & 0xFF; }
function u16(b, i) { return ((b[i] & 0xFF) << 8) | (b[i + 1] & 0xFF); }
function i16(b, i) { var v = u16(b, i); return v >= 0x8000 ? v - 0x10000 : v; }
function u24(b, i) { return ((b[i] & 0xFF) << 16) | ((b[i + 1] & 0xFF) << 8) | (b[i + 2] & 0xFF); }
function u32(b, i) { return u16(b, i) * 65536 + u16(b, i + 2); }

/** Fields shared by both versions; in version 2, "validity" decides what is present. */
function decodeCommon(bytes, d, validity) {
  var flags = u8(bytes, 1);
  var timestampValid = (flags & 0x01) !== 0;
  var brightnessValid = (flags & 0x02) !== 0;
  var sdValid = (flags & 0x04) !== 0;
  var all = validity === null;
  function has(bit) { return all || (validity & bit) !== 0; }

  if (timestampValid) {
    d.ts = u32(bytes, 2) * 1000;
  }
  if (has(0x0001)) d.data_temperature = i16(bytes, 6) / 100;
  if (has(0x0002)) d.data_humidity = u16(bytes, 8) / 100;
  if (has(0x0001) && has(0x0002)) d.data_dew_point = i16(bytes, 10) / 100;
  if (has(0x0004)) d.data_pressure = u16(bytes, 12) / 10;
  if (has(0x0008)) d.data_co2 = u16(bytes, 14);
  d.data_brightnessValid = brightnessValid;
  if (brightnessValid) {
    d.data_brightness = u24(bytes, 16) / 10;
  }
  if (has(0x0010)) d.data_batteryVoltage = u16(bytes, 19) / 1000;
  if (has(0x0800)) d.data_batteryPresent = (flags & 0x08) !== 0;
  if (has(0x0020)) {
    d.data_batterySOC = u16(bytes, 21) / 100;
    d.data_batteryRate = i16(bytes, 23) / 100;
  }
  if (has(0x0040)) {
    d.data_chargerState = u8(bytes, 25);
    d.data_externalPower = (flags & 0x10) !== 0;
    d.data_chargerFault = (flags & 0x20) !== 0;
  }
  d.data_sdValid = sdValid;
  if (sdValid) {
    d.data_sdPercentage = u16(bytes, 26) / 100;
    d.data_sdUsedKiloBytes = u32(bytes, 28);
    d.data_sdTotalKiloBytes = u32(bytes, 32);
  }
  d.data_sampleOrigin = (flags & 0x40) !== 0 ? "BUFFERED" : "LIVE";
  d.data_currentConnection = "LoRa";
}

function decodeRecord(bytes) {
  if (!bytes || bytes.length < 1) {
    return { error: "empty payload" };
  }
  var version = u8(bytes, 0);
  var expected = version === 1 ? RECORD_SIZE_V1 : version === 2 ? RECORD_SIZE_V2 : 0;
  if (expected === 0) {
    return { error: "unsupported record format version " + version };
  }
  if (bytes.length !== expected) {
    return { error: "unexpected payload length " + bytes.length + " for version " + version +
                    ", expected " + expected };
  }

  var d = {};
  if (version === 1) {
    decodeCommon(bytes, d, null);
  } else {
    var validity = u16(bytes, 40);
    var status = u8(bytes, 42);
    decodeCommon(bytes, d, validity);
    d.data_seq = u32(bytes, 36);
    d.data_tsSource = TIME_SOURCES[status & 0x03];
    d.data_validity = validity;
    if ((validity & 0x0008) !== 0) {
      d.data_co2Accuracy = (status >> 2) & 0x03;
      d.data_bsecStabilized = (status & 0x10) !== 0;
    }
    d.data_channels = (status >> 5) & 0x07;
    d.data_cfgHash = u16(bytes, 43);
    // Without a trusted clock the record has no "ts" (stored at arrival time).
    if (d.data_tsSource === "none") {
      delete d.ts;
    }
  }
  d.data_recordVersion = version;
  d.data_decoderVersion = CODEC_VERSION;
  return d;
}

// ChirpStack v4 / The Things Stack
function decodeUplink(input) {
  var decoded = decodeRecord(input.bytes);
  if (decoded.error) {
    return { errors: [decoded.error] };
  }
  return { data: decoded };
}

// ChirpStack v3
function Decode(fPort, bytes, variables) {
  return decodeRecord(bytes);
}

if (typeof module !== "undefined") {
  module.exports = { decodeRecord: decodeRecord, decodeUplink: decodeUplink, Decode: Decode,
                     CODEC_VERSION: CODEC_VERSION };
}
