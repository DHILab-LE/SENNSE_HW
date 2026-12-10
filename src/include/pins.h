#ifndef PINS_H
#define PINS_H

#include <stdint.h>

#if defined(SENNSE_BOARD_GEN2)

// Second-generation SENNSE board: AZ-Delivery ESP32-WROOM-32 DevKit (38 pins)
// on a perfboard, Wi-Fi only. Pins measured on the board (December 2026).
constexpr uint8_t PIN_BOOT = 0;
constexpr uint8_t PIN_RESET_BUTTON = 0; // Lid button 1, wired in parallel with BOOT; active low.
constexpr uint8_t PIN_DHT22 = 14;
constexpr uint8_t PIN_LED_GREEN = 26;   // Lid LED, active high.
constexpr uint8_t PIN_LED_BLUE = 27;    // Lid LED, active high; red is the power indicator.
#if defined(SENNSE_BOARD_GEN25)
// "2.5" board: the second-generation board with a 128x160 ST7735 TFT and no
// I2C sensors. GPIO22 drives the TFT, so the I2C bus is not used.
constexpr uint8_t PIN_LED_AMBER = 25;   // Active high.
constexpr uint8_t PIN_TFT_SCK = 18;
constexpr uint8_t PIN_TFT_MOSI = 23;
constexpr uint8_t PIN_TFT_CS = 5;
constexpr uint8_t PIN_TFT_DC = 22;      // "A0" on the TFT module.
constexpr uint8_t PIN_TFT_RST = 12;     // ESP32 strapping pin (flash voltage): must not be high at reset.
#else
constexpr uint8_t PIN_I2C_SDA = 21;     // AHT2x 0x38, ENS160 0x53, BH1750 0x23.
constexpr uint8_t PIN_I2C_SCL = 22;
#endif

#else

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

#endif // SENNSE_BOARD_GEN2

#endif // PINS_H
