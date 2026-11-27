#ifndef APPLICATION_H
#define APPLICATION_H

#include "Data.h"

/**
 * @file application.h
 * @brief SENNSE application: one acquisition cycle per wake from deep sleep.
 *
 * Every wake is a full restart. setup() brings up the board, loads the
 * configuration (or runs onboarding when none is stored) and starts the
 * services; loop() runs one cycle and ends in deep sleep:
 *
 *   acquire sample -> log to microSD -> buffer -> transmit when due -> deep sleep
 *
 * The individual steps are also exposed so that alternative firmware
 * images can reuse them.
 */
namespace Application
{
/** @brief Starts the serial console and reports the wake cause. */
void beginConsole();

/**
 * @brief Initializes I2C, the power expander and the board peripherals.
 * @return false when the board cannot be brought up.
 */
bool initializeBoard();

/** @brief Starts the USER button service (factory reset). */
void startUserButton();

/**
 * @brief Loads the stored configuration.
 * @return true when a complete configuration is available.
 */
bool loadConfiguration();

/**
 * @brief Runs the configuration access point until the user saves a
 *        configuration, then restarts the device.
 *
 * @param service Optional function called on every iteration of the
 *                onboarding loop.
 */
void runOnboarding(void (*service)() = nullptr);

/** @brief Allocates the cloud client, initializes the sensors and time synchronization. */
void startServices();

/** @brief Acquires all sensors and time-stamps the sample. */
Data acquireSample();

/** @brief Logs, buffers and, when the transmission interval is reached, sends @p sample. */
void processSample(const Data &sample);

/** @brief Saves the sensor state, powers every domain down and enters deep sleep. */
void enterDeepSleep();

/** @brief Complete startup sequence. */
void setup();

/** @brief One complete cycle, ending in deep sleep. */
void loop();
} // namespace Application

#endif // APPLICATION_H
