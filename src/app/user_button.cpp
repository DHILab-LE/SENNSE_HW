#include "user_button.h"

#include <Arduino.h>
#include <OneButton.h>
#include <Preferences.h>
#include <SPIFFS.h>
#include "esp_sleep.h"
#include "nvs_flash.h"

#include "config.h"
#include "logging.h"
#include "onboarding.h"
#include "pins.h"
#include "led_controller.h"
#include "thingsboard_client.h"

namespace UserButton
{
namespace
{
constexpr uint32_t RESET_HOLD_TIME_MS = 5000U;
// Same debounce interval as the OneButton library default.
constexpr uint32_t WAKE_RELEASE_DEBOUNCE_MS = 50U;
constexpr uint32_t BUTTON_POLL_INTERVAL_MS = 5U;
constexpr uint32_t BUTTON_TASK_STACK_BYTES = 2048U;
// Higher than the Arduino loop task (priority 1), on the same core.
constexpr UBaseType_t BUTTON_TASK_PRIORITY = 3U;
constexpr BaseType_t BUTTON_TASK_CORE = 1;

OneButton button(PIN_RESET_BUTTON, true); // Active low.
TaskHandle_t buttonTask = nullptr;

// Wake-press monitor. The rising-edge ISR records release candidates; the
// button task decides between "released" and "held for the reset time".
volatile bool wakePressPending = false;
volatile uint32_t wakePressStartMs = 0;
volatile bool releaseCandidate = false;
volatile uint32_t releaseCandidateMs = 0;
volatile uint32_t releaseGeneration = 0;
portMUX_TYPE wakeMonitorMux = portMUX_INITIALIZER_UNLOCKED;

volatile bool factoryResetTriggered = false;
const char *factoryResetSource = "long press";

void performFactoryReset();

// LED feedback (status LED, priority over the power colour):
// white while the button is held, three red flashes when the reset starts.
constexpr uint32_t HOLD_LED_RELEASE_MS = 50U; // release must be stable this long
bool holdLedOn = false;
uint32_t releasedSinceMs = 0;

void serviceHoldLed()
{
    if (factoryResetTriggered)
        return;
    const bool pressed = digitalRead(PIN_RESET_BUTTON) == LOW;
    if (pressed)
    {
        releasedSinceMs = 0;
        if (!holdLedOn)
            holdLedOn = StatusLed::setOverride(StatusLed::Color::WHITE);
        return;
    }
    if (!holdLedOn)
        return;
    const uint32_t now = millis();
    if (releasedSinceMs == 0)
        releasedSinceMs = now == 0 ? 1 : now;
    else if (static_cast<uint32_t>(now - releasedSinceMs) >= HOLD_LED_RELEASE_MS)
    {
        StatusLed::clearOverride();
        holdLedOn = false;
    }
}

void flashResetConfirmed()
{
    for (uint8_t i = 0; i < 3; ++i)
    {
        StatusLed::setOverride(StatusLed::Color::RED_ONLY);
        delay(150);
        StatusLed::setOverride(StatusLed::Color::OFF);
        delay(150);
    }
    StatusLed::setOverride(StatusLed::Color::RED_ONLY); // stays red until the restart
}

void triggerFactoryReset()
{
    if (factoryResetTriggered)
        return;
    factoryResetTriggered = true;
    SENNSE_DEBUG_PRINTLN("[RESET] Factory reset threshold reached (5 s)");
    flashResetConfirmed();
    performFactoryReset();
}

void IRAM_ATTR wakeButtonReleasedIsr()
{
    const uint32_t edgeMs = millis();
    portENTER_CRITICAL_ISR(&wakeMonitorMux);
    releaseCandidateMs = edgeMs;
    releaseGeneration++;
    releaseCandidate = true;
    portEXIT_CRITICAL_ISR(&wakeMonitorMux);
}

void clearWakeMonitor()
{
    if (wakePressPending)
        detachInterrupt(digitalPinToInterrupt(PIN_RESET_BUTTON));

    portENTER_CRITICAL(&wakeMonitorMux);
    releaseCandidate = false;
    releaseCandidateMs = 0;
    releaseGeneration = 0;
    portEXIT_CRITICAL(&wakeMonitorMux);
    wakePressPending = false;
}

void serviceWakeHoldMonitor()
{
    if (!wakePressPending || factoryResetTriggered)
        return;

    bool hasCandidate;
    uint32_t candidateMs;
    uint32_t candidateGeneration;
    portENTER_CRITICAL(&wakeMonitorMux);
    hasCandidate = releaseCandidate;
    candidateMs = releaseCandidateMs;
    candidateGeneration = releaseGeneration;
    portEXIT_CRITICAL(&wakeMonitorMux);

    const uint32_t now = millis();
    const uint32_t elapsed = now - wakePressStartMs;
    const bool pinHigh = digitalRead(PIN_RESET_BUTTON) == HIGH;

    if (!pinHigh)
    {
        // Still pressed: a release candidate seen earlier was a bounce.
        if (hasCandidate)
        {
            portENTER_CRITICAL(&wakeMonitorMux);
            if (releaseGeneration == candidateGeneration)
                releaseCandidate = false;
            portEXIT_CRITICAL(&wakeMonitorMux);
        }

        if (elapsed >= RESET_HOLD_TIME_MS)
        {
            factoryResetSource = "button held from wake-up";
            clearWakeMonitor();
            triggerFactoryReset();
        }
        return;
    }

    // Use the snapshot only if no new edge arrived after it was taken.
    portENTER_CRITICAL(&wakeMonitorMux);
    const bool snapshotCurrent = releaseGeneration == candidateGeneration &&
                                 releaseCandidate == hasCandidate;
    portEXIT_CRITICAL(&wakeMonitorMux);
    if (!snapshotCurrent)
        return;

    const bool candidateDebounced = hasCandidate &&
                                    static_cast<uint32_t>(now - candidateMs) >= WAKE_RELEASE_DEBOUNCE_MS;
    const uint32_t stableAtFromWake = static_cast<uint32_t>(candidateMs - wakePressStartMs) +
                                      WAKE_RELEASE_DEBOUNCE_MS;
    // A release that is stable before the reset time cancels the reset. At or
    // after the reset time, the reset wins unless the release is already debounced.
    if (candidateDebounced && stableAtFromWake < RESET_HOLD_TIME_MS)
    {
        clearWakeMonitor();
        return;
    }

    if (elapsed >= RESET_HOLD_TIME_MS)
    {
        factoryResetSource = "button held from wake-up (release not debounced)";
        clearWakeMonitor();
        triggerFactoryReset();
    }
}

void buttonTaskBody(void *)
{
    for (;;)
    {
        serviceWakeHoldMonitor();
        button.tick();
        serviceHoldLed();
        vTaskDelay(pdMS_TO_TICKS(BUTTON_POLL_INTERVAL_MS));
    }
}

void performFactoryReset()
{
    Serial.printf("[RESET][FACTORY] ENTRY | requested by: %s | onboardingActive=%s\n",
                  factoryResetSource, onboardingIsActive() ? "YES" : "NO");

    if (tb && tb->connected())
        tb->disconnect();
    if (onboardingIsActive())
        stopOnboarding();

    SENNSE_DEBUG_PRINTLN("[RESET] Clearing device configuration");
    Preferences prefs;
    prefs.begin(CONFIG_NAMESPACE, false);
    prefs.clear();
    prefs.end();

    if (SPIFFS.exists(SPIFFS_CONFIG_FILE))
        SPIFFS.remove(SPIFFS_CONFIG_FILE);
    if (SPIFFS.exists(SPIFFS_WIFI_CA_FILE))
        SPIFFS.remove(SPIFFS_WIFI_CA_FILE);
    if (SPIFFS.exists(SPIFFS_MQTT_CA_FILE))
        SPIFFS.remove(SPIFFS_MQTT_CA_FILE);

    // Erase the whole NVS partition: buffered samples, BSEC states, record sequence.
    // (The configuration namespace was cleared above in case the erase fails.)
    SENNSE_DEBUG_PRINTLN("[RESET] Erasing NVS");
    nvs_flash_erase();
    nvs_flash_init();

    SENNSE_DEBUG_PRINTLN("[RESET] Factory reset complete; restarting");
    delay(2000);
    ESP.restart();
}
} // namespace

void armWakeHoldMonitor()
{
    if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0 &&
        digitalRead(PIN_RESET_BUTTON) == LOW)
    {
        wakePressStartMs = millis();
        wakePressPending = true;
        attachInterrupt(digitalPinToInterrupt(PIN_RESET_BUTTON), wakeButtonReleasedIsr, RISING);
    }
}

void cancelWakeHoldMonitor()
{
    clearWakeMonitor();
}

void waitForRelease()
{
    if (digitalRead(PIN_RESET_BUTTON) != LOW)
        return;
    SENNSE_DEBUG_PRINTLN("[BUTTON] Held; waiting for release before deep sleep");
    const uint32_t startMs = millis();
    while (static_cast<uint32_t>(millis() - startMs) < RESET_HOLD_TIME_MS + 2000U)
    {
        if (digitalRead(PIN_RESET_BUTTON) == HIGH)
        {
            delay(WAKE_RELEASE_DEBOUNCE_MS); // let the release settle
            if (digitalRead(PIN_RESET_BUTTON) == HIGH)
                return;
        }
        delay(10); // the button task runs and may trigger the reset
    }
    SENNSE_DEBUG_PRINTLN("[BUTTON] Still held after the wait; sleeping anyway");
}

bool begin()
{
    pinMode(PIN_RESET_BUTTON, INPUT); // External pull-up on the mainboard.
    button.attachLongPressStart(triggerFactoryReset);
    button.setPressMs(RESET_HOLD_TIME_MS);

    const BaseType_t created = xTaskCreatePinnedToCore(
        buttonTaskBody, "UserButton", BUTTON_TASK_STACK_BYTES, nullptr,
        BUTTON_TASK_PRIORITY, &buttonTask, BUTTON_TASK_CORE);
    if (created != pdPASS)
    {
        clearWakeMonitor();
        return false;
    }
    return true;
}
} // namespace UserButton
