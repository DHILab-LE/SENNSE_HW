# Serial provisioning protocol

Version 1. Implemented in `src/core/provisioning.cpp` (firmware 0.1.2 and later). Reference host: `tools/provision_serial.py`.

A host connected to the node's USB port can read the node's identity and write its complete configuration, without the setup portal and without opening the enclosure. The SENNSE platform uses it to program a node from the browser (Web Serial); the same exchange works from any serial terminal.

## Transport

- USB serial at 115200 baud, 8N1. Lines end with `\n`; a trailing `\r` is ignored.
- Opening the port resets the ESP32 through the DTR/RTS lines of the USB bridge. The node then listens for **2 seconds** after start-up, once its configuration is loaded and before any network activity. The window is open only after a power-on or reset, never after a deep-sleep wake-up.
- The node's console messages continue on the same line. Protocol replies always start with `SENNSE-PROV ` and occupy one line; the host ignores every other line.
- A request line can be up to 8192 bytes.

## Exchange

1. The host opens the port (the node restarts) and sends `SENNSE?` every 200 ms until it receives a `SENNSE-PROV HELLO` reply, for up to 10 seconds.
2. The node replies with its identity (no secrets):

   ```
   SENNSE-PROV HELLO {"protocol":1,"nodeId":"SENNSE-3710","mac":"A0:B1:C2:D3:37:10","board":"gen3","firmwareTitle":"SENNSE","firmwareVersion":"0.1.2","configured":true,"thingsBoardServer":"192.0.2.10","thingsBoardPort":1884}
   ```

   Each `SENNSE?` received in the window extends it by 2 seconds, up to 30 seconds after start-up, so that the host has time to show the identity and ask for confirmation.
3. The host sends the configuration on one line:

   ```
   SENNSE-CONFIG {"wifiSSID":"...","wifiAuthMode":"peap","wifiEapUsername":"...","wifiPassword":"...","thingsBoardServer":"192.0.2.10","thingsBoardPort":1884,"thingsBoardToken":"...","dataSendEvery":2,"clearQueue":true}
   ```

4. The node replies `SENNSE-PROV OK` and restarts with the new configuration, or replies `SENNSE-PROV ERROR <code> <message>` and keeps its previous configuration.

## Configuration object

The keys are those of `data/config.json` (see TECHNICAL_REFERENCE.md, section 8.1). A key that is absent takes its default value: the object replaces the whole configuration, it is not merged with the current one. `onboardingCompleted` is set by the node.

| Key | Type | Limit | Notes |
|---|---|---|---|
| `wifiSSID` | string | 31 bytes | Required unless LoRaWAN is configured |
| `wifiAuthMode` | string | `psk`, `peap`, `ttls` | Default `psk` |
| `wifiPassword` | string | 63 bytes | PSK passphrase or Enterprise account password |
| `wifiEapIdentity` | string | 64 bytes | Outer identity; empty = username |
| `wifiEapUsername` | string | 64 bytes | Enterprise only |
| `staticIP` | string | dotted IPv4 | `0.0.0.0` = DHCP |
| `thingsBoardServer` | string | 63 bytes | Required with Wi-Fi or Ethernet |
| `thingsBoardPort` | integer | 1-65535 | |
| `thingsBoardToken` | string | 31 bytes | Device access token |
| `maxMessageSize` | integer | 512-8192 | |
| `loraEnabled` | boolean | | |
| `loraDevEUI`, `loraAppEUI` | string | 16 hex characters | |
| `loraAppKey` | string | 32 hex characters | |
| `loraAppPort` | integer | 0-223 | |
| `connectionPriority` | boolean | | `true`: Ethernet, Wi-Fi, LoRaWAN |
| `externalSensorsEnabled`, `sdLogEnabled`, `sendChannelValues` | boolean | | |
| `dataSendEvery` | integer | 1-288 | Transmission every N acquisitions of 5 minutes |
| `wifiCaPem` | string | 4096 bytes | Optional CA certificate (PEM) for WPA2-Enterprise; an empty string removes it |
| `clearQueue` | boolean | | Discards the samples still queued (they belong to the previous device) |

A string longer than its limit is rejected, never truncated.

## Error codes

| Code | Meaning |
|---|---|
| `json` | The line is not a JSON object |
| `field` | A key has the wrong type or exceeds its limit (the message names the key) |
| `invalid` | The configuration is incomplete (no Wi-Fi or ThingsBoard settings, and no LoRaWAN settings) |
| `storage` | The configuration could not be written; the previous one is kept |

## Security

- The node never sends a password, a token, a LoRaWAN key or a certificate back to the host.
- Anyone with physical access to the USB port can reconfigure the node, as with the setup portal and its button.
- The platform should not store Enterprise account passwords: the user types the password at programming time and the browser sends it to the node directly.
