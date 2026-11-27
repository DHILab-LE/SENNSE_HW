#ifndef NETWORK_H
#define NETWORK_H

#include <Arduino.h>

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

void setupNetworkConnection();
bool startEthernetForTransmission(uint32_t timeoutMs);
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
