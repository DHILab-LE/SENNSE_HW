/**
 * SENNSE telemetry record - LoRaWAN payload decoder (record format version 1).
 *
 * Decodes the 36-byte uplink produced by the firmware (src/include/telemetry_record.h)
 * into the same keys and values that the firmware sends to ThingsBoard over
 * Ethernet and Wi-Fi, so that the device telemetry is identical on every transport.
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
 *   0  u8   format version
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
 */

var RECORD_FORMAT_VERSION = 1;
var RECORD_SIZE = 36;

function u8(b, i) { return b[i] & 0xFF; }
function u16(b, i) { return ((b[i] & 0xFF) << 8) | (b[i + 1] & 0xFF); }
function i16(b, i) { var v = u16(b, i); return v >= 0x8000 ? v - 0x10000 : v; }
function u24(b, i) { return ((b[i] & 0xFF) << 16) | ((b[i + 1] & 0xFF) << 8) | (b[i + 2] & 0xFF); }
function u32(b, i) { return u16(b, i) * 65536 + u16(b, i + 2); }

function decodeRecord(bytes) {
  if (!bytes || bytes.length !== RECORD_SIZE) {
    return { error: "unexpected payload length " + (bytes ? bytes.length : 0) + ", expected " + RECORD_SIZE };
  }
  if (u8(bytes, 0) !== RECORD_FORMAT_VERSION) {
    return { error: "unsupported record format version " + u8(bytes, 0) };
  }

  var flags = u8(bytes, 1);
  var timestampValid = (flags & 0x01) !== 0;
  var brightnessValid = (flags & 0x02) !== 0;
  var sdValid = (flags & 0x04) !== 0;

  var d = {};
  if (timestampValid) {
    d.ts = u32(bytes, 2) * 1000;
  }
  d.data_temperature = i16(bytes, 6) / 100;
  d.data_humidity = u16(bytes, 8) / 100;
  d.data_dew_point = i16(bytes, 10) / 100;
  d.data_pressure = u16(bytes, 12) / 10;
  d.data_co2 = u16(bytes, 14);
  d.data_brightnessValid = brightnessValid;
  if (brightnessValid) {
    d.data_brightness = u24(bytes, 16) / 10;
  }
  d.data_batteryVoltage = u16(bytes, 19) / 1000;
  d.data_batteryPresent = (flags & 0x08) !== 0;
  d.data_batterySOC = u16(bytes, 21) / 100;
  d.data_batteryRate = i16(bytes, 23) / 100;
  d.data_chargerState = u8(bytes, 25);
  d.data_externalPower = (flags & 0x10) !== 0;
  d.data_chargerFault = (flags & 0x20) !== 0;
  d.data_sdValid = sdValid;
  if (sdValid) {
    d.data_sdPercentage = u16(bytes, 26) / 100;
    d.data_sdUsedKiloBytes = u32(bytes, 28);
    d.data_sdTotalKiloBytes = u32(bytes, 32);
  }
  d.data_sampleOrigin = (flags & 0x40) !== 0 ? "BUFFERED" : "LIVE";
  d.data_currentConnection = "LoRa";
  d.data_recordVersion = RECORD_FORMAT_VERSION;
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
  module.exports = { decodeRecord: decodeRecord, decodeUplink: decodeUplink, Decode: Decode };
}
