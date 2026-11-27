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
    tb = new ThingsBoardClient(mqttClient, maxMessageSize, maxMessageSize,
                               Default_Max_Stack_Size, apis);
    return tb != nullptr;
}
