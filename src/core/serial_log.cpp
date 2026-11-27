#include "serial_log.h"

void printToSerial(const Data &data)
{
    const auto printChannel = [](const char *label, const SensorChannelData &channel)
    {
        if (channel.bmeValid)
        {
            Serial.printf("[SENSORS][%s] Temperature: %.2f C | Humidity: %.2f %% | Pressure: %.2f hPa | Dew point: %.2f C\n",
                          label, channel.temperature, channel.humidity, channel.pressure, channel.dewPoint);
        }
        else if (channel.configured)
        {
            Serial.printf("[SENSORS][%s] Environmental values unavailable\n", label);
        }

        if (!channel.configured)
            return;
        Serial.printf("[SENSORS][%s] Light: ", label);
        if (channel.lightValid)
            Serial.printf("%.2f lux", channel.brightness);
        else if (!channel.lightAvailable)
            Serial.print("unavailable");
        else
            Serial.print("measurement unavailable/invalid");
        if (channel.bmeValid)
            Serial.printf(" | CO2eq: %.0f ppm\n", channel.co2Equivalent);
        else
            Serial.println(" | CO2eq: unavailable");
    };

    Serial.printf("[RECORD] Sequence: %lu\n", static_cast<unsigned long>(data.sequence));

    printChannel("INTERNAL", data.internal);
    if (data.e0.configured)
        printChannel("E0", data.e0);
    if (data.e1.configured)
        printChannel("E1", data.e1);

    if (!data.internal.configured && !data.e0.configured && !data.e1.configured)
    {
        Serial.println("[SENSORS] No configured sensor channels");
    }

    if (!data.fuelGaugeValid)
    {
        Serial.print("[POWER] Battery gauge: measurement unavailable");
    }
    else if (data.batteryPresent)
    {
        if (data.batterySocValid)
            Serial.printf("[POWER] Battery: %.1f%% (%.3f V, %+.1f %%/h)",
                          data.batteryStateOfCharge, data.batteryVoltage,
                          data.batteryRatePercentPerHour);
        else
            Serial.printf("[POWER] Battery: SOC invalid (%.1f%%) | %.3f V",
                          data.batteryStateOfCharge, data.batteryVoltage);
    }
    else
    {
        Serial.print("[POWER] Battery: not detected");
    }
    if (data.chargerValid)
        Serial.printf(" | External power: %s | Charger state: %u | Fault: %s\n",
                      data.externalPowerPresent ? "YES" : "NO",
                      static_cast<unsigned>(data.chargerState),
                      data.chargerFault ? "ACTIVE" : "NONE");
    else
        Serial.println(data.fuelGaugeValid ? " | Charger: measurement unavailable"
                                           : "[POWER] Battery gauge: measurement unavailable | Charger: measurement unavailable");
}
