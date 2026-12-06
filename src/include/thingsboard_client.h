#ifndef THINGSBOARD_CLIENT_H
#define THINGSBOARD_CLIENT_H

#include <Arduino.h>
#include <Arduino_MQTT_Client.h>
#include <Attribute_Request.h>
#include <ThingsBoard.h>
#include <array>

/**
 * @file thingsboard_client.h
 * @brief Shared ThingsBoard MQTT client.
 *
 * One client instance is shared by Ethernet and Wi-Fi: the underlying TCP
 * client uses whichever interface currently holds the default route.
 */

/** @brief Maximum number of shared attributes requested in one response. */
constexpr size_t THINGSBOARD_MAX_SHARED_ATTRIBUTES = 18U; // 16 settings + fw_title, fw_version
/** @brief Response buffer size; covers the shared attributes plus metadata. */
constexpr size_t THINGSBOARD_MAX_RESPONSE = 18U;

using ThingsBoardClient = ThingsBoardSized<THINGSBOARD_MAX_RESPONSE>;
using SharedAttributeRequest = Attribute_Request<2U, THINGSBOARD_MAX_SHARED_ATTRIBUTES>;

extern Arduino_MQTT_Client mqttClient;
extern SharedAttributeRequest attrRequest;
/** @brief APIs registered with the client: OTA firmware update and shared-attribute requests. */
extern const std::array<IAPI_Implementation *, 2U> apis;
/** @brief Client instance; nullptr until createThingsBoardClient() succeeds. */
extern ThingsBoardClient *tb;

/**
 * @brief Allocates the client with the given MQTT buffer size.
 *
 * Safe to call once per boot; later calls keep the existing instance.
 */
bool createThingsBoardClient(uint32_t maxMessageSize);

#endif // THINGSBOARD_CLIENT_H
