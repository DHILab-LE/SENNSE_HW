// Sensors of the second-generation SENNSE board (build flag SENNSE_BOARD_GEN2).
//
// One internal sensor set on the I2C bus (GPIO21/GPIO22) and a DHT22 on GPIO14:
//   AHT20/AHT21 (0x38)  temperature and relative humidity (primary)
//   DHT22               temperature and relative humidity (fallback)
//   ENS160 (0x53)       equivalent CO2, TVOC and air quality index
//   BH1750 (0x23)       illuminance
// The board has no pressure sensor, no battery and no external sensor ports.
// Pressure is reported as NaN, so the telemetry record omits it.
#include "sensors.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pins.h"
#include "provenance.h"

bool sensorsInitializationOk = true;

namespace
{
constexpr uint8_t AHT_ADDRESS = 0x38U;
constexpr uint8_t ENS160_ADDRESS = 0x53U;
constexpr uint8_t BH1750_ADDRESS = 0x23U;

// ENS160 registers and values (datasheet SC-001224-DS).
constexpr uint8_t ENS160_REG_PART_ID = 0x00U;
constexpr uint8_t ENS160_REG_OPMODE = 0x10U;
constexpr uint8_t ENS160_REG_TEMP_IN = 0x13U;
constexpr uint8_t ENS160_REG_DEVICE_STATUS = 0x20U;
constexpr uint8_t ENS160_REG_DATA_AQI = 0x21U;
constexpr uint16_t ENS160_PART_ID = 0x0160U;
constexpr uint8_t ENS160_OPMODE_STANDARD = 0x02U;
constexpr uint8_t ENS160_VALIDITY_NORMAL = 0U;
constexpr uint8_t ENS160_VALIDITY_WARM_UP = 1U;
constexpr uint8_t ENS160_VALIDITY_INITIAL_START_UP = 2U;
constexpr uint8_t ENS160_VALIDITY_INVALID = 3U;

// Description of the measurement chain, hashed into the configuration hash
// in place of the BSEC2 configuration blob of the third-generation board.
#if defined(SENNSE_BOARD_GEN25)
constexpr char SENSOR_CHAIN[] = "gen25;dht22;display-st7735";
constexpr bool HAS_I2C_SENSORS = false; // GPIO22 drives the TFT: no I2C bus.
#else
constexpr char SENSOR_CHAIN[] =
    "gen2;aht2x;dht22-fallback;ens160-standard;bh1750-onetime-h";
constexpr bool HAS_I2C_SENSORS = true;
#endif

struct Gen2Modules
{
    bool ahtSeen = false;
    bool ahtResponding = false;
    bool ensSeen = false;
    bool ensResponding = false;
    bool bh1750Seen = false;
    bool bh1750Responding = false;
    bool dhtSeen = false;
    bool dhtResponding = false;
};
Gen2Modules modules;

bool writeBytes(uint8_t address, const uint8_t *bytes, size_t length)
{
    Wire.beginTransmission(address);
    Wire.write(bytes, length);
    return Wire.endTransmission() == 0;
}

bool writeRegister(uint8_t address, uint8_t reg, const uint8_t *bytes, size_t length)
{
    Wire.beginTransmission(address);
    Wire.write(reg);
    if (length > 0U)
        Wire.write(bytes, length);
    return Wire.endTransmission() == 0;
}

bool readRegister(uint8_t address, uint8_t reg, uint8_t *bytes, size_t length)
{
    Wire.beginTransmission(address);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0)
        return false;
    if (Wire.requestFrom(address, static_cast<uint8_t>(length)) != length)
        return false;
    for (size_t i = 0U; i < length; ++i)
        bytes[i] = static_cast<uint8_t>(Wire.read());
    return true;
}

bool present(uint8_t address)
{
    Wire.beginTransmission(address);
    return Wire.endTransmission() == 0;
}

float dewPointC(float temperature, float humidity)
{
    if (!isfinite(temperature) || !isfinite(humidity) || humidity <= 0.0f)
        return NAN;
    constexpr double a = 17.62;
    constexpr double b = 243.12;
    const double alpha = log(humidity / 100.0) + (a * temperature) / (b + temperature);
    return static_cast<float>((b * alpha) / (a - alpha));
}

// ---------------------------------------------------------------- AHT20/AHT21

uint8_t ahtCrc8(const uint8_t *data, size_t length)
{
    uint8_t crc = 0xFFU;
    for (size_t i = 0U; i < length; ++i)
    {
        crc ^= data[i];
        for (uint8_t bit = 0U; bit < 8U; ++bit)
            crc = (crc & 0x80U) ? static_cast<uint8_t>((crc << 1) ^ 0x31U) : static_cast<uint8_t>(crc << 1);
    }
    return crc;
}

bool ahtRead(float &temperature, float &humidity)
{
    if (Wire.requestFrom(AHT_ADDRESS, static_cast<uint8_t>(1)) != 1)
        return false;
    const uint8_t status = static_cast<uint8_t>(Wire.read());
    if ((status & 0x08U) == 0U)
    {
        // Not calibrated: load the calibration coefficients.
        const uint8_t init[3] = {0xBEU, 0x08U, 0x00U};
        if (!writeBytes(AHT_ADDRESS, init, sizeof(init)))
            return false;
        delay(10);
    }
    const uint8_t trigger[3] = {0xACU, 0x33U, 0x00U};
    if (!writeBytes(AHT_ADDRESS, trigger, sizeof(trigger)))
        return false;
    uint8_t frame[7] = {0};
    for (uint8_t attempt = 0U; attempt < 5U; ++attempt)
    {
        delay(attempt == 0U ? 80 : 20);
        if (Wire.requestFrom(AHT_ADDRESS, static_cast<uint8_t>(sizeof(frame))) != sizeof(frame))
            return false;
        for (uint8_t &byte : frame)
            byte = static_cast<uint8_t>(Wire.read());
        if ((frame[0] & 0x80U) == 0U)
            break;
    }
    if ((frame[0] & 0x80U) != 0U || ahtCrc8(frame, 6U) != frame[6])
        return false;
    const uint32_t rawHumidity = (static_cast<uint32_t>(frame[1]) << 12) |
                                 (static_cast<uint32_t>(frame[2]) << 4) | (frame[3] >> 4);
    const uint32_t rawTemperature = (static_cast<uint32_t>(frame[3] & 0x0FU) << 16) |
                                    (static_cast<uint32_t>(frame[4]) << 8) | frame[5];
    humidity = static_cast<float>(rawHumidity) * 100.0f / 1048576.0f;
    temperature = static_cast<float>(rawTemperature) * 200.0f / 1048576.0f - 50.0f;
    return humidity >= 0.0f && humidity <= 100.0f && temperature > -45.0f && temperature < 90.0f;
}

// ---------------------------------------------------------------------- DHT22

bool dhtRead(float &temperature, float &humidity)
{
    const uint8_t pin = PIN_DHT22;
    uint8_t data[5] = {0};
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
    delay(2);
    pinMode(pin, INPUT_PULLUP);
    auto waitLevel = [pin](int level, uint32_t timeoutUs) -> int32_t {
        const uint32_t start = micros();
        while (digitalRead(pin) != level)
            if (micros() - start > timeoutUs)
                return -1;
        return static_cast<int32_t>(micros() - start);
    };
    noInterrupts();
    bool ok = waitLevel(LOW, 200) >= 0 && waitLevel(HIGH, 120) >= 0 && waitLevel(LOW, 120) >= 0;
    for (uint8_t i = 0U; ok && i < 40U; ++i)
    {
        if (waitLevel(HIGH, 100) < 0)
        {
            ok = false;
            break;
        }
        const int32_t highUs = waitLevel(LOW, 120);
        if (highUs < 0)
        {
            ok = false;
            break;
        }
        data[i / 8U] = static_cast<uint8_t>((data[i / 8U] << 1) | (highUs > 45 ? 1U : 0U));
    }
    interrupts();
    pinMode(pin, INPUT);
    if (!ok || static_cast<uint8_t>(data[0] + data[1] + data[2] + data[3]) != data[4])
        return false;
    humidity = static_cast<float>((data[0] << 8) | data[1]) / 10.0f;
    const float magnitude = static_cast<float>(((data[2] & 0x7FU) << 8) | data[3]) / 10.0f;
    temperature = (data[2] & 0x80U) ? -magnitude : magnitude;
    return humidity <= 100.0f && temperature > -40.0f && temperature < 80.0f;
}

// --------------------------------------------------------------------- BH1750

bool bh1750Read(float &lux)
{
    const uint8_t powerOn = 0x01U;
    const uint8_t oneTimeHighResolution = 0x20U;
    if (!writeBytes(BH1750_ADDRESS, &powerOn, 1U) ||
        !writeBytes(BH1750_ADDRESS, &oneTimeHighResolution, 1U))
        return false;
    delay(180);
    if (Wire.requestFrom(BH1750_ADDRESS, static_cast<uint8_t>(2)) != 2)
        return false;
    const uint8_t high = static_cast<uint8_t>(Wire.read());
    const uint8_t low = static_cast<uint8_t>(Wire.read());
    lux = static_cast<float>((high << 8) | low) / 1.2f;
    return true;
}

// --------------------------------------------------------------------- ENS160

struct Ens160Reading
{
    bool valid = false; ///< Output not flagged invalid and eCO2 in range.
    uint8_t validity = ENS160_VALIDITY_INVALID;
    uint8_t aqi = 0U;
    uint16_t tvocPpb = 0U;
    uint16_t eco2Ppm = 0U;
};

bool ens160Begin()
{
    uint8_t id[2] = {0};
    if (!readRegister(ENS160_ADDRESS, ENS160_REG_PART_ID, id, sizeof(id)) ||
        static_cast<uint16_t>(id[0] | (id[1] << 8)) != ENS160_PART_ID)
        return false;
    uint8_t mode = 0U;
    if (!readRegister(ENS160_ADDRESS, ENS160_REG_OPMODE, &mode, 1U))
        return false;
    if (mode == ENS160_OPMODE_STANDARD)
        return true; // Already running: its warm-up continues across deep sleep.
    const uint8_t standard = ENS160_OPMODE_STANDARD;
    if (!writeRegister(ENS160_ADDRESS, ENS160_REG_OPMODE, &standard, 1U))
        return false;
    Serial.println("[ENS160] Standard mode started (warm-up 3 min; first start-up 1 h)");
    return true;
}

void ens160Compensate(float temperature, float humidity)
{
    if (!isfinite(temperature) || !isfinite(humidity))
        return;
    const uint16_t kelvin64 = static_cast<uint16_t>(lroundf((temperature + 273.15f) * 64.0f));
    const uint16_t humidity512 = static_cast<uint16_t>(lroundf(humidity * 512.0f));
    const uint8_t bytes[4] = {static_cast<uint8_t>(kelvin64 & 0xFFU), static_cast<uint8_t>(kelvin64 >> 8),
                              static_cast<uint8_t>(humidity512 & 0xFFU), static_cast<uint8_t>(humidity512 >> 8)};
    writeRegister(ENS160_ADDRESS, ENS160_REG_TEMP_IN, bytes, sizeof(bytes));
}

bool ens160Read(Ens160Reading &reading)
{
    uint8_t status = 0U;
    // Standard mode produces new data every second.
    for (uint8_t attempt = 0U; attempt < 12U; ++attempt)
    {
        if (!readRegister(ENS160_ADDRESS, ENS160_REG_DEVICE_STATUS, &status, 1U))
            return false;
        if (status & 0x02U)
            break;
        delay(100);
    }
    uint8_t data[5] = {0};
    if (!readRegister(ENS160_ADDRESS, ENS160_REG_DATA_AQI, data, sizeof(data)))
        return false;
    reading.validity = static_cast<uint8_t>((status >> 2) & 0x03U);
    reading.aqi = static_cast<uint8_t>(data[0] & 0x07U);
    reading.tvocPpb = static_cast<uint16_t>(data[1] | (data[2] << 8));
    reading.eco2Ppm = static_cast<uint16_t>(data[3] | (data[4] << 8));
    reading.valid = (status & 0x40U) == 0U && reading.validity != ENS160_VALIDITY_INVALID &&
                    reading.eco2Ppm >= 400U;
    return true;
}

/// ENS160 validity flag mapped onto the record's CO2 accuracy scale (0-3).
uint8_t ens160Accuracy(uint8_t validity)
{
    switch (validity)
    {
    case ENS160_VALIDITY_NORMAL: return 3U;
    case ENS160_VALIDITY_WARM_UP: return 1U;
    default: return 0U;
    }
}

const char *ens160ValidityName(uint8_t validity)
{
    switch (validity)
    {
    case ENS160_VALIDITY_NORMAL: return "normal";
    case ENS160_VALIDITY_WARM_UP: return "warm-up";
    case ENS160_VALIDITY_INITIAL_START_UP: return "initial start-up";
    default: return "invalid";
    }
}

uint32_t crc32Ieee(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0U; i < length; ++i)
    {
        crc ^= data[i];
        for (uint8_t bit = 0U; bit < 8U; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}
} // namespace

void checkBmeStatus() {}

void saveBsecConfig() {}

PortalPowerStatus readPortalPowerStatus()
{
    return PortalPowerStatus{}; // Mains powered, no battery.
}

void sensorSetup()
{
    if (!HAS_I2C_SENSORS)
    {
        Serial.println("[SENSORS] Board 2.5: DHT22 only");
        return;
    }
    modules.ahtResponding = present(AHT_ADDRESS);
    modules.ensResponding = ens160Begin();
    modules.bh1750Responding = present(BH1750_ADDRESS);
    Serial.printf("[SENSORS] AHT2x: %s | ENS160: %s | BH1750: %s\n",
                  modules.ahtResponding ? "OK" : "absent", modules.ensResponding ? "OK" : "absent",
                  modules.bh1750Responding ? "OK" : "absent");
    sensorsInitializationOk = modules.ahtResponding || modules.ensResponding || modules.bh1750Responding;
}

Data sensorRead()
{
    Data data{};
    data.internal.configured = true;
    data.temperature = NAN;
    data.humidity = NAN;
    data.pressure = NAN;
    data.co2Equivalent = NAN;
    data.dewPoint = NAN;
    data.brightness = NAN;
    data.batteryVoltage = NAN;
    data.batteryStateOfCharge = NAN;
    data.batteryRatePercentPerHour = NAN;
    SensorChannelData &channel = data.internal;
    channel.pressure = NAN;
    channel.co2Equivalent = NAN;

    // Temperature and humidity: AHT2x, else DHT22.
    float temperature = NAN;
    float humidity = NAN;
    modules.ahtResponding = HAS_I2C_SENSORS && ahtRead(temperature, humidity);
    const char *source = "AHT2x";
    modules.dhtResponding = false;
    if (!modules.ahtResponding)
    {
        source = "DHT22";
        modules.dhtResponding = dhtRead(temperature, humidity);
        if (!modules.dhtResponding)
        {
            delay(2100); // The DHT22 answers at most every 2 s.
            modules.dhtResponding = dhtRead(temperature, humidity);
        }
    }
    const bool climateValid = modules.ahtResponding || modules.dhtResponding;
    if (climateValid)
    {
        channel.temperature = temperature;
        channel.humidity = humidity;
        channel.dewPoint = dewPointC(temperature, humidity);
        Serial.printf("[SENSORS] %s: %.2f C | %.1f %%RH\n", source, temperature, humidity);
    }
    else
    {
        Serial.println("[SENSORS] Temperature and humidity: FAILED (AHT2x and DHT22)");
    }

    // Equivalent CO2: ENS160, compensated with the temperature and humidity above.
    Ens160Reading ens;
    if (HAS_I2C_SENSORS && !modules.ensResponding)
        modules.ensResponding = ens160Begin();
    if (modules.ensResponding)
    {
        if (climateValid)
            ens160Compensate(temperature, humidity);
        modules.ensResponding = ens160Read(ens);
    }
    if (modules.ensResponding)
    {
        Serial.printf("[ENS160] eCO2 %u ppm | TVOC %u ppb | AQI %u | %s\n", ens.eco2Ppm, ens.tvocPpb,
                      ens.aqi, ens160ValidityName(ens.validity));
        if (ens.valid)
        {
            channel.co2Equivalent = static_cast<float>(ens.eco2Ppm);
            channel.co2Accuracy = ens160Accuracy(ens.validity);
            channel.bsecStabilized = ens.validity == ENS160_VALIDITY_NORMAL;
        }
    }
    else if (HAS_I2C_SENSORS)
    {
        Serial.println("[ENS160] Read FAILED");
    }

    // The environmental channel is valid with temperature and humidity; the
    // record omits each quantity that is NaN (pressure always, CO2 when the
    // ENS160 output is invalid).
    channel.present = climateValid || modules.ensResponding;
    channel.bmeAvailable = climateValid;
    channel.bmeValid = climateValid;
    data.environmentalValid = climateValid;
    if (climateValid)
    {
        data.temperature = channel.temperature;
        data.humidity = channel.humidity;
        data.dewPoint = channel.dewPoint;
        data.co2Equivalent = channel.co2Equivalent;
    }

    // Illuminance.
    float lux = NAN;
    modules.bh1750Responding = HAS_I2C_SENSORS && bh1750Read(lux);
    channel.lightAvailable = modules.bh1750Responding;
    channel.lightValid = modules.bh1750Responding && isfinite(lux);
    if (channel.lightValid)
        channel.brightness = lux;
    updateBrightnessAverage(data);
    if (data.brightnessValid)
        Serial.printf("[SENSORS] Brightness: %.1f lux\n", data.brightness);
    else if (HAS_I2C_SENSORS)
        Serial.println("[SENSORS] Brightness: FAILED (BH1750)");

    modules.ahtSeen = modules.ahtSeen || modules.ahtResponding;
    modules.ensSeen = modules.ensSeen || modules.ensResponding;
    modules.bh1750Seen = modules.bh1750Seen || modules.bh1750Responding;
    modules.dhtSeen = modules.dhtSeen || modules.dhtResponding;
    return data;
}

SensorModuleInfo sensorModuleInfo(uint8_t)
{
    return SensorModuleInfo{}; // Third-generation modules only; see Provenance::sensorModulesJson().
}

uint32_t bsecConfigCrc32()
{
    return crc32Ieee(reinterpret_cast<const uint8_t *>(SENSOR_CHAIN), sizeof(SENSOR_CHAIN) - 1U);
}

const char *bsecVersionText()
{
#if defined(SENNSE_BOARD_GEN25)
    return "none/gen25-dht22";
#else
    return "none/gen2-ens160-standard";
#endif
}

namespace Provenance
{
size_t sensorModulesJson(char *output, size_t capacity)
{
    if (output == nullptr || capacity == 0U)
        return 0U;
    StaticJsonDocument<256> document;
    JsonArray list = document.to<JsonArray>();
    JsonObject entry = list.createNestedObject();
    entry["port"] = "int";
#if defined(SENNSE_BOARD_GEN25)
    entry["board"] = "gen25";
    entry["display"] = "st7735";
#else
    entry["board"] = "gen2";
#endif
    auto add = [&entry](const char *name, bool seen, bool responding) {
        if (seen)
            entry[name] = responding ? "present" : "not_responding";
    };
    add("aht2x", modules.ahtSeen, modules.ahtResponding);
    add("ens160", modules.ensSeen, modules.ensResponding);
    add("bh1750", modules.bh1750Seen, modules.bh1750Responding);
    add("dht22", modules.dhtSeen, modules.dhtResponding);
    if (document.overflowed() || measureJson(document) >= capacity)
        return 0U;
    return serializeJson(document, output, capacity);
}
} // namespace Provenance
