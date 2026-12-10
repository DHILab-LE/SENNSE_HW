#ifndef DISPLAY_ST7735_H
#define DISPLAY_ST7735_H

#include <stddef.h>
#include <stdint.h>

#include <Data.h>

/**
 * @file display_st7735.h
 * @brief Status screen of the "2.5" board (build flag SENNSE_BOARD_GEN25).
 *
 * 128x160 ST7735 TFT ("black tab" panel) on SPI, driven by a minimal driver
 * with a 5x7 font: no graphics library. The panel keeps its image while the
 * ESP32 is in deep sleep: its control pins are held, so the screen shows the
 * last measurement between two acquisitions.
 */
namespace Display
{
/**
 * @brief Starts the SPI bus and, after a power-on or reset, initializes the
 *        panel and draws the frame. After a deep-sleep wake-up the panel is
 *        left as it is.
 */
bool begin();

/** @brief Setup portal active: shows the access point name. */
void showSetup(const char *accessPoint);

/** @brief Measured values of one acquisition (as measured, not smoothed). */
void showSample(const Data &sample);

/**
 * @brief Outcome of the cycle: whether a transmission was due, whether it
 *        succeeded, and the samples still queued.
 */
void showTransmission(bool attempted, bool delivered, size_t pending);

/** @brief Holds the control pins so that the panel keeps its image in deep sleep. */
void holdForSleep();
} // namespace Display

#endif // DISPLAY_ST7735_H
