#include "application.h"

#include <Arduino.h>
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "time.h"

#include "board_support.h"
#include "config.h"
#include "data_buffer.h"
#include "logging.h"
#include "network.h"
#include "onboarding.h"
#include "pins.h"
#include "sd_card.h"
#include "sd_log.h"
#include "phase_timing.h"
#include "provisioning.h"
#include "provenance.h"
#include "sensors.h"
#include "serial_log.h"
#include "thingsboard_client.h"
#include "transmission.h"
#include "user_button.h"
#if defined(SENNSE_BOARD_GEN25)
#include "../gen2/display_st7735.h"
#endif

namespace Application
{
namespace
{
constexpr uint32_t SERIAL_BAUD = 115200U;
constexpr uint32_t TIME_READ_TIMEOUT_MS = 100U;

const char *wakeCauseName(esp_sleep_wakeup_cause_t cause)
{
    switch (cause)
    {
    case ESP_SLEEP_WAKEUP_EXT0: return "USER_BUTTON";
    case ESP_SLEEP_WAKEUP_TIMER: return "TIMER";
    case ESP_SLEEP_WAKEUP_UNDEFINED: return "POWER_ON_OR_RESET";
    default: return "OTHER";
    }
}

uint32_t transmissionEvery()
{
    return deviceConfig.dataSendEvery ? deviceConfig.dataSendEvery : 1U;
}

uint32_t baseIntervalSeconds()
{
    return SAMPLE_INTERVAL_SECONDS;
}

[[noreturn]] void halt()
{
    for (;;)
        delay(1000);
}
} // namespace

void beginConsole()
{
#ifndef SENNSE_DEBUG_LOGS
    // The SD driver reports a missing card as an error on every attempt;
    // the application reports the card state itself.
    esp_log_level_set("sd_diskio", ESP_LOG_NONE);
#endif
#if defined(SENNSE_PHASE_TIMING)
    // Timing builds initialize the console after the measured cycle.
#else
    // Room for one serial provisioning request (docs/specs/serial-provisioning.md).
    Serial.setRxBufferSize(8192);
    Serial.begin(SERIAL_BAUD);
#endif
    Serial.printf("[BOOT] Wake cause: %s\n", wakeCauseName(esp_sleep_get_wakeup_cause()));
    UserButton::armWakeHoldMonitor();
}

bool initializeBoard()
{
#ifdef SENNSE_DEBUG_LOGS
    const bool verbose = true;
#else
    const bool verbose = false;
#endif
    if (!BoardSupport::begin(verbose))
        return false;

    // The Ethernet PHY is powered only during a transmission attempt.
#if !defined(SENNSE_BOARD_GEN2)
    pinMode(PIN_EN_LAN, OUTPUT);
    digitalWrite(PIN_EN_LAN, LOW);
#endif
    return true;
}

void startUserButton()
{
    if (!UserButton::begin())
        Serial.println("[BOOT] Button monitor: FAILED");
}

bool loadConfiguration()
{
    if (!initSPIFFS())
        SENNSE_DEBUG_PRINTLN("[CONFIG] SPIFFS unavailable; using Preferences only");

    // SPIFFS first, then the Preferences copy.
    const bool loaded = loadConfig();
    // The sample interval is fixed by the BSEC2 ULP mode, whatever was stored.
    deviceConfig.baseIntervalSeconds = SAMPLE_INTERVAL_SECONDS;
    const bool ready = loaded && deviceConfig.onboardingCompleted && isConfigValid();
    Serial.println("========================================");
    Serial.printf("SENNSE CNR | %s | Firmware %s\n", nodeIdentifier(), deviceConfig.firmwareVersion);
    Serial.println("========================================");
    Serial.printf("[BOOT] Configuration: %s\n", ready ? "OK" : "FAILED");
    return ready;
}

// Unconfigured node nobody is setting up: stop the radio and wait for the
// USER button instead of draining the battery. The button wake-up restarts
// the setup portal (the configuration is still missing).
[[noreturn]] void sleepUntilButton()
{
    Serial.println("[ONBOARDING] No device connected for 15 minutes; sleeping until the USER button is pressed");
    stopOnboarding();
    UserButton::waitForRelease();
    while (!BoardSupport::prepareForDeepSleep())
    {
        Serial.println("[SYSTEM] Deep-sleep preparation failed; retrying");
        delay(1000);
    }
    esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(PIN_RESET_BUTTON), 0);
    esp_deep_sleep_start();
}

void runOnboarding(void (*service)())
{
    SENNSE_DEBUG_PRINTLN("[ONBOARDING] Starting configuration access point");
    startOnboarding();
#if defined(SENNSE_BOARD_GEN25)
    Display::showSetup(nodeIdentifier());
#endif

    // The onboarding web server restarts the device once a configuration is saved.
    while (onboardingIsActive())
    {
        handleWebServerLoop();
        if (service != nullptr)
            service();
#ifndef SENNSE_FORCE_ONBOARDING
        if (onboardingIdleTimedOut())
            sleepUntilButton();
#endif
        delay(10);
    }

#ifdef SENNSE_FORCE_ONBOARDING
    // Recovery image: stay available on the console instead of restarting.
    SENNSE_DEBUG_PRINTLN("[RECOVERY] Setup AP unavailable; device held without restarting");
    halt();
#else
    // Onboarding ended without a restart (for example, the access point could not start).
    ESP.restart();
#endif
}

void startServices()
{
    PHASE_SCOPE(ServicesInit);
#if defined(SENNSE_BOARD_GEN2)
    Serial.println("[NETWORK] Wi-Fi only");
#else
    Serial.printf("[NETWORK] Priority: Ethernet -> %s -> %s\n",
                  deviceConfig.connectionPriority ? "Wi-Fi" : "LoRa",
                  deviceConfig.connectionPriority ? "LoRa" : "Wi-Fi");
#endif

    // After power-on, reset, setup or OTA (not a deep-sleep wake-up) the first
    // cycle transmits right away, so a newly installed node shows its data
    // without waiting a whole transmission interval; then the interval applies.
    // This also clears a stale RTC counter, which survives a software restart.
    const esp_sleep_wakeup_cause_t wakeCause = esp_sleep_get_wakeup_cause();
    if (wakeCause != ESP_SLEEP_WAKEUP_TIMER && wakeCause != ESP_SLEEP_WAKEUP_EXT0)
    {
        cycleTick = transmissionEvery() - 1U;
        Serial.println("[SCHEDULE] First cycle after start-up: transmitting now");
    }

    // One tick per wake, that is, per acquisition.
    cycleTick++;
    SENNSE_DEBUG_PRINTF("[SCHEDULE] cycle tick=%lu\n", static_cast<unsigned long>(cycleTick));

    if (!createThingsBoardClient(deviceConfig.maxMessageSize))
        Serial.println("[NETWORK] ERROR: telemetry client allocation failed");

    sensorsInitializationOk = true;
    sensorSetup();
    Serial.printf("[BOOT] Sensors: %s\n", sensorsInitializationOk ? "OK" : "FAILED");

    // The microSD card and the LoRa radio are powered on demand only.
    beginTimeSync();
    Serial.println("[BOOT] Initialization complete");
}

Data acquireSample()
{
    uint64_t timestampMs = 0;
    struct tm timeInfo{};
    time_t now = 0;
    bool timestampValid = isSystemTimeSynced() && getLocalTime(&timeInfo, TIME_READ_TIMEOUT_MS);
    if (timestampValid)
    {
        time(&now);
        timestampValid = now > 0;
    }
    if (timestampValid)
        timestampMs = static_cast<uint64_t>(now) * 1000ULL;

    PHASE_BEGIN(SensorAcquisition);
    Data sample = sensorRead();
    PHASE_END(SensorAcquisition);
    sample.sequence = nextRecordSequence();
    sample.timestampMs = timestampMs;
    sample.timestampValid = timestampValid;
    sample.timeSource = timestampValid ? systemTimeSource() : TIME_SOURCE_NONE;
    sample.cfgHash = Provenance::configHash();
    return sample;
}

void processSample(const Data &sample)
{
    Data record = sample;
    printToSerial(record);
#if defined(SENNSE_BOARD_GEN25)
    Display::showSample(record);
#endif

    // Every acquisition is kept on the microSD card, transmitted or not.
    SdLog::logRecord(record);

    // Record v2: a sample without a valid environmental reading is queued
    // and sent like the others, with its environmental values omitted.
    // Battery, charger and microSD values are still valid, and the server
    // can tell a failed sensor from a node that is offline.
    if (!record.environmentalValid)
        Serial.println("[RECORD] Environmental values invalid; sample sent without them");

    PHASE_BEGIN(QueueWrite);
    const bool sampleBuffered = bufferCurrentReading(record);
    PHASE_END(QueueWrite);
    printBufferStatus();

    // A nonnegative profile transport transmits every cycle; -1 uses the
    // configured transmission interval.
    const bool transmissionDue = SENNSE_PROFILE_TRANSPORT < 0 ? cycleTick >= transmissionEvery()
                                                              : SENNSE_PROFILE_TRANSPORT > 0;
    if (!transmissionDue)
    {
        Serial.printf("[BUFFER] Pending samples: %u; transmission not due\n",
                      static_cast<unsigned int>(getBufferCount()));
#if defined(SENNSE_BOARD_GEN25)
        Display::showTransmission(false, false, getBufferCount());
#endif
        return;
    }

#if defined(SENNSE_BOARD_GEN2)
    Serial.println("[NETWORK] Transmission interval reached");
#else
    Serial.println("[NETWORK] Transmission interval reached; trying Ethernet first");
#endif
    const bool delivered = Transmission::sendWithFallback(record, sampleBuffered, true);
    if (!delivered)
    {
        Serial.println("[NETWORK] All transmission methods failed; buffered samples remain pending");
        printBufferStatus();
    }
#if defined(SENNSE_BOARD_GEN25)
    Display::showTransmission(true, delivered, getBufferCount());
#endif
    cycleTick = 0;
}

void enterDeepSleep()
{
    // Persist the BSEC state of every initialized BME688 once per cycle.
    PHASE_BEGIN(BsecStateSave);
    saveBsecConfig();
    PHASE_END(BsecStateSave);

    PHASE_BEGIN(SleepPrepare);
    // Before the power domains go off: the LED keeps showing the press.
    UserButton::waitForRelease();

    if (tb && tb->connected())
        tb->disconnect();
#if !defined(SENNSE_BOARD_GEN2)
    pinMode(PIN_EN_LAN, OUTPUT);
    digitalWrite(PIN_EN_LAN, LOW);
#endif

    if (sdIsMounted())
        sdDeinit();

    while (!BoardSupport::prepareForDeepSleep())
    {
        Serial.println("[SYSTEM] Deep-sleep preparation failed; retrying without another sensor sample");
        delay(1000);
    }

    // Wake-up to wake-up period = SAMPLE_INTERVAL_SECONDS (BSEC2 ULP timing):
    // the time already spent awake in this cycle is subtracted.
    const uint32_t wakeIntervalSeconds = baseIntervalSeconds();
    const uint64_t periodUs = static_cast<uint64_t>(wakeIntervalSeconds) * 1000000ULL;
    const uint64_t awakeUs = static_cast<uint64_t>(esp_timer_get_time());
    const uint64_t sleepUs = awakeUs + 1000000ULL < periodUs ? periodUs - awakeUs : 1000000ULL;
    esp_sleep_enable_timer_wakeup(sleepUs);
    esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(PIN_RESET_BUTTON), 0);
    PHASE_END(SleepPrepare);
    Serial.printf("[SYSTEM] Entering deep sleep | wake in %u s | USER button enabled\n",
                  static_cast<unsigned int>(sleepUs / 1000000ULL));
    PHASE_FINISH_CYCLE(wakeIntervalSeconds);
    esp_deep_sleep_start();
}

void setup()
{
    PHASE_BEGIN(Cycle);
    beginConsole();

    PHASE_BEGIN(BoardInit);
    const bool boardReady = initializeBoard();
    PHASE_END(BoardInit);
    if (!boardReady)
    {
        Serial.println("[BOOT] Board initialization: FAILED | I2C or power controller unavailable");
        UserButton::cancelWakeHoldMonitor();
        halt();
    }
    Serial.println("[BOOT] Board initialization: OK");

    startUserButton();

#ifdef SENNSE_FORCE_ONBOARDING
    // Recovery image: always open the configuration access point.
    loadConfiguration();
    runOnboarding();
#else
    PHASE_BEGIN(ConfigLoad);
    const bool configured = loadConfiguration();
    PHASE_END(ConfigLoad);
    // A host on the USB port can write the configuration now (start-up only).
    Provisioning::serviceAtBoot(configured);
    if (!configured)
        runOnboarding();
#endif

    startServices();
}

void loop()
{
    if (onboardingIsActive())
    {
        handleWebServerLoop();
        return;
    }

    if (!tb && !createThingsBoardClient(deviceConfig.maxMessageSize))
    {
        // Out of memory at start-up: do not spin awake on the battery. The next
        // wake-up boots again and retries the allocation.
        Serial.println("[NETWORK] ERROR: telemetry client unavailable; sleeping until the next cycle");
        enterDeepSleep();
    }

    processSample(acquireSample());
    SdLog::flushDeliveryEvents();
    enterDeepSleep();
}
} // namespace Application
