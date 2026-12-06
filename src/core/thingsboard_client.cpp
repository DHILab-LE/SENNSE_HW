#include "thingsboard_client.h"

#include <WiFiClient.h>
#include "ota.h"

namespace
{
WiFiClient networkClient;
} // namespace

Arduino_MQTT_Client mqttClient(networkClient);
SharedAttributeRequest attrRequest;

const std::array<IAPI_Implementation *, 2U> apis = {
    otaGetThingsBoardApi(),
    &attrRequest};

ThingsBoardClient *tb = nullptr;

bool createThingsBoardClient(uint32_t maxMessageSize)
{
    if (tb != nullptr)
        return true;
    // A record v2 with per-channel values (about 1 KB with two channels) and
    // the v2 client attributes need more than the 1024-byte default.
    constexpr uint32_t MIN_MQTT_BUFFER = 1536U;
    const uint32_t bufferSize = maxMessageSize < MIN_MQTT_BUFFER ? MIN_MQTT_BUFFER : maxMessageSize;
    tb = new ThingsBoardClient(mqttClient, bufferSize, bufferSize,
                               Default_Max_Stack_Size, apis);
    return tb != nullptr;
}
