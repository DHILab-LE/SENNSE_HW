// Minimal ST7735 driver and status screen of the "2.5" board (SENNSE_BOARD_GEN25).
//
// Panel: 128x160 ST7735 "black tab" module on SPI (SCK GPIO18, MOSI GPIO23,
// CS GPIO5, DC/A0 GPIO22, RST GPIO12), RGB565. Only what the status screen
// needs: initialization, filled rectangles and a 5x7 font scaled by integers.
#if defined(SENNSE_BOARD_GEN25)

#include "display_st7735.h"

#include <Arduino.h>
#include <SPI.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "network.h"
#include "pins.h"

namespace Display
{
namespace
{
constexpr int16_t WIDTH = 128;
constexpr int16_t HEIGHT = 160;
constexpr uint32_t SPI_HZ = 16000000U;

// RGB565 colours.
constexpr uint16_t BLACK = 0x0000U;
constexpr uint16_t WHITE = 0xFFFFU;
constexpr uint16_t GREY = 0x8410U;
constexpr uint16_t DARK_GREY = 0x4208U;
constexpr uint16_t RED = 0xF800U;
constexpr uint16_t GREEN = 0x07E0U;
constexpr uint16_t AMBER = 0xFD20U;
constexpr uint16_t CYAN = 0x07FFU;

// Screen layout (y coordinates).
constexpr int16_t Y_TITLE = 4;
constexpr int16_t Y_NODE = 24;
constexpr int16_t Y_TEMP_LABEL = 40;
constexpr int16_t Y_TEMP_VALUE = 50;
constexpr int16_t Y_HUM_LABEL = 80;
constexpr int16_t Y_HUM_VALUE = 90;
constexpr int16_t Y_STATUS = 122;
constexpr int16_t Y_STATUS2 = 134;
constexpr int16_t Y_FOOTER = 150;

// 5x7 font, ASCII 0x20-0x7E, then a degree sign at 0x7F. Five columns per
// glyph, least significant bit at the top.
const uint8_t FONT[][5] PROGMEM = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x5F, 0x00, 0x00}, {0x00, 0x07, 0x00, 0x07, 0x00},
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, {0x24, 0x2A, 0x7F, 0x2A, 0x12}, {0x23, 0x13, 0x08, 0x64, 0x62},
    {0x36, 0x49, 0x56, 0x20, 0x50}, {0x00, 0x05, 0x03, 0x00, 0x00}, {0x00, 0x1C, 0x22, 0x41, 0x00},
    {0x00, 0x41, 0x22, 0x1C, 0x00}, {0x2A, 0x1C, 0x7F, 0x1C, 0x2A}, {0x08, 0x08, 0x3E, 0x08, 0x08},
    {0x00, 0x50, 0x30, 0x00, 0x00}, {0x08, 0x08, 0x08, 0x08, 0x08}, {0x00, 0x60, 0x60, 0x00, 0x00},
    {0x20, 0x10, 0x08, 0x04, 0x02}, {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E}, {0x00, 0x36, 0x36, 0x00, 0x00},
    {0x00, 0x56, 0x36, 0x00, 0x00}, {0x08, 0x14, 0x22, 0x41, 0x00}, {0x14, 0x14, 0x14, 0x14, 0x14},
    {0x00, 0x41, 0x22, 0x14, 0x08}, {0x02, 0x01, 0x51, 0x09, 0x06}, {0x32, 0x49, 0x79, 0x41, 0x3E},
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, {0x3E, 0x41, 0x41, 0x41, 0x22},
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F}, {0x00, 0x41, 0x7F, 0x41, 0x00},
    {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E},
    {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x26, 0x49, 0x49, 0x49, 0x32}, {0x01, 0x01, 0x7F, 0x01, 0x01}, {0x3F, 0x40, 0x40, 0x40, 0x3F},
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43}, {0x00, 0x7F, 0x41, 0x41, 0x00},
    {0x02, 0x04, 0x08, 0x10, 0x20}, {0x00, 0x41, 0x41, 0x7F, 0x00}, {0x04, 0x02, 0x01, 0x02, 0x04},
    {0x40, 0x40, 0x40, 0x40, 0x40}, {0x00, 0x01, 0x02, 0x04, 0x00}, {0x20, 0x54, 0x54, 0x54, 0x78},
    {0x7F, 0x48, 0x44, 0x44, 0x38}, {0x38, 0x44, 0x44, 0x44, 0x20}, {0x38, 0x44, 0x44, 0x48, 0x7F},
    {0x38, 0x54, 0x54, 0x54, 0x18}, {0x08, 0x7E, 0x09, 0x01, 0x02}, {0x0C, 0x52, 0x52, 0x52, 0x3E},
    {0x7F, 0x08, 0x04, 0x04, 0x78}, {0x00, 0x44, 0x7D, 0x40, 0x00}, {0x20, 0x40, 0x44, 0x3D, 0x00},
    {0x7F, 0x10, 0x28, 0x44, 0x00}, {0x00, 0x41, 0x7F, 0x40, 0x00}, {0x7C, 0x04, 0x18, 0x04, 0x78},
    {0x7C, 0x08, 0x04, 0x04, 0x78}, {0x38, 0x44, 0x44, 0x44, 0x38}, {0x7C, 0x14, 0x14, 0x14, 0x08},
    {0x08, 0x14, 0x14, 0x18, 0x7C}, {0x7C, 0x08, 0x04, 0x04, 0x08}, {0x48, 0x54, 0x54, 0x54, 0x20},
    {0x04, 0x3F, 0x44, 0x40, 0x20}, {0x3C, 0x40, 0x40, 0x20, 0x7C}, {0x1C, 0x20, 0x40, 0x20, 0x1C},
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, {0x44, 0x28, 0x10, 0x28, 0x44}, {0x0C, 0x50, 0x50, 0x50, 0x3C},
    {0x44, 0x64, 0x54, 0x4C, 0x44}, {0x00, 0x08, 0x36, 0x41, 0x00}, {0x00, 0x00, 0x7F, 0x00, 0x00},
    {0x00, 0x41, 0x36, 0x08, 0x00}, {0x08, 0x04, 0x08, 0x10, 0x08}, {0x00, 0x06, 0x09, 0x09, 0x06},
};
constexpr char DEGREE = 0x7F;

// The panel was initialized since the last power-on or reset; it keeps its
// image and configuration through deep sleep.
RTC_DATA_ATTR bool panelReady = false;
bool spiReady = false;
SPIClass panelSpi(VSPI);

const gpio_num_t HELD_PINS[] = {static_cast<gpio_num_t>(PIN_TFT_CS), static_cast<gpio_num_t>(PIN_TFT_DC),
                                static_cast<gpio_num_t>(PIN_TFT_RST), static_cast<gpio_num_t>(PIN_TFT_SCK),
                                static_cast<gpio_num_t>(PIN_TFT_MOSI)};

void command(uint8_t value)
{
    digitalWrite(PIN_TFT_DC, LOW);
    digitalWrite(PIN_TFT_CS, LOW);
    panelSpi.transfer(value);
    digitalWrite(PIN_TFT_CS, HIGH);
}

void data(const uint8_t *bytes, size_t length)
{
    digitalWrite(PIN_TFT_DC, HIGH);
    digitalWrite(PIN_TFT_CS, LOW);
    for (size_t i = 0U; i < length; ++i)
        panelSpi.transfer(bytes[i]);
    digitalWrite(PIN_TFT_CS, HIGH);
}

void commandData(uint8_t value, std::initializer_list<uint8_t> bytes)
{
    command(value);
    if (bytes.size() > 0U)
        data(bytes.begin(), bytes.size());
}

void window(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
    commandData(0x2A, {0x00, static_cast<uint8_t>(x0), 0x00, static_cast<uint8_t>(x1)}); // CASET
    commandData(0x2B, {0x00, static_cast<uint8_t>(y0), 0x00, static_cast<uint8_t>(y1)}); // RASET
    command(0x2C);                                                                         // RAMWR
}

void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t colour)
{
    if (x >= WIDTH || y >= HEIGHT || w <= 0 || h <= 0)
        return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > WIDTH) w = WIDTH - x;
    if (y + h > HEIGHT) h = HEIGHT - y;
    window(x, y, x + w - 1, y + h - 1);
    digitalWrite(PIN_TFT_DC, HIGH);
    digitalWrite(PIN_TFT_CS, LOW);
    const uint8_t hi = static_cast<uint8_t>(colour >> 8);
    const uint8_t lo = static_cast<uint8_t>(colour & 0xFFU);
    for (int32_t n = static_cast<int32_t>(w) * h; n > 0; --n)
    {
        panelSpi.transfer(hi);
        panelSpi.transfer(lo);
    }
    digitalWrite(PIN_TFT_CS, HIGH);
}

/// Draws @p text with its background, @p scale pixels per font dot.
int16_t text(int16_t x, int16_t y, const char *text, uint16_t colour, uint16_t background, uint8_t scale)
{
    for (const char *c = text; *c != '\0'; ++c)
    {
        uint8_t code = static_cast<uint8_t>(*c);
        if (code < 0x20U || code > 0x7FU)
            code = '?';
        const uint8_t *glyph = FONT[code - 0x20U];
        // Glyph and one column of spacing, drawn as one window per dot row
        // would be slower; dots are filled as scale x scale squares.
        fillRect(x, y, 6 * scale, 8 * scale, background);
        for (uint8_t column = 0U; column < 5U; ++column)
        {
            const uint8_t bits = pgm_read_byte(&glyph[column]);
            for (uint8_t row = 0U; row < 7U; ++row)
                if (bits & (1U << row))
                    fillRect(x + column * scale, y + row * scale, scale, scale, colour);
        }
        x += 6 * scale;
    }
    return x;
}

int16_t textWidth(const char *value, uint8_t scale)
{
    return static_cast<int16_t>(strlen(value) * 6U * scale);
}

void centred(int16_t y, const char *value, uint16_t colour, uint8_t scale)
{
    fillRect(0, y, WIDTH, 8 * scale, BLACK);
    text(static_cast<int16_t>((WIDTH - textWidth(value, scale)) / 2), y, value, colour, BLACK, scale);
}

void line(int16_t y, const char *value, uint16_t colour)
{
    fillRect(0, y, WIDTH, 8, BLACK);
    text(2, y, value, colour, BLACK, 1);
}

void releaseHold()
{
    for (gpio_num_t pin : HELD_PINS)
        gpio_hold_dis(pin);
    gpio_deep_sleep_hold_dis();
}

void initPanel()
{
    // Hardware reset. GPIO12 is a strapping pin: it only goes high here,
    // long after the boot ROM has sampled it.
    digitalWrite(PIN_TFT_RST, HIGH);
    delay(5);
    digitalWrite(PIN_TFT_RST, LOW);
    delay(20);
    digitalWrite(PIN_TFT_RST, HIGH);
    delay(150);

    command(0x01); // SWRESET
    delay(150);
    command(0x11); // SLPOUT
    delay(255);
    commandData(0xB1, {0x01, 0x2C, 0x2D});                   // FRMCTR1
    commandData(0xB2, {0x01, 0x2C, 0x2D});                   // FRMCTR2
    commandData(0xB3, {0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D}); // FRMCTR3
    commandData(0xB4, {0x07});                               // INVCTR
    commandData(0xC0, {0xA2, 0x02, 0x84});                   // PWCTR1
    commandData(0xC1, {0xC5});                               // PWCTR2
    commandData(0xC2, {0x0A, 0x00});                         // PWCTR3
    commandData(0xC3, {0x8A, 0x2A});                         // PWCTR4
    commandData(0xC4, {0x8A, 0xEE});                         // PWCTR5
    commandData(0xC5, {0x0E});                               // VMCTR1
    command(0x20);                                           // INVOFF
    commandData(0x36, {0xC0});                               // MADCTL: portrait, RGB ("black tab")
    commandData(0x3A, {0x05});                               // COLMOD: 16-bit colour
    commandData(0xE0, {0x02, 0x1C, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2D, 0x29, 0x25, 0x2B, 0x39, 0x00, 0x01,
                       0x03, 0x10}); // GMCTRP1
    commandData(0xE1, {0x03, 0x1D, 0x07, 0x06, 0x2E, 0x2C, 0x29, 0x2D, 0x2E, 0x2E, 0x37, 0x3F, 0x00, 0x00,
                       0x02, 0x10}); // GMCTRN1
    command(0x13);                   // NORON
    delay(10);
    command(0x29); // DISPON
    delay(100);
}

void drawFrame()
{
    fillRect(0, 0, WIDTH, HEIGHT, BLACK);
    centred(Y_TITLE, "SENNSE", WHITE, 2);
    fillRect(0, 21, WIDTH, 1, DARK_GREY);
    centred(Y_NODE, nodeIdentifier(), GREY, 1);
    text(2, Y_TEMP_LABEL, "Temperature", RED, BLACK, 1);
    text(2, Y_HUM_LABEL, "Relative humidity", GREEN, BLACK, 1);
    fillRect(0, 118, WIDTH, 1, DARK_GREY);
    char footer[32];
    snprintf(footer, sizeof(footer), "fw %s", deviceConfig.firmwareVersion);
    line(Y_FOOTER, footer, DARK_GREY);
}

bool clockText(char *output, size_t capacity)
{
    if (!isSystemTimeSynced())
        return false;
    const time_t now = time(nullptr);
    struct tm local{};
    if (now <= 0 || localtime_r(&now, &local) == nullptr)
        return false;
    return strftime(output, capacity, "%d/%m %H:%M", &local) > 0U;
}
} // namespace

bool begin()
{
    releaseHold();
    pinMode(PIN_TFT_CS, OUTPUT);
    pinMode(PIN_TFT_DC, OUTPUT);
    pinMode(PIN_TFT_RST, OUTPUT);
    digitalWrite(PIN_TFT_CS, HIGH);
    digitalWrite(PIN_TFT_RST, HIGH);
    panelSpi.begin(PIN_TFT_SCK, -1, PIN_TFT_MOSI, -1);
    panelSpi.beginTransaction(SPISettings(SPI_HZ, MSBFIRST, SPI_MODE0));
    spiReady = true;
    const bool wake = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER ||
                      esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0;
    if (!wake || !panelReady)
    {
        initPanel();
        drawFrame();
        line(Y_STATUS, "Starting...", GREY);
        panelReady = true;
    }
    return true;
}

void showSetup(const char *accessPoint)
{
    if (!spiReady)
        return;
    line(Y_STATUS, "Setup: Wi-Fi network", CYAN);
    line(Y_STATUS2, accessPoint, CYAN);
}

void showSample(const Data &sample)
{
    if (!spiReady)
        return;
    char value[16];
    if (sample.environmentalValid && isfinite(sample.temperature))
        snprintf(value, sizeof(value), "%.1f%cC", static_cast<double>(sample.temperature), DEGREE);
    else
        snprintf(value, sizeof(value), "--");
    centred(Y_TEMP_VALUE, value, RED, 3);
    if (sample.environmentalValid && isfinite(sample.humidity))
        snprintf(value, sizeof(value), "%.1f%%", static_cast<double>(sample.humidity));
    else
        snprintf(value, sizeof(value), "--");
    centred(Y_HUM_VALUE, value, GREEN, 3);
}

void showTransmission(bool attempted, bool delivered, size_t pending)
{
    if (!spiReady)
        return;
    char when[20];
    char status[32];
    if (!attempted)
        snprintf(status, sizeof(status), "Queued: %u", static_cast<unsigned>(pending));
    else if (delivered)
        snprintf(status, sizeof(status), "Sent (%s)", getConnectionTypeString());
    else
        snprintf(status, sizeof(status), "Not sent, queued: %u", static_cast<unsigned>(pending));
    line(Y_STATUS, status, !attempted ? GREY : (delivered ? GREEN : AMBER));
    if (clockText(when, sizeof(when)))
    {
        char stamp[32];
        snprintf(stamp, sizeof(stamp), "Updated %s", when);
        line(Y_STATUS2, stamp, GREY);
    }
    else
    {
        line(Y_STATUS2, "Clock not set", GREY);
    }
}

void holdForSleep()
{
    if (!spiReady)
        return;
    panelSpi.endTransaction();
    digitalWrite(PIN_TFT_CS, HIGH);
    // Keep CS high and RST high (no reset), and the other lines at their
    // level: the panel keeps showing its image while the ESP32 sleeps.
    for (gpio_num_t pin : HELD_PINS)
        gpio_hold_en(pin);
    gpio_deep_sleep_hold_en();
}
} // namespace Display

#endif // SENNSE_BOARD_GEN25
