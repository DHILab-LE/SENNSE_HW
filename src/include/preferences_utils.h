#ifndef PREFERENCES_UTILS_H
#define PREFERENCES_UTILS_H

#include <Arduino.h>
#include <Preferences.h>
#include <nvs.h>
#include <esp_err.h>

// Opens a namespace read-only only when it exists, so that a namespace not yet
// created does not produce a framework error. Other NVS errors are still logged.
inline bool beginPreferencesReadOnlyIfPresent(Preferences &prefs, const char *name)
{
    nvs_handle_t handle;
    const esp_err_t err = nvs_open(name, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND)
        return false;
    if (err != ESP_OK)
    {
        Serial.printf("[NVS] Open namespace '%s' failed: %s\n", name, esp_err_to_name(err));
        return false;
    }

    nvs_close(handle);
    if (prefs.begin(name, true))
        return true;

    Serial.printf("[NVS] Preferences open failed for namespace '%s'\n", name);
    return false;
}

#endif // PREFERENCES_UTILS_H
