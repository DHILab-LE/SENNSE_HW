#include "provenance.h"

#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "sensors.h"

namespace Provenance
{
namespace
{
uint32_t crc32Ieee(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < length; ++i)
    {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8U; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}
} // namespace

size_t canonicalConfig(char *output, size_t capacity)
{
    if (output == nullptr || capacity == 0U)
        return 0U;
    const int length = snprintf(output, capacity,
                                "externalSensorsEnabled=%s;baseIntervalSeconds=%lu;"
                                "dataSendEvery=%u;bsecConfigCrc32=%08lx",
                                deviceConfig.externalSensorsEnabled ? "true" : "false",
                                static_cast<unsigned long>(deviceConfig.baseIntervalSeconds),
                                static_cast<unsigned>(deviceConfig.dataSendEvery),
                                static_cast<unsigned long>(bsecConfigCrc32()));
    if (length <= 0 || static_cast<size_t>(length) >= capacity)
        return 0U;
    return static_cast<size_t>(length);
}

uint32_t configCrc32()
{
    char text[160];
    const size_t length = canonicalConfig(text, sizeof(text));
    return crc32Ieee(reinterpret_cast<const uint8_t *>(text), length);
}

#if !defined(SENNSE_BOARD_GEN2) // The second-generation board defines it in gen2/sensors_gen2.cpp.
size_t sensorModulesJson(char *output, size_t capacity)
{
    if (output == nullptr || capacity == 0U)
        return 0U;
    static const char *const PORTS[3] = {"int", "e0", "e1"};
    StaticJsonDocument<512> document;
    JsonArray modules = document.to<JsonArray>();
    for (uint8_t port = 0U; port < 3U; ++port)
    {
        const SensorModuleInfo info = sensorModuleInfo(port);
        if (!info.bme688Seen && !info.opt3004Seen)
            continue;
        JsonObject entry = modules.createNestedObject();
        entry["port"] = PORTS[port];
        if (info.bme688Seen)
        {
            entry["bme688"] = info.bme688Responding ? "present" : "not_responding";
            if (info.bme688Id != 0U)
            {
                char id[9];
                snprintf(id, sizeof(id), "%08lx", static_cast<unsigned long>(info.bme688Id));
                entry["bme688Id"] = id; // copied by ArduinoJson (non-const char array)
            }
        }
        if (info.opt3004Seen)
            entry["opt3004"] = info.opt3004Responding ? "present" : "not_responding";
    }
    if (document.overflowed())
        return 0U;
    const size_t expected = measureJson(document);
    if (expected >= capacity)
        return 0U;
    return serializeJson(document, output, capacity);
}
#endif // !SENNSE_BOARD_GEN2
} // namespace Provenance
