#include "application.h"

#include <Arduino.h>
#include "esp_log.h"
#include "esp_sleep.h"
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
#include "sensors.h"
#include "serial_log.h"
#include "thingsboard_client.h"
#include "transmission.h"
#include "user_button.h"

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
    return deviceConfig.baseIntervalSeconds ? deviceConfig.baseIntervalSeconds
                                            : DEFAULT_CONFIG.baseIntervalSeconds;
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
    pinMode(PIN_EN_LAN, OUTPUT);
    digitalWrite(PIN_EN_LAN, LOW);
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
    const bool ready = loaded && deviceConfig.onboardingCompleted && isConfigValid();
    Serial.println("========================================");
    Serial.printf("SENNSE CNR | Firmware %s\n", deviceConfig.firmwareVersion);
    Serial.println("========================================");
    Serial.printf("[BOOT] Configuration: %s\n", ready ? "OK" : "FAILED");
    return ready;
}

void runOnboarding(void (*service)())
{
    SENNSE_DEBUG_PRINTLN("[ONBOARDING] Starting configuration access point");
    startOnboarding();

    // The onboarding web server restarts the device once a configuration is saved.
    while (onboardingIsActive())
    {
        handleWebServerLoop();
        if (service != nullptr)
            service();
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
    Serial.printf("[NETWORK] Priority: Ethernet -> %s -> %s\n",
                  deviceConfig.connectionPriority ? "Wi-Fi" : "LoRa",
                  deviceConfig.connectionPriority ? "LoRa" : "Wi-Fi");

    // One tick per wake, that is, per acquisition.
    cycleTick++;
    SENNSE_DEBUG_PRINTF("[SCHEDULE] cycle tick=%lu\n", static_cast<unsigned long>(cycleTick));

    if (!createThingsBoardClient(deviceConfig.maxMessageSize))
        Serial.println("[NETWORK] ERROR: telemetry client allocation failed");

    sensorsInitializationOk = true;
    sensorSetup();
    Serial.printf("[BOOT] Sensors: %s\n", sensorsInitializationOk ? "OK" : "FAILED");

    // The microSD card and the LoRa radio are powered on demand only.
    configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
    Serial.println("[BOOT] Initialization complete");
}

Data acquireSample()
{
    uint64_t timestampMs = 0;
    struct tm timeInfo{};
    time_t now = 0;
    bool timestampValid = getLocalTime(&timeInfo, TIME_READ_TIMEOUT_MS);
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
    return sample;
}

void processSample(const Data &sample)
{
    Data record = sample;
    printToSerial(record);

    // Every acquisition is kept on the microSD card, transmitted or not.
    SdLog::logRecord(record);

    if (!record.environmentalValid)
    {
        // An invalid sample is neither stored nor sent; samples already
        // buffered are still sent when the transmission interval is reached.
        Serial.println("[NETWORK] Environmental sample invalid; logged on the microSD card only");
        if (cycleTick >= transmissionEvery() && getBufferCount() > 0U)
        {
            Serial.println("[NETWORK] Sending previously buffered valid samples only");
            if (Transmission::sendWithFallback(record, true, false))
                cycleTick = 0;
            else
                Serial.println("[NETWORK] Prior buffered samples remain pending");
        }
        return;
    }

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
        return;
    }

    Serial.println("[NETWORK] Transmission interval reached; trying Ethernet first");
    if (!Transmission::sendWithFallback(record, sampleBuffered, true))
    {
        Serial.println("[NETWORK] All transmission methods failed; buffered samples remain pending");
        printBufferStatus();
    }
    cycleTick = 0;
}

void enterDeepSleep()
{
    // Persist the BSEC state of every initialized BME688 once per cycle.
    PHASE_BEGIN(BsecStateSave);
    saveBsecConfig();
    PHASE_END(BsecStateSave);

    PHASE_BEGIN(SleepPrepare);

    if (tb && tb->connected())
        tb->disconnect();
    pinMode(PIN_EN_LAN, OUTPUT);
    digitalWrite(PIN_EN_LAN, LOW);

    if (sdIsMounted())
        sdDeinit();

    while (!BoardSupport::prepareForDeepSleep())
    {
        Serial.println("[SYSTEM] Deep-sleep preparation failed; retrying without another sensor sample");
        delay(1000);
    }

    const uint32_t wakeIntervalSeconds = baseIntervalSeconds();
    esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(wakeIntervalSeconds) * 1000000ULL);
    esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(PIN_RESET_BUTTON), 0);
    PHASE_END(SleepPrepare);
    Serial.printf("[SYSTEM] Entering deep sleep | wake in %u s | USER button enabled\n",
                  static_cast<unsigned int>(wakeIntervalSeconds));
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

    if (!tb)
    {
        Serial.println("[NETWORK] ERROR: telemetry client unavailable");
        delay(1000);
        return;
    }

    processSample(acquireSample());
    SdLog::flushDeliveryEvents();
    enterDeepSleep();
}
} // namespace Application
