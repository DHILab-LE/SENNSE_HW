#include "sd_card.h"

#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <SPI.h>
#include <string.h>

#include "pins.h"
#include "board_power.h"
#include "logging.h"

namespace
{
bool isSDCardMounted = false;
static SPIClass &sdSPI = SPI;
static int8_t lastReportedSdStatus = -1;

// Hardware constraint (mainboard, LoRa/SD section): MD2 (SX1276) sits directly on SPI_MISO/MOSI/SCK
// and SPI_CS_LORA, while the SD is isolated by U12 (TXU0304). When EN_LORA is
// LOW, U10 (TPS22918, QOD tied to VOUT via R55=0R) holds VCC_LORA at GND
// through ~25 ohm, and the radio's I/O ESD diodes clamp every SPI line near
// 1 V, so the SD can never be initialized. Keep VCC_LORA ON for the whole SD
// session (radio deselected, NSS HIGH) and restore it afterwards.
static bool sdForcedLoraRail = false;

bool acquireLoraRailForSd()
{
    if (BoardPower::isEnabled(BoardPower::Domain::LORA))
        return true; // Already on (LoRa session or previous owner): leave it alone.
    if (!BoardPower::set(BoardPower::Domain::LORA, true))
    {
        Serial.println("[SD] VCC_LORA enable failed; SPI bus would stay clamped");
        return false;
    }
    sdForcedLoraRail = true;
    delay(15); // SX1276 POR (~10 ms) before toggling the shared bus
    SENNSE_DEBUG_PRINTLN("[SD] VCC_LORA forced ON for SD session (bus de-clamp)");
    return true;
}

void releaseLoraRailForSd()
{
    if (!sdForcedLoraRail)
        return;
    BoardPower::set(BoardPower::Domain::LORA, false);
    sdForcedLoraRail = false;
    SENNSE_DEBUG_PRINTLN("[SD] VCC_LORA restored OFF");
}

void reportSdStatus(bool available)
{
    const int8_t status = available ? 1 : 0;
    if (status == lastReportedSdStatus)
        return;
    lastReportedSdStatus = status;
    Serial.printf("[STORAGE] SD card: %s\n", available ? "available" : "not present");
}

} // namespace

bool sdIsMounted()
{
    return isSDCardMounted;
}

void sdCardSetup()
{
    sdInitOnDemand();
    if (isSDCardMounted)
        sdDeinit();
}

bool sdInitOnDemand()
{
    if (isSDCardMounted)
        return true; // Already mounted

    if (!acquireLoraRailForSd())
    {
        reportSdStatus(false);
        return false;
    }

    if (!BoardPower::set(BoardPower::Domain::SD, true))
    {
        SENNSE_DEBUG_PRINTLN("[SD] power enable failed");
        reportSdStatus(false);
        releaseLoraRailForSd();
        return false;
    }
    delay(10);

    // Deassert both CS lines before accessing the shared SPI bus (LoRa CS = GPIO4, SD CS = GPIO12)
    pinMode(PIN_LORA_CS, OUTPUT);
    digitalWrite(PIN_LORA_CS, HIGH);
    pinMode(PIN_SD_CS, OUTPUT);
    digitalWrite(PIN_SD_CS, HIGH);

    // Begin shared SPI for SD (safe to call multiple times)
    sdSPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
    delay(5);

    SENNSE_DEBUG_PRINT("[SD] Mounting... ");
    // Use a conservative SPI frequency (400 kHz) for SD init phase per spec
    if (!SD.begin(PIN_SD_CS, sdSPI, 400000))
    {
        SENNSE_DEBUG_PRINTLN("failed");
        reportSdStatus(false);
        isSDCardMounted = false;
        BoardPower::set(BoardPower::Domain::SD, false);
        releaseLoraRailForSd();
        return false;
    }

    uint8_t cardType = SD.cardType();
    if (cardType == CARD_NONE)
    {
        SENNSE_DEBUG_PRINTLN("no card");
        reportSdStatus(false);
        isSDCardMounted = false;
        SD.end();
        BoardPower::set(BoardPower::Domain::SD, false);
        releaseLoraRailForSd();
        return false;
    }

    isSDCardMounted = true;
    SENNSE_DEBUG_PRINTLN("mounted");
    reportSdStatus(true);

    return true;
}

void sdDeinit()
{
    if (isSDCardMounted)
        SD.end();
    isSDCardMounted = false;
    BoardPower::set(BoardPower::Domain::SD, false);
    // Power the SD rail down first, then release VCC_LORA if we turned it on.
    releaseLoraRailForSd();
    SENNSE_DEBUG_PRINTLN("[SD] Unmounted and powered off");
}

bool sdReadUsage(uint64_t &totalBytes, uint64_t &usedBytes)
{
    totalBytes = 0U;
    usedBytes = 0U;
    if (!isSDCardMounted)
        return false;
    totalBytes = SD.totalBytes();
    usedBytes = SD.usedBytes();
    return totalBytes > 0U && usedBytes <= totalBytes;
}

bool sdEnsureDirectory(const char *path)
{
    if (!isSDCardMounted || path == nullptr)
        return false;
    if (SD.exists(path))
        return true;
    return SD.mkdir(path);
}

bool sdAppendLine(const char *path, const char *header, const char *line)
{
    if (!isSDCardMounted || path == nullptr || line == nullptr)
        return false;

    File file = SD.open(path, FILE_APPEND);
    if (!file)
    {
        Serial.printf("[SD][ERROR] Cannot open %s\n", path);
        return false;
    }

    bool ok = true;
    // A new (empty) file starts with its column header.
    if (header != nullptr && file.size() == 0U)
    {
        const size_t headerLength = strlen(header);
        ok = file.write(reinterpret_cast<const uint8_t *>(header), headerLength) == headerLength;
    }
    const size_t lineLength = strlen(line);
    ok = ok && file.write(reinterpret_cast<const uint8_t *>(line), lineLength) == lineLength;
    file.close();

    if (!ok)
        Serial.printf("[SD][ERROR] Write to %s failed\n", path);
    return ok;
}
