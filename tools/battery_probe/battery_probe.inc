// Bench probe: does the board have a battery? Appended to a temporary copy of
// sensors.cpp by tools/battery_probe/build.sh (it needs the file's static
// fuelGauge and charger objects). Not part of the firmware.
//
// Each round: baseline readings, then charging disabled for 3 s (cell voltage
// sampled every 50 ms), then charging enabled again for 3 s.

static void probeSample(const char *phase, uint32_t t0)
{
    float volts = 0.0f;
    const bool gaugeOk = fuelGauge.readVoltageVolts(volts);
    Bq25186LiveStatus live{};
    const bool chargerOk = charger.readLiveStatus(live);
    Serial.printf("[BATT] %-8s t=%5lu ms | VCELL %s | charge state %s | VIN good %s | TS open/VBAT<halt %s\n",
                  phase, static_cast<unsigned long>(millis() - t0),
                  gaugeOk ? String(volts, 3).c_str() : "READ FAILED",
                  chargerOk ? String(static_cast<int>(live.chargeState)).c_str() : "?",
                  chargerOk ? (live.externalPowerGood ? "yes" : "no") : "?",
                  chargerOk ? (live.thermistorOpenOrBatteryBelowHalt ? "yes" : "no") : "?");
}

static void probeWindow(const char *phase, uint32_t durationMs, float &minV, float &maxV, uint8_t &failures)
{
    const uint32_t t0 = millis();
    uint32_t nextPrint = 0U;
    while (millis() - t0 < durationMs)
    {
        float volts = 0.0f;
        if (fuelGauge.readVoltageVolts(volts))
        {
            if (volts < minV) minV = volts;
            if (volts > maxV) maxV = volts;
        }
        else if (failures < 255U)
        {
            ++failures;
        }
        if (millis() - t0 >= nextPrint)
        {
            probeSample(phase, t0);
            nextPrint += 500U;
        }
        delay(50);
    }
}

static void probeRegisters(const char *when)
{
    ChargerReading reading;
    const bool ok = charger.read(reading, false);
    Bq25186Configuration config;
    const bool configOk = charger.readConfiguration(config);
    Serial.printf("[BATT] REGS %-10s | %s STAT0 0x%02X STAT1 0x%02X FLAG0 0x%02X | CHG_DIS %s | timer code %d\n",
                  when, ok ? "OK" : "READ FAILED", static_cast<unsigned>(reading.status0),
                  static_cast<unsigned>(reading.status1), static_cast<unsigned>(reading.flags),
                  configOk ? (config.chargingDisabled ? "yes" : "no") : "?",
                  configOk ? static_cast<int>(config.safetyTimer) : -1);
}

void runBatteryProbe()
{
    probeRegisters("at start");
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    for (uint32_t round = 1;; ++round)
    {
        Serial.printf("\n[BATT] ==== node SENNSE-%02X%02X | round %lu ====\n", mac[4], mac[5],
                      static_cast<unsigned long>(round));
        float baseMin = 9.0f, baseMax = 0.0f, offMin = 9.0f, offMax = 0.0f, onMin = 9.0f, onMax = 0.0f;
        uint8_t baseFail = 0U, offFail = 0U, onFail = 0U;
        probeWindow("charging", 1000U, baseMin, baseMax, baseFail);
        const bool disabled = charger.setChargingEnabled(false);
        Serial.printf("[BATT] charging disabled: %s\n", disabled ? "OK" : "I2C FAILED");
        probeWindow("CHG_OFF", 3000U, offMin, offMax, offFail);
        const bool enabled = charger.setChargingEnabled(true);
        Serial.printf("[BATT] charging enabled again: %s\n", enabled ? "OK" : "I2C FAILED");
        probeWindow("CHG_ON", 3000U, onMin, onMax, onFail);
        probeRegisters("after on");
        Serial.printf("[BATT] SUMMARY SENNSE-%02X%02X | charging %.3f-%.3f V | charge off %.3f-%.3f V "
                      "(gauge read failures %u) | back on %.3f-%.3f V\n",
                      mac[4], mac[5], baseMin, baseMax, offMin, offMax, offFail, onMin, onMax);
        delay(10000);
    }
}
