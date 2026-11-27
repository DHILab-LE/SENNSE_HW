#ifndef PINS_H
#define PINS_H

#include <stdint.h>

// SENNSE mainboard, schematic dated 2026-05-20.
// GPIO34, GPIO35, GPIO36 and GPIO39 are input-only on ESP32-WROOM-32E.
constexpr uint8_t PIN_CHARGER_INT = 39;
constexpr uint8_t PIN_ETH_INT = 36;
constexpr uint8_t PIN_BOOT = 0;
constexpr uint8_t PIN_EN_LAN = 2; // ESP32 strapping pin; drive HIGH to enable VCC_LAN after boot.

// Shared SPI bus: SD card and LoRa.
constexpr uint8_t PIN_LORA_CS = 4;
constexpr uint8_t PIN_LORA_RST = 5;
constexpr uint8_t PIN_SD_CS = 12;
constexpr uint8_t PIN_SD_MISO = 13;
constexpr uint8_t PIN_SD_SCK = 14;
constexpr uint8_t PIN_RESET_BUTTON = 15; // USR_BTN, active low
constexpr uint8_t PIN_SD_MOSI = 16;

// RMII LAN8720A, PHY address 0, external 50 MHz clock on GPIO17.
constexpr uint8_t PIN_ETH_CLK = 17;
constexpr uint8_t PIN_ETH_MDIO = 18;
constexpr uint8_t PIN_ETH_TXD0 = 19;
constexpr uint8_t PIN_ETH_TXEN = 21;
constexpr uint8_t PIN_ETH_TXD1 = 22;
constexpr uint8_t PIN_ETH_MDC = 23;
constexpr uint8_t PIN_ETH_RXD0 = 25;
constexpr uint8_t PIN_ETH_RXD1 = 26;
constexpr uint8_t PIN_ETH_CRS_DV = 27;

// Main I2C bus.
constexpr uint8_t PIN_I2C_SDA = 32;
constexpr uint8_t PIN_I2C_SCL = 33;

// LoRa interrupts.
constexpr uint8_t PIN_LORA_DIO1 = 34;
constexpr uint8_t PIN_LORA_DIO0 = 35;

#endif // PINS_H
