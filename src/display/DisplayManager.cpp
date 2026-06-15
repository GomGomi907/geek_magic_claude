// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * GeekMagic Open Firmware
 * Copyright (C) 2026 Times-Z
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <SPI.h>
#include <Logger.h>
#include <array>
#include <algorithm>
#include <Arduino.h>
#include <ctime>
#include <cstring>

#include "project_version.h"
#include "display/DisplayManager.h"
#include "config/ConfigManager.h"
#include "display/Gif.h"

static Gif* g_gif = nullptr;
enum class PendingGifAction : uint8_t { None = 0, Start, ShowStill, Stop };
static PendingGifAction g_pendingGifAction = PendingGifAction::None;
static constexpr size_t GIF_PATH_BUF_SIZE = 96;
static constexpr uint32_t GIF_ACTION_DEFER_MS = 250;
static char g_pendingGifPath[GIF_PATH_BUF_SIZE] = {0};
static uint32_t g_pendingGifTimeMs = 0;
static uint32_t g_pendingGifDueMs = 0;
static uint32_t g_activeGifStopAtMs = 0;
static int16_t g_pendingGifX = 0;
static int16_t g_pendingGifY = 0;

struct StartupScreenState {
    bool active = false;
    bool setupMode = false;
    bool lastClockSynced = false;
    time_t lastClockEpoch = static_cast<time_t>(-1);
    String lastClockText;
    String lastClockNote;
};

static StartupScreenState g_startupScreenState;

extern ConfigManager configManager;

static Arduino_HWSPI g_lcdBus = Arduino_HWSPI(LCD_DC_GPIO, -1, &SPI, true);
static Arduino_ST7789 g_lcd = Arduino_ST7789(&g_lcdBus, -1, 0, true, LCD_W, LCD_H);

static constexpr uint32_t LCD_HARDWARE_RESET_DELAY_MS = 120;
static constexpr uint32_t LCD_BEGIN_DELAY_MS = 10;
static constexpr uint16_t LCD_BACKLIGHT_PWM_RANGE = 1023;
static constexpr uint32_t LCD_BACKLIGHT_PWM_HZ = 1000;
static constexpr uint8_t LCD_BACKLIGHT_MIN_PERCENT = 0;
static constexpr uint8_t LCD_BACKLIGHT_MAX_PERCENT = 100;
static constexpr int16_t DISPLAY_PADDING = 10;
static constexpr int16_t DISPLAY_INFO_Y = 100;
static constexpr auto displayRgb565(uint8_t r, uint8_t g, uint8_t b) -> uint16_t {
    return static_cast<uint16_t>(((r & 0xF8U) << 8U) | ((g & 0xFCU) << 3U) | (b >> 3U));
}
static constexpr uint16_t LCD_DEEP_NAVY = 0x0842;
static constexpr uint16_t LCD_PANEL = 0x18C3;
static constexpr uint16_t LCD_CYAN = 0x4FDF;
static constexpr uint16_t LCD_MINT = 0x8FF1;
static constexpr uint16_t LCD_AMBER = 0xFD20;
static constexpr uint16_t LCD_CORAL = 0xF9C8;
static constexpr uint16_t LCD_BOOT_BG = displayRgb565(0x1A, 0x18, 0x18);
static constexpr uint16_t LCD_BOOT_PANEL = displayRgb565(0x24, 0x22, 0x20);
static constexpr uint16_t LCD_BOOT_PANEL_EDGE = displayRgb565(0x2D, 0x2A, 0x28);
static constexpr uint16_t LCD_BOOT_TERRACOTTA = displayRgb565(0xD9, 0x7A, 0x62);
static constexpr uint16_t LCD_BOOT_TAUPE = displayRgb565(0xA8, 0x9F, 0x91);
static constexpr uint16_t LCD_BOOT_TEXT = displayRgb565(0xF4, 0xF0, 0xEB);
static constexpr uint16_t LCD_BOOT_SUBTEXT = displayRgb565(0xD3, 0xCD, 0xC6);
static constexpr time_t DISPLAY_CLOCK_REASONABLE_EPOCH = 1600000000UL;

static constexpr int WRAP_MAX_CHARS = 128;
static constexpr int WRAP_MAX_LINE_SLOTS = 10;

static auto displayRecoveryModeEnabled() -> bool {
#ifdef GEEKMAGIC_HEADLESS_RECOVERY
    return true;
#else
    return false;
#endif
}

/**
 * @brief Push the current line buffer into the output lines array
 *
 * @param outLines The output lines array
 * @param lineBuf The current line buffer
 * @param lineLen The current line length
 * @param lineCount The current line count
 * @param maxLines The maximum number of lines allowed
 *
 * @return void
 */
static void wrapPushLine(std::array<std::array<char, WRAP_MAX_CHARS>, WRAP_MAX_LINE_SLOTS>& outLines,
                         std::array<char, WRAP_MAX_CHARS>& lineBuf, int& lineLen, int& lineCount, int maxLines) {
    if (lineCount >= maxLines) {
        return;
    }

    lineBuf[lineLen] = '\0';
    strncpy(outLines[lineCount].data(), lineBuf.data(), WRAP_MAX_CHARS - 1);
    outLines[lineCount][WRAP_MAX_CHARS - 1] = '\0';
    ++lineCount;

    lineLen = 0;
    lineBuf[0] = '\0';
}

/**
 * @brief Append a word to the current line buffer, wrapping if necessary
 *
 * @param outLines The output lines array
 * @param lineBuf The current line buffer
 * @param lineLen The current line length
 * @param wordBuf The word buffer to append
 * @param wordLen The word length
 * @param maxCharsPerLine The maximum characters per line
 * @param lineCount The current line count
 * @param maxLines The maximum number of lines allowed
 *
 * @return void
 */
static void wrapAppendWord(std::array<std::array<char, WRAP_MAX_CHARS>, WRAP_MAX_LINE_SLOTS>& outLines,
                           std::array<char, WRAP_MAX_CHARS>& lineBuf, int& lineLen,
                           std::array<char, WRAP_MAX_CHARS>& wordBuf, int& wordLen, int maxCharsPerLine, int& lineCount,
                           int maxLines) {
    if (wordLen == 0) {
        return;
    }

    if (wordLen > maxCharsPerLine) {
        if (lineLen != 0) {
            wrapPushLine(outLines, lineBuf, lineLen, lineCount, maxLines);
            if (lineCount >= maxLines) {
                wordLen = 0;

                return;
            }
        }
        int copyLen = (wordLen > maxCharsPerLine) ? maxCharsPerLine : wordLen;
        memcpy(lineBuf.data(), wordBuf.data(), static_cast<size_t>(copyLen));
        lineLen = copyLen;
        wordLen = 0;
        wordBuf[0] = '\0';

        return;
    }
    if (lineLen == 0) {
        memcpy(lineBuf.data(), wordBuf.data(), static_cast<size_t>(wordLen));
        lineLen = wordLen;
        wordLen = 0;
        wordBuf[0] = '\0';

        return;
    }
    if ((lineLen + 1 + wordLen) <= maxCharsPerLine) {
        lineBuf[lineLen] = ' ';
        memcpy(lineBuf.data() + lineLen + 1, wordBuf.data(), static_cast<size_t>(wordLen));
        lineLen += 1 + wordLen;
        wordLen = 0;
        wordBuf[0] = '\0';

        return;
    }
    wrapPushLine(outLines, lineBuf, lineLen, lineCount, maxLines);
    if (lineCount >= maxLines) {
        wordLen = 0;

        return;
    }

    memcpy(lineBuf.data(), wordBuf.data(), static_cast<size_t>(wordLen));
    lineLen = wordLen;
    wordLen = 0;
    wordBuf[0] = '\0';
}

// Screen cmd
static constexpr uint8_t ST7789_SLEEP_DELAY_MS = 120;
static constexpr uint8_t ST7789_SLEEP_OUT = 0x11;
static constexpr uint8_t ST7789_PORCH = 0xB2;
static constexpr uint8_t ST7789_PORCH_SETTINGS = 0x1F;
static constexpr uint8_t ST7789_SW_RESET = 0x01;

static constexpr uint8_t ST7789_TEARING_EFFECT = 0x35;
static constexpr uint8_t ST7789_MEMORY_ACCESS_CONTROL = 0x36;
static constexpr uint8_t ST7789_COLORMODE = 0x3A;
static constexpr uint8_t ST7789_COLORMODE_RGB565 = 0x05;

static constexpr uint8_t ST7789_POWER_B7 = 0xB7;
static constexpr uint8_t ST7789_POWER_BB = 0xBB;
static constexpr uint8_t ST7789_POWER_C0 = 0xC0;
static constexpr uint8_t ST7789_POWER_C2 = 0xC2;
static constexpr uint8_t ST7789_POWER_C3 = 0xC3;
static constexpr uint8_t ST7789_POWER_C4 = 0xC4;
static constexpr uint8_t ST7789_POWER_C6 = 0xC6;
static constexpr uint8_t ST7789_POWER_D0 = 0xD0;
static constexpr uint8_t ST7789_POWER_D6 = 0xD6;

static constexpr uint8_t ST7789_GAMMA_POS = 0xE0;
static constexpr uint8_t ST7789_GAMMA_NEG = 0xE1;
static constexpr uint8_t ST7789_GAMMA_CTRL = 0xE4;

static constexpr uint8_t ST7789_INVERSION_ON = 0x21;
static constexpr uint8_t ST7789_DISPLAY_ON = 0x29;
static constexpr uint8_t ST7789_NORMAL_DISPLAY_MODE = 0x13;

// Porch parameters used in sequence
static constexpr uint8_t ST7789_PORCH_PARAM_HS = 0x1F;
static constexpr uint8_t ST7789_PORCH_PARAM_VS = 0x1F;
static constexpr uint8_t ST7789_PORCH_PARAM_DUMMY = 0x00;
static constexpr uint8_t ST7789_PORCH_PARAM_HBP = 0x33;
static constexpr uint8_t ST7789_PORCH_PARAM_VBP = 0x33;

// Simple params for commands
static constexpr uint8_t ST7789_TEARING_PARAM_OFF = 0x00;
static constexpr uint8_t ST7789_MADCTL_PARAM_DEFAULT = 0x00;
static constexpr uint8_t ST7789_B7_PARAM_DEFAULT = 0x00;
static constexpr uint8_t ST7789_BB_PARAM_VOLTAGE = 0x36;
static constexpr uint8_t ST7789_C0_PARAM_1 = 0x2C;
static constexpr uint8_t ST7789_C2_PARAM_1 = 0x01;
static constexpr uint8_t ST7789_C3_PARAM_1 = 0x13;
static constexpr uint8_t ST7789_C4_PARAM_1 = 0x20;
static constexpr uint8_t ST7789_C6_PARAM_1 = 0x13;
static constexpr uint8_t ST7789_D6_PARAM_1 = 0xA1;
static constexpr uint8_t ST7789_D0_PARAM_1 = 0xA4;
static constexpr uint8_t ST7789_D0_PARAM_2 = 0xA1;

// Gamma parameter blocks
static constexpr std::array<uint8_t, 14> ST7789_GAMMA_POS_DATA = {0xF0, 0x08, 0x0E, 0x09, 0x08, 0x04, 0x2F,
                                                                  0x33, 0x45, 0x36, 0x13, 0x12, 0x2A, 0x2D};
static constexpr std::array<uint8_t, 14> ST7789_GAMMA_NEG_DATA = {0xF0, 0x0E, 0x12, 0x0C, 0x0A, 0x15, 0x2E,
                                                                  0x32, 0x44, 0x39, 0x17, 0x18, 0x2B, 0x2F};
static constexpr std::array<uint8_t, 3> ST7789_GAMMA_CTRL_DATA = {0x1D, 0x00, 0x00};

// Column/row address parameters
static constexpr uint8_t ST7789_ADDR_START_HIGH = 0x00;
static constexpr uint8_t ST7789_ADDR_START_LOW = 0x00;
static constexpr uint8_t ST7789_ADDR_END_HIGH = 0x00;
static constexpr uint8_t ST7789_ADDR_END_LOW = 0xEF;

/**
 * @brief Get the Arduino_GFX instance used for the LCD
 *
 * @return Pointer to the Arduino_GFX instance
 */
auto DisplayManager::getGfx() -> Arduino_GFX* {
    if (displayRecoveryModeEnabled()) {
        return nullptr;
    }

    return &g_lcd;
}

static auto clampBacklightPercent(uint8_t brightnessPercent) -> uint8_t {
    if (brightnessPercent < LCD_BACKLIGHT_MIN_PERCENT) {
        return LCD_BACKLIGHT_MIN_PERCENT;
    }
    if (brightnessPercent > LCD_BACKLIGHT_MAX_PERCENT) {
        return LCD_BACKLIGHT_MAX_PERCENT;
    }

    return brightnessPercent;
}

static inline void lcdBacklightOn() {
    pinMode((uint8_t)LCD_BACKLIGHT_GPIO, OUTPUT);
    digitalWrite((uint8_t)LCD_BACKLIGHT_GPIO, LCD_BACKLIGHT_ACTIVE_LOW ? LOW : HIGH);
}

static auto backlightPercentToPwmDuty(uint8_t brightnessPercent) -> uint16_t {
    const uint8_t clamped = clampBacklightPercent(brightnessPercent);
    const uint32_t scaledSquared = static_cast<uint32_t>(clamped) * static_cast<uint32_t>(clamped);
    uint16_t pwmOnDuty =
        static_cast<uint16_t>((scaledSquared * static_cast<uint32_t>(LCD_BACKLIGHT_PWM_RANGE) + 9999U) / 10000U);
    if (clamped > 0 && pwmOnDuty == 0) {
        pwmOnDuty = 1;
    }

    return LCD_BACKLIGHT_ACTIVE_LOW ? static_cast<uint16_t>(LCD_BACKLIGHT_PWM_RANGE - pwmOnDuty) : pwmOnDuty;
}

static inline void lcdSetBacklightBrightness(uint8_t brightnessPercent) {
    const uint8_t clamped = clampBacklightPercent(brightnessPercent);
    analogWriteRange(LCD_BACKLIGHT_PWM_RANGE);
    analogWriteFreq(LCD_BACKLIGHT_PWM_HZ);
    analogWrite((uint8_t)LCD_BACKLIGHT_GPIO, backlightPercentToPwmDuty(clamped));
}

/**
 * @brief Write a single command byte to the ST7789 via the data bus
 *
 * @return void
 */
static inline void ST7789_WriteCommand(uint8_t cmd) { g_lcdBus.writeCommand(cmd); }

/**
 * @brief Write a single data byte to the ST7789 via the data bus
 *
 * @return void
 */
static inline void ST7789_WriteData(uint8_t data) { g_lcdBus.write(data); }

/**
 * @brief Run a vendor-specific initialization sequence for the ST7789 panel
 *
 *  - Sleep out (0x11)
 *
 *  - Porch settings (0xB2)
 *
 *  - Tearing effect on (0x35)
 *
 *  - Memory access control/MADCTL (0x36)
 *
 *  - Color mode to 16-bit RGB565 (0x3A)
 *
 *  - Various power control settings (0xB7, 0xBB, 0xC0-0xC6, 0xD0, 0xD6)
 *
 *  - Gamma correction settings (0xE0, 0xE1, 0xE4)
 *
 *  - Display inversion on (0x21)
 *
 *  - Display on (0x29)
 *
 *  - Full window setup and RAMWR command (0x2A, 0x2B, 0x2C)
 *
 * @return void
 */
static void lcdRunVendorInit() {
    g_lcdBus.beginWrite();

    ST7789_WriteCommand(ST7789_SLEEP_OUT);
    delay(ST7789_SLEEP_DELAY_MS);

    ST7789_WriteCommand(ST7789_PORCH);
    ST7789_WriteData(ST7789_PORCH_PARAM_HS);
    ST7789_WriteData(ST7789_PORCH_PARAM_VS);
    ST7789_WriteData(ST7789_PORCH_PARAM_DUMMY);
    ST7789_WriteData(ST7789_PORCH_PARAM_HBP);
    ST7789_WriteData(ST7789_PORCH_PARAM_VBP);

    ST7789_WriteCommand(ST7789_TEARING_EFFECT);
    ST7789_WriteData(ST7789_TEARING_PARAM_OFF);

    ST7789_WriteCommand(ST7789_MEMORY_ACCESS_CONTROL);
    ST7789_WriteData(ST7789_MADCTL_PARAM_DEFAULT);

    ST7789_WriteCommand(ST7789_COLORMODE);
    ST7789_WriteData(ST7789_COLORMODE_RGB565);

    ST7789_WriteCommand(ST7789_POWER_B7);
    ST7789_WriteData(ST7789_B7_PARAM_DEFAULT);

    ST7789_WriteCommand(ST7789_POWER_BB);
    ST7789_WriteData(ST7789_BB_PARAM_VOLTAGE);

    ST7789_WriteCommand(ST7789_POWER_C0);
    ST7789_WriteData(ST7789_C0_PARAM_1);

    ST7789_WriteCommand(ST7789_POWER_C2);
    ST7789_WriteData(ST7789_C2_PARAM_1);

    ST7789_WriteCommand(ST7789_POWER_C3);
    ST7789_WriteData(ST7789_C3_PARAM_1);

    ST7789_WriteCommand(ST7789_POWER_C4);
    ST7789_WriteData(ST7789_C4_PARAM_1);

    ST7789_WriteCommand(ST7789_POWER_C6);
    ST7789_WriteData(ST7789_C6_PARAM_1);

    ST7789_WriteCommand(ST7789_POWER_D6);
    ST7789_WriteData(ST7789_D6_PARAM_1);

    ST7789_WriteCommand(ST7789_POWER_D0);
    ST7789_WriteData(ST7789_D0_PARAM_1);
    ST7789_WriteData(ST7789_D0_PARAM_2);

    ST7789_WriteCommand(ST7789_POWER_D6);
    ST7789_WriteData(ST7789_D6_PARAM_1);

    ST7789_WriteCommand(ST7789_GAMMA_POS);
    for (uint8_t v : ST7789_GAMMA_POS_DATA) {
        ST7789_WriteData(v);
    }

    ST7789_WriteCommand(ST7789_GAMMA_NEG);
    for (uint8_t v : ST7789_GAMMA_NEG_DATA) {
        ST7789_WriteData(v);
    }

    ST7789_WriteCommand(ST7789_GAMMA_CTRL);
    for (uint8_t v : ST7789_GAMMA_CTRL_DATA) {
        ST7789_WriteData(v);
    }

    ST7789_WriteCommand(ST7789_INVERSION_ON);

    ST7789_WriteCommand(ST7789_DISPLAY_ON);

    ST7789_WriteCommand(ST7789_CASET);
    ST7789_WriteData(ST7789_ADDR_START_HIGH);
    ST7789_WriteData(ST7789_ADDR_START_LOW);
    ST7789_WriteData(ST7789_ADDR_END_HIGH);
    ST7789_WriteData(ST7789_ADDR_END_LOW);

    ST7789_WriteCommand(ST7789_RASET);
    ST7789_WriteData(ST7789_ADDR_START_HIGH);
    ST7789_WriteData(ST7789_ADDR_START_LOW);
    ST7789_WriteData(ST7789_ADDR_END_HIGH);
    ST7789_WriteData(ST7789_ADDR_END_LOW);

    ST7789_WriteCommand(ST7789_RAMWR);

    g_lcdBus.endWrite();
}

/**
 * @brief Perform a hardware reset of the LCD panel
 *
 * Toggles the RST GPIO if defined, with appropriate delays
 *
 * @return void
 */
static void lcdHardReset() {
    pinMode((uint8_t)LCD_RST_GPIO, OUTPUT);
    digitalWrite((uint8_t)LCD_RST_GPIO, HIGH);
    delay(LCD_HARDWARE_RESET_DELAY_MS);
    digitalWrite((uint8_t)LCD_RST_GPIO, LOW);
    delay(LCD_HARDWARE_RESET_DELAY_MS);
    digitalWrite((uint8_t)LCD_RST_GPIO, HIGH);
    delay(LCD_HARDWARE_RESET_DELAY_MS);
}

/**
 * @brief Ensure the LCD is initialized and ready for drawing
 *
 * @return void
 */
static void lcdEnsureInit() {
    Logger::info("Initialization started", "DisplayManager");

    // Keep recovery visible during boot. Saved brightness is applied later,
    // after Wi-Fi/AP and the startup screen are already available.
    lcdBacklightOn();

    uint8_t rotation = configManager.getLCDRotationSafe();

    // SPI mode 3 is required. This toggles the pin from LOW to HIGH after reset, which my guess
    // is after reset "initializes" the SPI interface of the display, as CS is tied to GND?
    // ...strange that SPI_MODE0 will not work as the IC doesn't care about CLK's polarity
    g_lcdBus.begin((int32_t)LCD_SPI_HZ, (int8_t)LCD_SPI_MODE);
    lcdHardReset();
    lcdRunVendorInit();
    delay(LCD_BEGIN_DELAY_MS);

    g_lcd.setRotation(rotation);

    Logger::info(
        ("Width=" + String(g_lcd.width()) + " height=" + String(g_lcd.height()) + " rotation=" + String(rotation))
            .c_str(),
        "DisplayManager");

    g_lcd.fillScreen(LCD_BLACK);
    g_lcd.setTextColor(LCD_WHITE, LCD_BLACK);

    Logger::info("Initialization completed", "DisplayManager");
}

/**
 * @brief Wrap text into lines fitting within max characters and lines
 *
 * @param text The input text to wrap
 * @param maxCharsPerLine Maximum characters allowed per line
 * @param maxLines Maximum number of lines allowed
 * @param outLines Output array to hold the wrapped lines
 *
 * @return The number of lines used
 */
static auto lcdWrapTextToBuffer(const String& text, int maxCharsPerLine, int maxLines,
                                std::array<std::array<char, WRAP_MAX_CHARS>, WRAP_MAX_LINE_SLOTS>& outLines) -> int {
    int lineCount = 0;

    for (auto& row : outLines) {
        row[0] = '\0';
    }

    std::array<char, WRAP_MAX_CHARS> lineBuf{};
    std::array<char, WRAP_MAX_CHARS> wordBuf{};
    int lineLen = 0;
    int wordLen = 0;

    for (uint32_t i = 0; i < text.length(); ++i) {
        char chr = text.charAt(i);

        if (chr == '\r') {
            continue;
        }

        if (chr == '\n') {
            wrapAppendWord(outLines, lineBuf, lineLen, wordBuf, wordLen, maxCharsPerLine, lineCount, maxLines);
            wrapPushLine(outLines, lineBuf, lineLen, lineCount, maxLines);

            if (lineCount >= maxLines) {
                break;
            }

            continue;
        }

        if (chr == ' ' || chr == '\t') {
            wrapAppendWord(outLines, lineBuf, lineLen, wordBuf, wordLen, maxCharsPerLine, lineCount, maxLines);

            if (lineCount >= maxLines) {
                break;
            }

            continue;
        }

        if (wordLen + 1 < WRAP_MAX_CHARS) {
            wordBuf[wordLen++] = chr;
            wordBuf[wordLen] = '\0';
        }
    }

    wrapAppendWord(outLines, lineBuf, lineLen, wordBuf, wordLen, maxCharsPerLine, lineCount, maxLines);

    if (lineLen != 0 && lineCount < maxLines) {
        wrapPushLine(outLines, lineBuf, lineLen, lineCount, maxLines);
    }

    if (lineCount == 0) {
        outLines[0][0] = '\0';
        lineCount = 1;
    }

    return lineCount;
}

/**
 * @brief Draw text on the display with simple word-wrapping
 *
 * @param startX Starting X coordinate in pixels
 * @param startY Starting Y coordinate in pixels
 * @param text The text to draw (can contain newlines)
 * @param textSize Font size multiplier (integer)
 * @param fgColor Foreground color (16-bit RGB565)
 * @param bgColor Background color (16-bit RGB565)
 * @param clearBg If true, clears the background rectangle before drawing
 *
 * @return void
 */
static void lcdDrawTextWrapped(int16_t startX, int16_t startY, const String& text, uint8_t textSize, uint16_t fgColor,
                               uint16_t bgColor, bool clearBg) {
    const auto screenW = static_cast<int16_t>(g_lcd.width());
    const auto screenH = static_cast<int16_t>(g_lcd.height());

    if (startX < 0) {
        startX = 0;
    }

    if (startY < 0) {
        startY = 0;
    }

    if (startX >= screenW || startY >= screenH) {
        Logger::warn("Text start position out of bounds", "DisplayManager");

        return;
    }

    const auto charW = static_cast<int16_t>(6 * textSize);
    const auto charH = static_cast<int16_t>(8 * textSize);
    if (charW <= 0 || charH <= 0) {
        Logger::warn("Invalid character dimensions", "DisplayManager");

        return;
    }

    int maxCharsPerLine = (screenW - startX) / charW;
    int maxLines = (screenH - startY) / charH;
    if (maxCharsPerLine <= 0 || maxLines <= 0) {
        Logger::warn("No space for text", "DisplayManager");

        return;
    }

    if (maxLines > WRAP_MAX_LINE_SLOTS) {
        maxLines = WRAP_MAX_LINE_SLOTS;
    }

    std::array<std::array<char, WRAP_MAX_CHARS>, WRAP_MAX_LINE_SLOTS> lines{};
    int lineCount = lcdWrapTextToBuffer(text, maxCharsPerLine, maxLines, lines);

    if (clearBg) {
        const auto heightPixels = static_cast<int16_t>(static_cast<int>(lineCount) * static_cast<int>(charH));
        g_lcd.fillRect(startX, startY, static_cast<int16_t>(screenW - startX), static_cast<int16_t>(heightPixels),
                       bgColor);
    }

    g_lcd.setTextSize(textSize);
    g_lcd.setTextColor(fgColor, bgColor);

    for (int li = 0; li < lineCount; ++li) {
        g_lcd.setCursor(startX, static_cast<int16_t>(startY + li * charH));
        g_lcd.print(lines[li].data());
        yield();
    }
}

/**
 * @brief Initialize the DisplayManager and LCD
 *
 * Ensures the LCD is initialized and ready for drawing
 *
 * @return void
 */
auto DisplayManager::begin() -> void {
    if (displayRecoveryModeEnabled()) {
        Logger::warn("Headless recovery mode enabled, skipping display init", "DisplayManager");
        return;
    }

    lcdEnsureInit();
}

/**
 * @brief Apply a new display rotation at runtime
 *
 * @param rotation Rotation value in range [0, 7]
 *
 * @return void
 */
auto DisplayManager::setRotation(uint8_t rotation, String currentIP, bool setupMode, String setupSsid,
                                 String setupPassword, String pairingCode) -> void {
    if (displayRecoveryModeEnabled()) {
        Logger::warn("Rotation update ignored in headless recovery mode", "DisplayManager");
        return;
    }

    g_lcd.setRotation(rotation);
    DisplayManager::drawStartup(currentIP, setupMode, setupSsid, setupPassword, pairingCode);

    Logger::info(("Rotation set to " + String(rotation)).c_str(), "DisplayManager");
}

auto DisplayManager::setBrightness(uint8_t brightnessPercent) -> void {
    if (displayRecoveryModeEnabled()) {
        Logger::warn("Brightness update ignored in headless recovery mode", "DisplayManager");
        return;
    }

    const uint8_t clamped = clampBacklightPercent(brightnessPercent);
    lcdSetBacklightBrightness(clamped);

    Logger::info(("Backlight brightness set to " + String(clamped) + "% (pwm=" +
                  String(backlightPercentToPwmDuty(clamped)) + ")")
                     .c_str(),
                 "DisplayManager");
}

static auto lcdTextPixelWidth(const String& text, uint8_t textSize) -> int16_t {
    return static_cast<int16_t>(text.length() * 6U * textSize);
}

static auto lcdCenteredX(const String& text, uint8_t textSize) -> int16_t {
    const int16_t width = lcdTextPixelWidth(text, textSize);
    if (width >= LCD_W) {
        return 0;
    }

    return static_cast<int16_t>((LCD_W - width) / 2);
}

static void lcdDrawCentered(const String& text, int16_t y, uint8_t textSize, uint16_t fgColor, uint16_t bgColor) {
    DisplayManager::drawTextWrapped(lcdCenteredX(text, textSize), y, text, textSize, fgColor, bgColor, false);
}

static void lcdDrawCenteredPill(const String& text, int16_t y, uint8_t textSize, uint16_t fgColor, uint16_t fillColor,
                                uint16_t edgeColor) {
    int16_t width = static_cast<int16_t>(lcdTextPixelWidth(text, textSize) + 28);
    if (width < 144) {
        width = 144;
    }
    if (width > 204) {
        width = 204;
    }

    const int16_t height = static_cast<int16_t>((8 * textSize) + 18);
    const int16_t x = static_cast<int16_t>((LCD_W - width) / 2);

    g_lcd.fillRoundRect(x, y, width, height, 8, fillColor);
    g_lcd.drawRoundRect(x, y, width, height, 8, edgeColor);
    lcdDrawCentered(text, static_cast<int16_t>(y + 9), textSize, fgColor, fillColor);
}

static auto normalizeSetupValue(String value, const String& fallback) -> String {
    value.trim();
    return value.length() == 0 ? fallback : value;
}

static void clearStartupClockCache() {
    g_startupScreenState.lastClockEpoch = static_cast<time_t>(-1);
    g_startupScreenState.lastClockSynced = false;
    g_startupScreenState.lastClockText = "";
    g_startupScreenState.lastClockNote = "";
}

static void formatTimezoneOffsetLabel(char* out, size_t outSize) {
    const int offsetMinutes = configManager.getTimezoneOffsetMinutes();
    const char sign = offsetMinutes >= 0 ? '+' : '-';
    const int absoluteOffset = abs(offsetMinutes);
    snprintf(out, outSize, "UTC%c%02d:%02d", sign, absoluteOffset / 60, absoluteOffset % 60);
}

static void buildStartupClockStrings(time_t& nowEpoch, String& clockText, String& noteText, bool& synced) {
    nowEpoch = time(nullptr);
    if (nowEpoch <= DISPLAY_CLOCK_REASONABLE_EPOCH) {
        clockText = "--:--:--";
        noteText = "NTP SYNCING";
        synced = false;
        return;
    }

    struct tm* timeInfo = localtime(&nowEpoch);
    if (timeInfo == nullptr) {
        clockText = "--:--:--";
        noteText = "TIME ERROR";
        synced = false;
        return;
    }

    char clockBuf[16];
    char noteBuf[16];
    snprintf(clockBuf, sizeof(clockBuf), "%02d:%02d:%02d", timeInfo->tm_hour, timeInfo->tm_min, timeInfo->tm_sec);
    formatTimezoneOffsetLabel(noteBuf, sizeof(noteBuf));

    clockText = clockBuf;
    noteText = noteBuf;
    synced = true;
}

static void drawStartupClockArea(bool force) {
    if (!g_startupScreenState.active || g_startupScreenState.setupMode) {
        return;
    }

    time_t nowEpoch = 0;
    String clockText;
    String noteText;
    bool synced = false;
    buildStartupClockStrings(nowEpoch, clockText, noteText, synced);

    if (!force && g_startupScreenState.lastClockEpoch == nowEpoch && g_startupScreenState.lastClockText == clockText &&
        g_startupScreenState.lastClockNote == noteText && g_startupScreenState.lastClockSynced == synced) {
        return;
    }

    g_lcd.fillRect(34, 118, 172, 54, LCD_BOOT_PANEL);
    lcdDrawCentered(synced ? "DEVICE CLOCK" : "NTP SYNC", 120, 1, LCD_BOOT_TAUPE, LCD_BOOT_PANEL);
    DisplayManager::drawTextWrapped(lcdCenteredX(clockText, 3), 134, clockText, 3,
                                    synced ? LCD_BOOT_TEXT : LCD_BOOT_SUBTEXT, LCD_BOOT_PANEL, false);
    lcdDrawCentered(noteText, 162, 1, synced ? LCD_BOOT_SUBTEXT : LCD_BOOT_TERRACOTTA, LCD_BOOT_PANEL);

    g_startupScreenState.lastClockEpoch = nowEpoch;
    g_startupScreenState.lastClockText = clockText;
    g_startupScreenState.lastClockNote = noteText;
    g_startupScreenState.lastClockSynced = synced;
}

/**
 * @brief Draw the startup screen on the LCD
 *
 * @return void
 */
auto DisplayManager::drawStartup(String currentIP, bool setupMode, String setupSsid, String setupPassword,
                                 String pairingCode) -> void {
    if (displayRecoveryModeEnabled()) {
        return;
    }

    if (setupMode) {
        g_startupScreenState.active = true;
        g_startupScreenState.setupMode = true;
        clearStartupClockCache();

        setupSsid = normalizeSetupValue(setupSsid, "GeekMagic");
        setupPassword = normalizeSetupValue(setupPassword, "see label");
        currentIP = normalizeSetupValue(currentIP, "192.168.4.1");

        g_lcd.fillScreen(LCD_BOOT_BG);
        g_lcd.fillRoundRect(16, 12, 208, 216, 8, LCD_BOOT_PANEL);
        g_lcd.drawRoundRect(16, 12, 208, 216, 8, LCD_BOOT_PANEL_EDGE);

        lcdDrawCentered("SETUP", 28, 3, LCD_BOOT_TERRACOTTA, LCD_BOOT_PANEL);
        lcdDrawCentered("1 JOIN DEVICE WIFI", 66, 1, LCD_BOOT_TAUPE, LCD_BOOT_PANEL);
        lcdDrawCenteredPill(setupSsid, 82, 2, LCD_BOOT_TEXT, LCD_BOOT_BG, LCD_BOOT_PANEL_EDGE);
        lcdDrawCentered("PASS " + setupPassword, 126, 1, LCD_BOOT_SUBTEXT, LCD_BOOT_PANEL);
        lcdDrawCentered("2 OPEN BROWSER", 150, 1, LCD_BOOT_TAUPE, LCD_BOOT_PANEL);
        lcdDrawCenteredPill(currentIP, 166, 2, LCD_BOOT_TEXT, LCD_BOOT_BG, LCD_BOOT_PANEL_EDGE);
        lcdDrawCentered("3 SAVE HOME WIFI", 198, 1, LCD_BOOT_TAUPE, LCD_BOOT_PANEL);
        lcdDrawCenteredPill("AUTO REBOOT", 208, 1, LCD_BOOT_TEXT, LCD_BOOT_BG, LCD_BOOT_PANEL_EDGE);

        yield();
        lcdSetBacklightBrightness(configManager.getLCDBrightnessSafe());

        Logger::info("Setup startup screen drawn", "DisplayManager");
        return;
    }

    g_startupScreenState.active = true;
    g_startupScreenState.setupMode = false;
    clearStartupClockCache();

    String title = configManager.getStartupTitle();
    String subtitle = configManager.getStartupSubtitle();
    if (title.length() == 0) {
        title = "GeekMagic Control";
    }
    if (subtitle.length() == 0) {
        subtitle = "SmallTV-Ultra";
    }
    if (currentIP.length() == 0) {
        currentIP = "waiting for network";
    }
    pairingCode = normalizeSetupValue(pairingCode, "----");

    const uint8_t titleFont = title.length() > 12 ? 2 : 3;
    const String ipLine = "IP " + currentIP;
    const String pairingLine = "PAIR " + pairingCode;
    const uint8_t ipFont = 1;
    const int16_t ipY = 202;

    g_lcd.fillScreen(LCD_BOOT_BG);
    g_lcd.fillRoundRect(18, 12, 204, 206, 8, LCD_BOOT_PANEL);
    g_lcd.drawRoundRect(18, 12, 204, 206, 8, LCD_BOOT_PANEL_EDGE);

    DisplayManager::drawTextWrapped(lcdCenteredX("GEEKMAGIC", 2), 34, "GEEKMAGIC", 2, LCD_BOOT_TERRACOTTA,
                                    LCD_BOOT_PANEL, false);
    DisplayManager::drawTextWrapped(lcdCenteredX(title, titleFont), 68, title, titleFont, LCD_BOOT_TEXT,
                                    LCD_BOOT_PANEL, false);
    DisplayManager::drawTextWrapped(lcdCenteredX(subtitle, 1), 102, subtitle, 1, LCD_BOOT_TAUPE, LCD_BOOT_PANEL,
                                    false);
    drawStartupClockArea(true);
    DisplayManager::drawTextWrapped(lcdCenteredX(pairingLine, 1), 178, pairingLine, 1, LCD_BOOT_TEXT, LCD_BOOT_PANEL,
                                    false);

    g_lcd.fillRoundRect(30, 194, 180, 24, 8, LCD_BOOT_BG);
    g_lcd.drawRoundRect(30, 194, 180, 24, 8, LCD_BOOT_PANEL_EDGE);
    DisplayManager::drawTextWrapped(lcdCenteredX(ipLine, ipFont), ipY, ipLine, ipFont, LCD_BOOT_SUBTEXT, LCD_BOOT_BG,
                                    false);

    g_lcd.fillRoundRect(70, 220, 100, 8, 4, LCD_BOOT_PANEL);
    g_lcd.fillRoundRect(70, 220, 42, 8, 4, LCD_BOOT_TERRACOTTA);
    DisplayManager::drawTextWrapped(lcdCenteredX(String(PROJECT_VER_STR), 1), 226, String(PROJECT_VER_STR), 1,
                                    LCD_BOOT_TAUPE, LCD_BOOT_BG, false);

    yield();
    lcdSetBacklightBrightness(configManager.getLCDBrightnessSafe());

    Logger::info("Startup screen drawn", "DisplayManager");
}

/**
 * @brief Draw text on the display with simple word-wrapping
 *
 * @param x Starting X coordinate in pixels
 * @param y Starting Y coordinate in pixels
 * @param text The text to draw (can contain newlines)
 * @param textSize Font size multiplier (integer)
 * @param fg Foreground color (16-bit RGB565)
 * @param bg Background color (16-bit RGB565)
 * @param clearBg If true, clears the background rectangle before drawing
 *
 * @return void
 */
void DisplayManager::drawTextWrapped(int16_t xPos, int16_t yPos, const String& text, uint8_t textSize, uint16_t fgColor,
                                     uint16_t bgColor, bool clearBg) {
    if (displayRecoveryModeEnabled()) {
        return;
    }

    lcdDrawTextWrapped(xPos, yPos, text, textSize, fgColor, bgColor, clearBg);
}

/**
 * @brief Draw a loading bar on the display
 *
 * @param progress Progress value between 0.0 (empty) and 1.0 (full)
 * @param yPos Y coordinate of the top of the loading bar
 * @param barWidth Width of the loading bar in pixels
 * @param barHeight Height of the loading bar in pixels
 * @param fgColor Foreground color (16-bit RGB565)
 * @param bgColor Background color (16-bit RGB565)
 */
void DisplayManager::drawLoadingBar(float progress, int yPos, int barWidth, int barHeight, uint16_t fgColor,
                                    uint16_t bgColor) {
    if (displayRecoveryModeEnabled()) {
        return;
    }

    auto barXPos = (static_cast<int32_t>(LCD_W) - static_cast<int32_t>(barWidth)) / 2;
    auto barXPos16 = static_cast<int16_t>(barXPos);
    auto yPos16 = static_cast<int16_t>(yPos);
    auto barWidth16 = static_cast<int16_t>(barWidth);
    auto barHeight16 = static_cast<int16_t>(barHeight);

    g_lcd.fillRect(barXPos16, yPos16, barWidth16, barHeight16, bgColor);

    auto fillWidthF = static_cast<float>(barWidth) * progress;
    auto fillWidth16 = static_cast<int16_t>(fillWidthF);
    if (fillWidth16 > 0) {
        g_lcd.fillRect(barXPos16, yPos16, fillWidth16, barHeight16, fgColor);
    }

    yield();
}

/**
 * @brief Play a single GIF file in full screen mode (blocking)
 *
 * @param path Path to the GIF file on LittleFS
 * @param timeMs Duration to play the GIF in milliseconds (0 = play full GIF)
 * @return true if played successfully, false on error
 */
auto DisplayManager::playGifFullScreen(const String& path, uint32_t timeMs) -> bool {
    if (displayRecoveryModeEnabled()) {
        Logger::warn("GIF playback unavailable in headless recovery mode", "DisplayManager");
        return false;
    }

    if (path.length() == 0 || path.length() >= GIF_PATH_BUF_SIZE) {
        Logger::warn("Invalid GIF path for queued playback", "DisplayManager");
        return false;
    }

    strncpy(g_pendingGifPath, path.c_str(), GIF_PATH_BUF_SIZE - 1);
    g_pendingGifPath[GIF_PATH_BUF_SIZE - 1] = '\0';
    g_pendingGifTimeMs = timeMs;
    g_pendingGifDueMs = millis() + GIF_ACTION_DEFER_MS;
    g_pendingGifAction = PendingGifAction::Start;
    g_pendingGifX = 0;
    g_pendingGifY = 0;

    return true;
}

static auto stopGifNow() -> void {
    if (g_gif != nullptr) {
        g_gif->stop();
    }

    g_activeGifStopAtMs = 0;
    g_lcd.fillScreen(LCD_BLACK);
    yield();
}

static auto startGifNow(const char* path, uint32_t timeMs) -> bool {
    if (g_gif == nullptr) {
        g_gif = new Gif();
        if (g_gif == nullptr) {
            Logger::error("Failed to allocate GIF decoder", "DisplayManager");
            return false;
        }
    }

    g_gif->stop();

    if (!g_gif->begin()) {
        return false;
    }

    g_lcd.fillScreen(LCD_BLACK);
    yield();

    g_gif->setLoopEnabled(timeMs == 0);

    const bool started = g_gif->playOne(String(path));
    if (!started) {
        return false;
    }

    if (timeMs == 0) {
        g_activeGifStopAtMs = 0;
        return true;
    }
    g_activeGifStopAtMs = millis() + timeMs;

    return true;
}

auto DisplayManager::drawGifStill(const String& path, int16_t x, int16_t y) -> bool {
    if (displayRecoveryModeEnabled()) {
        Logger::warn("Still GIF rendering unavailable in headless recovery mode", "DisplayManager");
        return false;
    }

    if (path.length() == 0 || path.length() >= GIF_PATH_BUF_SIZE) {
        Logger::warn("Invalid GIF path for queued still render", "DisplayManager");
        return false;
    }

    strncpy(g_pendingGifPath, path.c_str(), GIF_PATH_BUF_SIZE - 1);
    g_pendingGifPath[GIF_PATH_BUF_SIZE - 1] = '\0';
    g_pendingGifTimeMs = 0;
    g_pendingGifDueMs = millis() + GIF_ACTION_DEFER_MS;
    g_pendingGifAction = PendingGifAction::ShowStill;
    g_pendingGifX = x;
    g_pendingGifY = y;

    return true;
}

static auto drawGifStillNow(const char* path, int16_t x, int16_t y) -> bool {
    if (g_gif == nullptr) {
        g_gif = new Gif();
        if (g_gif == nullptr) {
            Logger::error("Failed to allocate GIF decoder", "DisplayManager");
            return false;
        }
    }

    g_gif->stop();
    g_activeGifStopAtMs = 0;

    if (!g_gif->begin()) {
        return false;
    }

    g_lcd.fillScreen(LCD_BLACK);
    yield();

    return g_gif->drawStill(String(path), x, y);
}

/**
 * @brief Stop GIF playback if playing
 *
 * @return true
 */
auto DisplayManager::stopGif() -> bool {
    if (displayRecoveryModeEnabled()) {
        return true;
    }

    g_pendingGifAction = PendingGifAction::Stop;
    g_pendingGifDueMs = millis() + GIF_ACTION_DEFER_MS;
    g_pendingGifTimeMs = 0;
    g_pendingGifPath[0] = '\0';

    return true;
}
/**
 * @brief Update the GIF decoder (should be called regularly in loop)
 *
 * @return void
 */
auto DisplayManager::update() -> void {
    if (displayRecoveryModeEnabled()) {
        return;
    }

    if (g_pendingGifAction != PendingGifAction::None &&
        static_cast<int32_t>(millis() - g_pendingGifDueMs) >= 0) {
        const PendingGifAction action = g_pendingGifAction;
        g_pendingGifAction = PendingGifAction::None;

        if (action == PendingGifAction::Stop) {
            stopGifNow();
            return;
        }

        if (action == PendingGifAction::Start) {
            startGifNow(g_pendingGifPath, g_pendingGifTimeMs);
            return;
        }

        if (action == PendingGifAction::ShowStill) {
            drawGifStillNow(g_pendingGifPath, g_pendingGifX, g_pendingGifY);
            return;
        }
    }

    if (g_activeGifStopAtMs != 0 && static_cast<int32_t>(millis() - g_activeGifStopAtMs) >= 0) {
        stopGifNow();
        return;
    }

    if (g_gif != nullptr) {
        g_gif->update();
        if (g_gif->isPlaying()) {
            return;
        }
    }

    drawStartupClockArea(false);
}

/**
 * @brief Clear the entire display to black
 *
 * @return void
 */
auto DisplayManager::clearScreen() -> void {
    if (displayRecoveryModeEnabled()) {
        return;
    }

    DisplayManager::suspendStartupScreen();
    g_lcd.fillScreen(LCD_BLACK);
}

auto DisplayManager::suspendStartupScreen() -> void {
    g_startupScreenState.active = false;
    g_startupScreenState.setupMode = false;
    clearStartupClockCache();
}
