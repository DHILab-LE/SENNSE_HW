#ifndef CLOUD_TRANSPORT_H
#define CLOUD_TRANSPORT_H

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Client.h>

/**
 * @file cloud_transport.h
 * @brief MQTT transport to the platform: plain MQTT or MQTT over TLS (MQTTS).
 *
 * One TCP client per transport, both on lwIP, so they work on Wi-Fi and on
 * Ethernet alike. With TLS the server certificate is always verified: built-in
 * Let's Encrypt roots (ISRG Root X1 and X2) plus an optional custom CA from
 * SPIFFS (/mqtt_ca.pem). There is no insecure mode.
 *
 * The transport (TLS on/off, port, server) can also be changed remotely with
 * the shared attributes mqttTls, mqttPort and mqttServer. Such a change is a
 * trial: the previous settings are kept in NVS and restored automatically if
 * the node cannot connect with the new ones, so that a wrong value cannot
 * strand a node in the field.
 */
namespace CloudTransport
{
/** @brief The plain TCP client the MQTT client is created with. */
Client &plainClient();

/**
 * @brief Connects the shared ThingsBoard client with the configured transport.
 *
 * Replaces tb->connect(): selects the TCP client, verifies the server
 * certificate with TLS and handles a pending remote transport change
 * (confirmation or rollback).
 */
bool connect();

/** @brief False after a failure that another attempt in the same session cannot fix (certificate rejected). */
bool lastFailureRetryable();

/** @brief Logs the lowest free heap of the boot at the end of a TLS session. */
void noteSessionEnd();

/**
 * @brief Applies the mqttTls / mqttPort / mqttServer shared attributes.
 *
 * Starts a trial when they differ from the configuration. Returns true when
 * deviceConfig changed; the caller saves it.
 */
bool applyRemoteRequest(JsonObjectConst const &data);

/** @brief Forgets a pending trial and a rejected request (settings changed locally, e.g. from the portal). */
void resetRemoteState();

/** @brief Short status of the last remote transport change, for the device attributes ("" if none). */
const char *remoteStatus();

/** @brief Trusted CAs: "builtin" or "builtin+custom". */
const char *caSource();
} // namespace CloudTransport

#endif // CLOUD_TRANSPORT_H
