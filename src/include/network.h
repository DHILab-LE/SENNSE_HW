#ifndef NETWORK_H
#define NETWORK_H

#include <Arduino.h>
#include <time.h>

#include "Data.h"

enum ConnectionType
{
    ETHERNET = 0,
    WIFI = 1,
    LORA = 2
};

/** @brief Ethernet has an IP address. */
extern bool eth_connected;
/** @brief ETH.begin() succeeded during the current power-up of the PHY. */
extern bool eth_bringup_init_ok;
/** @brief Transport used for the current or last transmission. */
extern ConnectionType current_connection;

/** @brief NTP server and local time offsets used for time synchronization. */
extern const char *ntpServer;
extern const long gmtOffset_sec;
extern const int daylightOffset_sec;

/** @brief Starts SNTP; after a boot that is not a deep-sleep wake-up the time is untrusted until synced. */
void beginTimeSync();
/** @brief True once SNTP has set the time since the last boot that was not a deep-sleep wake-up. */
bool isSystemTimeSynced();
/** @brief Starts an SNTP request; called as soon as Ethernet or Wi-Fi has an address. */
void requestTimeSync();
/** @brief Waits up to maxMs from the request for the answer, only if the time is untrusted or older than 6 h. */
void completeTimeSync(uint32_t maxMs);

/** @brief TimeSource of the system clock: none, NTP or LoRaWAN network time. */
uint8_t systemTimeSource();

/** @brief Sets the system clock from a LoRaWAN DeviceTimeAns (UTC). */
void setSystemTimeFromNetwork(time_t utcSeconds, uint32_t microseconds);

/**
 * @brief True when the LoRaWAN network time should be requested: no NTP
 *        clock in this power-up chain, or network time older than a day.
 */
bool networkTimeWanted();
void setupNetworkConnection();
bool startEthernetForTransmission(uint32_t timeoutMs);
/** @brief True when the last startEthernetForTransmission() saw the cable link up (even without an address). */
bool lastEthernetAttemptHadLink();
void stopEthernetAfterTransmission();
const char *getConnectionTypeString();
String getNetworkIP();
String getNetworkMAC();
bool connectToThingsBoard();
/** @brief Outcome of connectWiFiForTransmission(). */
enum class WiFiConnectResult
{
    Ready,           // Wi-Fi up and ThingsBoard connected
    NotAssociated,   // the station did not join the network (retrying may help)
    CloudUnreachable // Wi-Fi up, ThingsBoard refused or unreachable (re-associating does not help)
};
WiFiConnectResult connectWiFiForTransmission();
void disconnectWiFiForPowerSaving();

#endif // NETWORK_H
