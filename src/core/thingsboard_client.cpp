#include "thingsboard_client.h"

#include "cloud_transport.h"
#include "ota.h"

// Created on the plain TCP client; CloudTransport::connect() switches it to
// the TLS client when MQTT over TLS is configured.
Arduino_MQTT_Client mqttClient(CloudTransport::plainClient());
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
