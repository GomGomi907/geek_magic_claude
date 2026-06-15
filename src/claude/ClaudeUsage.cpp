// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * GeekMagic Open Firmware
 * Copyright (C) 2026 Times-Z
 */

#include "claude/ClaudeUsage.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Arduino_GFX_Library.h>
#include <Logger.h>
#include <cctype>
#include <cmath>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <array>

#include "config/ConfigManager.h"
#include "claude/ClaudePetBitmap.h"
#include "claude/ClaudeNumericGlyphs.h"
#include "display/DisplayManager.h"
#include "wireless/WiFiManager.h"

extern WiFiManager* wifiManager;
extern ConfigManager configManager;

namespace ClaudeUsage {

namespace {

Snapshot g_snapshot;
uint32_t g_lastHeaderTickSecond = 0;
uint32_t g_lastResetTickMinute = 0;
bool g_screenDrawn = false;
bool g_lastRenderHadValidSnapshot = false;
char g_lastRenderLayout = '\0';
char g_layoutBClockText[9] = {};
char g_layoutBFreshnessText[9] = {};
char g_layoutBResetText[20] = {};
char g_layoutBSessionPctText[5] = {};
char g_layoutBSevenDayPctText[5] = {};
char g_layoutBSonnetPctText[5] = {};
char g_layoutBLargePercentText[5] = {};
bool g_redrawRequested = false;
uint32_t g_redrawDueMs = 0;
bool g_petRenderActive = false;
int16_t g_petRenderX = 0;
int16_t g_petRenderY = 0;
int16_t g_petRenderRow = 0;
bool g_numberRenderActive = false;
int16_t g_numberRenderX = 0;
int16_t g_numberRenderY = 0;
int16_t g_numberRenderRow = 0;
uint8_t g_numberRenderCharIndex = 0;
char g_numberRenderText[8] = {};
std::array<uint16_t, ClaudePetBitmap::WIDTH> g_petLineBuf{};

static constexpr const char* TAG = "ClaudeUsage";
static constexpr time_t REASONABLE_EPOCH = 1600000000UL;
static constexpr int TM_YEAR_BASE = 1900;
static constexpr bool CLAUDE_USAGE_LCD_RENDER_ENABLED = true;
static constexpr bool CLAUDE_USAGE_AUTO_SECOND_REFRESH_ENABLED = true;
static constexpr uint32_t CLAUDE_USAGE_REDRAW_DEFER_MS = 500;
static constexpr uint8_t CLAUDE_PET_ROWS_PER_TICK = 4;
static constexpr uint8_t CLAUDE_NUMBER_ROWS_PER_TICK = 4;
static constexpr auto rgb565(uint8_t r, uint8_t g, uint8_t b) -> uint16_t {
    return static_cast<uint16_t>(((r & 0xF8U) << 8U) | ((g & 0xFCU) << 3U) | (b >> 3U));
}

static constexpr uint16_t LCD_CLAUDE_BG = LCD_BLACK;
static constexpr uint16_t LCD_CLAUDE_RING_BG = rgb565(0x08, 0x08, 0x08);
static constexpr uint16_t LCD_CLAUDE_TERRACOTTA = rgb565(0xD9, 0x7A, 0x62);
static constexpr uint16_t LCD_CLAUDE_TAUPE = rgb565(0xA8, 0x9F, 0x91);
static constexpr uint16_t LCD_CLAUDE_TEXT = rgb565(0xF4, 0xF0, 0xEB);
static constexpr uint16_t LCD_CLAUDE_SUBTEXT = rgb565(0xD3, 0xCD, 0xC6);
static constexpr uint16_t LCD_CLAUDE_BAR_BG = rgb565(0x06, 0x06, 0x06);
static constexpr uint16_t LCD_CLAUDE_BAR_EDGE = rgb565(0x30, 0x30, 0x30);
static constexpr uint16_t LCD_CLAUDE_PANEL = LCD_BLACK;
static constexpr uint16_t LCD_CLAUDE_PANEL_EDGE = rgb565(0x18, 0x18, 0x18);
static constexpr uint16_t LCD_CLAUDE_SOFT = LCD_BLACK;
static constexpr uint16_t LCD_CLAUDE_OK = rgb565(0x7B, 0xBF, 0x8A);
static constexpr char LCD_CLAUDE_FIXED_LAYOUT = 'B';
static constexpr int16_t LCD_CLAUDE_IMAGE_X = 18;
static constexpr int16_t LCD_CLAUDE_IMAGE_Y_WAITING = 68;
static constexpr int16_t LCD_CLAUDE_IMAGE_Y_A = 70;
static constexpr int16_t LCD_CLAUDE_IMAGE_Y_B = 72;
static constexpr int16_t LCD_CLAUDE_IMAGE_Y_C = 78;
static auto clampPercent(float value) -> float {
    if (value < 0.0F) {
        return 0.0F;
    }
    if (value > 100.0F) {
        return 100.0F;
    }

    return value;
}

static void copyString(char* dest, size_t destSize, const char* src) {
    if (dest == nullptr || destSize == 0) {
        return;
    }

    dest[0] = '\0';
    if (src == nullptr) {
        return;
    }

    strncpy(dest, src, destSize - 1);
    dest[destSize - 1] = '\0';
}

static auto parseEpochString(const char* value, uint32_t& out) -> bool {
    if (value == nullptr || value[0] == '\0') {
        return false;
    }

    bool digitsOnly = true;
    for (size_t i = 0; value[i] != '\0'; ++i) {
        if (!isdigit(static_cast<unsigned char>(value[i]))) {
            digitsOnly = false;
            break;
        }
    }

    if (digitsOnly) {
        out = static_cast<uint32_t>(strtoul(value, nullptr, 10));
        return out != 0;
    }

    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    if (sscanf(value, "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6) {
        return false;
    }

    struct tm resetTime = {};
    resetTime.tm_year = year - TM_YEAR_BASE;
    resetTime.tm_mon = month - 1;
    resetTime.tm_mday = day;
    resetTime.tm_hour = hour;
    resetTime.tm_min = minute;
    resetTime.tm_sec = second;

    time_t parsed = mktime(&resetTime);
    if (parsed <= 0) {
        return false;
    }

    out = static_cast<uint32_t>(parsed);
    return true;
}

static auto parseEpoch(JsonVariantConst value, uint32_t& out) -> bool {
    if (value.isNull()) {
        return false;
    }

    if (value.is<uint32_t>()) {
        out = value.as<uint32_t>();
        return out != 0;
    }

    if (value.is<unsigned long>()) {
        out = static_cast<uint32_t>(value.as<unsigned long>());
        return out != 0;
    }

    const char* strValue = value.as<const char*>();
    return parseEpochString(strValue, out);
}

static void parseLimitObject(JsonVariantConst value, Limit& limit) {
    limit = {};
    if (value.isNull()) {
        return;
    }

    JsonObjectConst obj = value.as<JsonObjectConst>();
    if (obj.isNull()) {
        return;
    }

    limit.present = true;
    limit.utilization = clampPercent(obj["utilization"] | 0.0F);
    uint32_t resetsAt = 0;
    if (parseEpoch(obj["resets_at"], resetsAt)) {
        limit.resetsAt = resetsAt;
    }
}

static void parseExtra(JsonVariantConst root, Snapshot& next) {
    JsonObjectConst extra = root["extra"].as<JsonObjectConst>();
    if (!extra.isNull()) {
        next.extraEnabled = extra["is_enabled"] | false;
        next.extraUsedCents = extra["used_credits"] | 0U;
        if (!extra["monthly_credit_limit"].isNull()) {
            next.extraLimitCents = extra["monthly_credit_limit"] | 0U;
        }
        return;
    }

    next.extraEnabled = root["extra_enabled"] | false;
    next.extraUsedCents = root["extra_used_cents"] | 0U;
    next.extraLimitCents = root["extra_limit_cents"] | 0U;
}

static auto skipJsonSpace(const char* pos, const char* end) -> const char* {
    while (pos != nullptr && pos < end && isspace(static_cast<unsigned char>(*pos)) != 0) {
        ++pos;
    }
    return pos;
}

static auto findJsonValue(const char* start, const char* end, const char* key) -> const char* {
    if (start == nullptr || end == nullptr || key == nullptr) {
        return nullptr;
    }

    char pattern[48];
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    const size_t patternLen = strlen(pattern);

    for (const char* found = strstr(start, pattern); found != nullptr && found < end;
         found = strstr(found + 1, pattern)) {
        const char* pos = skipJsonSpace(found + patternLen, end);
        if (pos != nullptr && pos < end && *pos == ':') {
            return skipJsonSpace(pos + 1, end);
        }
    }

    return nullptr;
}

static auto findJsonObject(const char* start, const char* end, const char* key, const char*& objectStart,
                           const char*& objectEnd) -> bool {
    const char* pos = findJsonValue(start, end, key);
    if (pos == nullptr || pos >= end || *pos != '{') {
        return false;
    }

    objectStart = pos;
    bool inString = false;
    bool escaped = false;
    int depth = 0;
    for (; pos < end; ++pos) {
        const char c = *pos;
        if (escaped) {
            escaped = false;
            continue;
        }
        if (inString && c == '\\') {
            escaped = true;
            continue;
        }
        if (c == '"') {
            inString = !inString;
            continue;
        }
        if (inString) {
            continue;
        }
        if (c == '{') {
            ++depth;
        } else if (c == '}') {
            --depth;
            if (depth == 0) {
                objectEnd = pos + 1;
                return true;
            }
        }
    }

    return false;
}

static auto parseJsonNumber(const char* start, const char* end, const char* key, double& out) -> bool {
    const char* pos = findJsonValue(start, end, key);
    if (pos == nullptr || pos >= end) {
        return false;
    }

    char* parsedEnd = nullptr;
    out = strtod(pos, &parsedEnd);
    return parsedEnd != nullptr && parsedEnd > pos && parsedEnd <= end;
}

static auto parseJsonBool(const char* start, const char* end, const char* key, bool& out) -> bool {
    const char* pos = findJsonValue(start, end, key);
    if (pos == nullptr || pos >= end) {
        return false;
    }

    if ((end - pos) >= 4 && strncmp(pos, "true", 4) == 0) {
        out = true;
        return true;
    }
    if ((end - pos) >= 5 && strncmp(pos, "false", 5) == 0) {
        out = false;
        return true;
    }
    return false;
}

static auto parseJsonString(const char* start, const char* end, const char* key, char* dest, size_t destSize) -> bool {
    const char* pos = findJsonValue(start, end, key);
    if (pos == nullptr || pos >= end || *pos != '"' || dest == nullptr || destSize == 0) {
        return false;
    }

    ++pos;
    size_t out = 0;
    bool escaped = false;
    while (pos < end && *pos != '\0') {
        const char c = *pos++;
        if (escaped) {
            if (out + 1 < destSize) {
                dest[out++] = c;
            }
            escaped = false;
            continue;
        }
        if (c == '\\') {
            escaped = true;
            continue;
        }
        if (c == '"') {
            dest[out] = '\0';
            return true;
        }
        if (out + 1 < destSize) {
            dest[out++] = c;
        }
    }

    dest[out] = '\0';
    return false;
}

static auto parseJsonEpoch(const char* start, const char* end, const char* key, uint32_t& out) -> bool {
    const char* pos = findJsonValue(start, end, key);
    if (pos == nullptr || pos >= end) {
        return false;
    }

    if (*pos == '"') {
        char text[36];
        if (!parseJsonString(start, end, key, text, sizeof(text))) {
            return false;
        }
        return parseEpochString(text, out);
    }

    char* parsedEnd = nullptr;
    const unsigned long parsed = strtoul(pos, &parsedEnd, 10);
    if (parsedEnd == nullptr || parsedEnd <= pos || parsedEnd > end || parsed == 0) {
        return false;
    }

    out = static_cast<uint32_t>(parsed);
    return true;
}

static void parseLimitObjectText(const char* start, const char* end, const char* key, Limit& limit) {
    limit = {};

    const char* objectStart = nullptr;
    const char* objectEnd = nullptr;
    if (!findJsonObject(start, end, key, objectStart, objectEnd)) {
        return;
    }

    limit.present = true;
    double utilization = 0.0;
    if (parseJsonNumber(objectStart, objectEnd, "utilization", utilization)) {
        limit.utilization = clampPercent(static_cast<float>(utilization));
    }

    uint32_t resetsAt = 0;
    if (parseJsonEpoch(objectStart, objectEnd, "resets_at", resetsAt)) {
        limit.resetsAt = resetsAt;
    }
}

static void parseExtraText(const char* start, const char* end, Snapshot& next) {
    const char* objectStart = nullptr;
    const char* objectEnd = nullptr;
    if (findJsonObject(start, end, "extra", objectStart, objectEnd)) {
        bool enabled = false;
        if (parseJsonBool(objectStart, objectEnd, "is_enabled", enabled)) {
            next.extraEnabled = enabled;
        }

        double used = 0.0;
        if (parseJsonNumber(objectStart, objectEnd, "used_credits", used)) {
            next.extraUsedCents = static_cast<uint32_t>(used);
        }

        double limit = 0.0;
        if (parseJsonNumber(objectStart, objectEnd, "monthly_credit_limit", limit)) {
            next.extraLimitCents = static_cast<uint32_t>(limit);
        }
        return;
    }

    bool enabled = false;
    if (parseJsonBool(start, end, "extra_enabled", enabled)) {
        next.extraEnabled = enabled;
    }

    double used = 0.0;
    if (parseJsonNumber(start, end, "extra_used_cents", used)) {
        next.extraUsedCents = static_cast<uint32_t>(used);
    }

    double limit = 0.0;
    if (parseJsonNumber(start, end, "extra_limit_cents", limit)) {
        next.extraLimitCents = static_cast<uint32_t>(limit);
    }
}

static auto snapshotHasData(const Snapshot& snapshot) -> bool {
    return snapshot.fiveHour.present || snapshot.sevenDay.present || snapshot.sevenDayOpus.present ||
           snapshot.sevenDaySonnet.present || snapshot.extraEnabled || snapshot.message[0] != '\0';
}

static void setErrorText(char* dest, size_t destSize, const char* message) {
    if (dest == nullptr || destSize == 0) {
        return;
    }

    copyString(dest, destSize, message);
}

static auto appendChar(char* out, size_t outSize, size_t& offset, char c) -> bool {
    if (out == nullptr || offset + 1 >= outSize) {
        return false;
    }

    out[offset++] = c;
    out[offset] = '\0';
    return true;
}

static auto appendText(char* out, size_t outSize, size_t& offset, const char* text) -> bool {
    if (out == nullptr || text == nullptr) {
        return false;
    }

    const size_t textLength = strlen(text);
    if (offset + textLength >= outSize) {
        return false;
    }

    memcpy(out + offset, text, textLength);
    offset += textLength;
    out[offset] = '\0';
    return true;
}

static auto appendFormat(char* out, size_t outSize, size_t& offset, const char* format, ...) -> bool {
    if (out == nullptr || format == nullptr || offset >= outSize) {
        return false;
    }

    va_list args;
    va_start(args, format);
    const int written = vsnprintf(out + offset, outSize - offset, format, args);
    va_end(args);

    if (written < 0 || static_cast<size_t>(written) >= (outSize - offset)) {
        return false;
    }

    offset += static_cast<size_t>(written);
    return true;
}

static auto appendJsonEscaped(char* out, size_t outSize, size_t& offset, const char* text) -> bool {
    if (!appendChar(out, outSize, offset, '"')) {
        return false;
    }

    const char* value = text == nullptr ? "" : text;
    for (size_t i = 0; value[i] != '\0'; ++i) {
        const unsigned char ch = static_cast<unsigned char>(value[i]);
        switch (ch) {
            case '"':
            case '\\':
                if (!appendChar(out, outSize, offset, '\\') || !appendChar(out, outSize, offset, static_cast<char>(ch))) {
                    return false;
                }
                break;
            case '\b':
                if (!appendText(out, outSize, offset, "\\b")) {
                    return false;
                }
                break;
            case '\f':
                if (!appendText(out, outSize, offset, "\\f")) {
                    return false;
                }
                break;
            case '\n':
                if (!appendText(out, outSize, offset, "\\n")) {
                    return false;
                }
                break;
            case '\r':
                if (!appendText(out, outSize, offset, "\\r")) {
                    return false;
                }
                break;
            case '\t':
                if (!appendText(out, outSize, offset, "\\t")) {
                    return false;
                }
                break;
            default:
                if (ch < 0x20U) {
                    if (!appendFormat(out, outSize, offset, "\\u%04x", static_cast<unsigned int>(ch))) {
                        return false;
                    }
                } else if (!appendChar(out, outSize, offset, static_cast<char>(ch))) {
                    return false;
                }
                break;
        }
    }

    return appendChar(out, outSize, offset, '"');
}

static auto appendJsonKey(char* out, size_t outSize, size_t& offset, const char* key) -> bool {
    return appendJsonEscaped(out, outSize, offset, key) && appendChar(out, outSize, offset, ':');
}

static auto appendJsonLimit(char* out, size_t outSize, size_t& offset, const char* key, const Limit& limit) -> bool {
    return appendJsonKey(out, outSize, offset, key) &&
           appendFormat(out, outSize, offset, "{\"present\":%s,\"utilization\":%.3f,\"resets_at\":%lu}",
                        limit.present ? "true" : "false", static_cast<double>(limit.utilization),
                        static_cast<unsigned long>(limit.resetsAt));
}

static void writeLimit(JsonObject target, const Limit& limit) {
    target["present"] = limit.present;
    target["utilization"] = limit.utilization;
    target["resets_at"] = limit.resetsAt;
}

static void formatPercent(const Limit& limit, char* out, size_t outSize) {
    if (!limit.present) {
        snprintf(out, outSize, "--");
        return;
    }

    snprintf(out, outSize, "%.0f%%", static_cast<double>(limit.utilization));
}

static auto epochWithOffset(uint32_t epoch) -> time_t {
    auto adjusted = static_cast<int64_t>(epoch) + (static_cast<int64_t>(g_snapshot.timezoneOffsetMinutes) * 60LL);
    if (adjusted < 0) {
        adjusted = 0;
    }

    return static_cast<time_t>(adjusted);
}

static void formatTime(uint32_t epoch, char* out, size_t outSize) {
    if (epoch == 0) {
        snprintf(out, outSize, "--:--");
        return;
    }

    time_t t = epochWithOffset(epoch);
    struct tm* timeInfo = gmtime(&t);
    if (timeInfo == nullptr) {
        snprintf(out, outSize, "--:--");
        return;
    }

    snprintf(out, outSize, "%02d:%02d", timeInfo->tm_hour, timeInfo->tm_min);
}

static void formatResetTime(const Limit& limit, char* out, size_t outSize) {
    if (!limit.present || limit.resetsAt == 0) {
        out[0] = '\0';
        return;
    }

    char resetAt[8];
    formatTime(limit.resetsAt, resetAt, sizeof(resetAt));
    snprintf(out, outSize, "RESET %s", resetAt);
}

static auto currentEpoch() -> uint32_t {
    if (g_snapshot.receivedAtEpoch == 0 || g_snapshot.receivedAtMillis == 0) {
        return 0;
    }

    return g_snapshot.receivedAtEpoch + ((millis() - g_snapshot.receivedAtMillis) / 1000UL);
}

static auto currentDynamicTickSecond() -> uint32_t { return millis() / 1000UL; }

static auto currentResetTickMinute() -> uint32_t {
    const uint32_t epoch = currentEpoch();
    return epoch == 0 ? 0 : epoch / 60UL;
}

static auto currentDeviceEpoch() -> time_t {
    const time_t now = time(nullptr);
    return now > REASONABLE_EPOCH ? now : 0;
}

static void formatDeviceClock(char* out, size_t outSize) {
    const time_t now = currentDeviceEpoch();
    if (now == 0) {
        snprintf(out, outSize, "--:--:--");
        return;
    }

    struct tm* timeInfo = localtime(&now);
    if (timeInfo == nullptr) {
        snprintf(out, outSize, "--:--:--");
        return;
    }

    snprintf(out, outSize, "%02d:%02d:%02d", timeInfo->tm_hour, timeInfo->tm_min, timeInfo->tm_sec);
}

static void formatResetCountdown(const Limit& limit, char* out, size_t outSize) {
    if (!limit.present || limit.resetsAt == 0) {
        out[0] = '\0';
        return;
    }

    const uint32_t now = currentEpoch();
    if (now == 0) {
        formatResetTime(limit, out, outSize);
        return;
    }

    if (limit.resetsAt <= now) {
        snprintf(out, outSize, "0M left");
        return;
    }

    const uint32_t remainingMinutes = ((limit.resetsAt - now) + 59UL) / 60UL;
    if (remainingMinutes < 60UL) {
        snprintf(out, outSize, "%luM left", static_cast<unsigned long>(remainingMinutes));
        return;
    }

    snprintf(out, outSize, "%luH %luM left", static_cast<unsigned long>(remainingMinutes / 60UL),
             static_cast<unsigned long>(remainingMinutes % 60UL));
}

static void formatWeeklyReset(const Limit& limit, char* out, size_t outSize) {
    if (!limit.present || limit.resetsAt == 0) {
        snprintf(out, outSize, "MON --:--");
        return;
    }

    static constexpr const char* DAYS[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    time_t t = epochWithOffset(limit.resetsAt);
    struct tm* timeInfo = gmtime(&t);
    if (timeInfo == nullptr) {
        snprintf(out, outSize, "MON --:--");
        return;
    }

    const int day = (timeInfo->tm_wday >= 0 && timeInfo->tm_wday < 7) ? timeInfo->tm_wday : 1;
    snprintf(out, outSize, "%s %02d:%02d", DAYS[day], timeInfo->tm_hour, timeInfo->tm_min);
}

static void formatFreshness(char* out, size_t outSize) {
    if (!g_snapshot.valid || g_snapshot.receivedAtMillis == 0) {
        snprintf(out, outSize, "NO PUSH");
        return;
    }

    const uint32_t ageSeconds = (millis() - g_snapshot.receivedAtMillis) / 1000UL;
    if (ageSeconds < 10UL) {
        snprintf(out, outSize, "LIVE");
        return;
    }
    if (ageSeconds < 60UL) {
        snprintf(out, outSize, "%luS AGO", static_cast<unsigned long>(ageSeconds));
        return;
    }
    if (ageSeconds < 3600UL) {
        snprintf(out, outSize, "%luM AGO", static_cast<unsigned long>(ageSeconds / 60UL));
        return;
    }

    snprintf(out, outSize, "%luH AGO", static_cast<unsigned long>(ageSeconds / 3600UL));
}

static void formatCurrentIP(char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return;
    }

    if (wifiManager == nullptr) {
        snprintf(out, outSize, "0.0.0.0");
        return;
    }

    IPAddress ip = wifiManager->getIP();
    snprintf(out, outSize, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

static auto textPixelWidth(const char* text, uint8_t textSize) -> int16_t {
    if (text == nullptr) {
        return 0;
    }

    return static_cast<int16_t>(strlen(text) * 6U * textSize);
}

static auto centeredTextX(int16_t screenW, const char* text, uint8_t textSize) -> int16_t {
    const int16_t width = textPixelWidth(text, textSize);
    if (width >= screenW) {
        return 0;
    }

    return static_cast<int16_t>((screenW - width) / 2);
}

template <size_t N>
static void fillFixedText(char (&out)[N], const char* text) {
    memset(out, ' ', N - 1);
    out[N - 1] = '\0';
    if (text == nullptr) {
        return;
    }

    const size_t maxCopy = N - 1;
    const size_t textLength = strlen(text);
    const size_t copyLength = textLength < maxCopy ? textLength : maxCopy;
    memcpy(&out[maxCopy - copyLength], text, copyLength);
}

static void drawTextAt(Arduino_GFX* gfx, int16_t x, int16_t y, const char* text, uint8_t textSize, uint16_t fgColor,
                       uint16_t bgColor) {
    if (gfx == nullptr || text == nullptr) {
        return;
    }

    gfx->setTextSize(textSize);
    gfx->setTextColor(fgColor, bgColor);
    gfx->setCursor(x, y);
    gfx->print(text);
    yield();
}

template <size_t N>
static void drawFixedTextDiffRight(int16_t rightX, int16_t y, const char* text, uint8_t textSize, uint16_t fgColor,
                                   uint16_t bgColor, char (&previous)[N]) {
    Arduino_GFX* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    char next[N];
    fillFixedText(next, text);

    const int16_t charWidth = static_cast<int16_t>(6 * textSize);
    const int16_t startX = static_cast<int16_t>(rightX - static_cast<int16_t>((N - 1) * charWidth));

    for (size_t i = 0; i < (N - 1); ++i) {
        if (previous[i] == next[i]) {
            continue;
        }

        const int16_t x = static_cast<int16_t>(startX + static_cast<int16_t>(i * charWidth));
        char glyph[2] = {next[i], '\0'};
        drawTextAt(gfx, x, y, glyph, textSize, fgColor, bgColor);
    }

    memcpy(previous, next, N);
}

static void resetLayoutBDiffCache() {
    memset(g_layoutBClockText, '\0', sizeof(g_layoutBClockText));
    memset(g_layoutBFreshnessText, '\0', sizeof(g_layoutBFreshnessText));
    memset(g_layoutBResetText, '\0', sizeof(g_layoutBResetText));
    memset(g_layoutBSessionPctText, '\0', sizeof(g_layoutBSessionPctText));
    memset(g_layoutBSevenDayPctText, '\0', sizeof(g_layoutBSevenDayPctText));
    memset(g_layoutBSonnetPctText, '\0', sizeof(g_layoutBSonnetPctText));
    memset(g_layoutBLargePercentText, '\0', sizeof(g_layoutBLargePercentText));
}

static void drawTextRight(Arduino_GFX* gfx, int16_t rightX, int16_t y, const char* text, uint8_t textSize, uint16_t fgColor,
                          uint16_t bgColor) {
    drawTextAt(gfx, static_cast<int16_t>(rightX - textPixelWidth(text, textSize)), y, text, textSize, fgColor, bgColor);
}

static void drawTextCenteredAt(Arduino_GFX* gfx, int16_t centerX, int16_t y, const char* text, uint8_t textSize, uint16_t fgColor,
                               uint16_t bgColor) {
    drawTextAt(gfx, static_cast<int16_t>(centerX - (textPixelWidth(text, textSize) / 2)), y, text, textSize, fgColor,
               bgColor);
}

static auto largePercentCharWidth(char ch) -> int16_t {
    (void)ch;
    return ClaudeNumericGlyphs::WIDTH;
}

static auto largePercentWidth(const char* text) -> int16_t {
    if (text == nullptr) {
        return 0;
    }

    int16_t width = 0;
    const size_t length = strlen(text);
    for (size_t i = 0; i < length; ++i) {
        width = static_cast<int16_t>(width + largePercentCharWidth(text[i]));
        if ((i + 1) < length) {
            width = static_cast<int16_t>(width + ClaudeNumericGlyphs::SPACING);
        }
    }

    return width;
}

static void loadProgmemRgb565Row(const uint16_t* src, int16_t width) {
    if (src == nullptr || width <= 0) {
        return;
    }

    int16_t col = 0;
    for (; (col + 1) < width; col += 2) {
        const uint32_t packed = pgm_read_dword_unaligned(src + col);
        g_petLineBuf[static_cast<size_t>(col)] = static_cast<uint16_t>(packed & 0xFFFFU);
        g_petLineBuf[static_cast<size_t>(col + 1)] = static_cast<uint16_t>((packed >> 16U) & 0xFFFFU);
    }

    if (col < width) {
        g_petLineBuf[static_cast<size_t>(col)] = pgm_read_word_unaligned(src + col);
    }
}

static void drawLargePercentCharCell(Arduino_GFX* gfx, int16_t x, int16_t y, char ch) {
    if (gfx == nullptr) {
        return;
    }

    auto* tft = reinterpret_cast<Arduino_TFT*>(gfx);
    if (tft == nullptr) {
        return;
    }

    const uint16_t* glyph = ClaudeNumericGlyphs::glyphData(ch);
    if (glyph == nullptr) {
        gfx->fillRect(x, y, ClaudeNumericGlyphs::WIDTH, ClaudeNumericGlyphs::HEIGHT, LCD_CLAUDE_PANEL);
        if (ClaudeNumericGlyphs::SPACING > 0) {
            gfx->fillRect(static_cast<int16_t>(x + ClaudeNumericGlyphs::WIDTH), y, ClaudeNumericGlyphs::SPACING,
                          ClaudeNumericGlyphs::HEIGHT, LCD_CLAUDE_PANEL);
        }
        yield();
        return;
    }

    for (int16_t row = 0; row < ClaudeNumericGlyphs::HEIGHT; ++row) {
        const int32_t rowOffset = static_cast<int32_t>(row) * static_cast<int32_t>(ClaudeNumericGlyphs::WIDTH);
        loadProgmemRgb565Row(&glyph[rowOffset], ClaudeNumericGlyphs::WIDTH);

        tft->startWrite();
        tft->writeAddrWindow(x, static_cast<int16_t>(y + row), ClaudeNumericGlyphs::WIDTH, 1);
        tft->writePixels(g_petLineBuf.data(), ClaudeNumericGlyphs::WIDTH);
        tft->endWrite();

        if ((row & 0x3) == 0x3) {
            yield();
        }
    }

    if (ClaudeNumericGlyphs::SPACING > 0) {
        gfx->fillRect(static_cast<int16_t>(x + ClaudeNumericGlyphs::WIDTH), y, ClaudeNumericGlyphs::SPACING,
                      ClaudeNumericGlyphs::HEIGHT, LCD_CLAUDE_PANEL);
    }
    yield();
}

template <size_t N>
static void drawLargePercentDiffRight(Arduino_GFX* gfx, int16_t rightX, int16_t y, const char* text,
                                      char (&previous)[N]) {
    if (gfx == nullptr) {
        return;
    }

    char next[N];
    fillFixedText(next, text);

    const int16_t slotWidth =
        static_cast<int16_t>(ClaudeNumericGlyphs::WIDTH + ClaudeNumericGlyphs::SPACING);
    const int16_t totalWidth =
        static_cast<int16_t>(((N - 1) * ClaudeNumericGlyphs::WIDTH) + ((N - 2) * ClaudeNumericGlyphs::SPACING));
    const int16_t startX = static_cast<int16_t>(rightX - totalWidth);

    for (size_t i = 0; i < (N - 1); ++i) {
        if (previous[i] == next[i]) {
            continue;
        }

        const int16_t x = static_cast<int16_t>(startX + static_cast<int16_t>(i * slotWidth));
        drawLargePercentCharCell(gfx, x, y, next[i]);
    }

    memcpy(previous, next, N);
}

static void drawLargePercentTextRight(Arduino_GFX* gfx, int16_t rightX, int16_t y, const char* text, uint16_t color) {
    (void)gfx;
    (void)color;
    if (text == nullptr) {
        return;
    }

    copyString(g_numberRenderText, sizeof(g_numberRenderText), text);
    g_numberRenderX = static_cast<int16_t>(rightX - largePercentWidth(text));
    g_numberRenderY = y;
    g_numberRenderRow = 0;
    g_numberRenderCharIndex = 0;
    g_numberRenderActive = g_numberRenderText[0] != '\0';
}

static void drawPetImage(Arduino_GFX* gfx, int16_t x, int16_t y) {
    if (gfx == nullptr) {
        return;
    }

    g_petRenderX = x;
    g_petRenderY = y;
    g_petRenderRow = 0;
    g_petRenderActive = true;
}

static void tickPetRender(Arduino_GFX* gfx) {
    if (!g_petRenderActive || gfx == nullptr) {
        return;
    }

    auto* tft = reinterpret_cast<Arduino_TFT*>(gfx);
    if (tft == nullptr) {
        g_petRenderActive = false;
        g_petRenderRow = 0;
        return;
    }

    for (uint8_t rowsDrawn = 0; rowsDrawn < CLAUDE_PET_ROWS_PER_TICK && g_petRenderRow < ClaudePetBitmap::HEIGHT;
         ++rowsDrawn, ++g_petRenderRow) {
        const int32_t rowOffset = static_cast<int32_t>(g_petRenderRow) * static_cast<int32_t>(ClaudePetBitmap::WIDTH);
        loadProgmemRgb565Row(&ClaudePetBitmap::DATA[rowOffset], ClaudePetBitmap::WIDTH);

        tft->startWrite();
        tft->writeAddrWindow(g_petRenderX, static_cast<int16_t>(g_petRenderY + g_petRenderRow), ClaudePetBitmap::WIDTH,
                             1);
        tft->writePixels(g_petLineBuf.data(), ClaudePetBitmap::WIDTH);
        tft->endWrite();
    }

    if (g_petRenderRow >= ClaudePetBitmap::HEIGHT) {
        g_petRenderActive = false;
        g_petRenderRow = 0;
    }

    yield();
}

static void tickNumberRender(Arduino_GFX* gfx) {
    if (!g_numberRenderActive || gfx == nullptr) {
        return;
    }

    auto* tft = reinterpret_cast<Arduino_TFT*>(gfx);
    if (tft == nullptr) {
        g_numberRenderActive = false;
        g_numberRenderRow = 0;
        g_numberRenderCharIndex = 0;
        g_numberRenderText[0] = '\0';
        return;
    }

    int16_t cursorX = g_numberRenderX;
    for (uint8_t i = 0; i < g_numberRenderCharIndex; ++i) {
        cursorX = static_cast<int16_t>(cursorX + largePercentCharWidth(g_numberRenderText[i]) +
                                       ClaudeNumericGlyphs::SPACING);
    }

    const char currentChar = g_numberRenderText[g_numberRenderCharIndex];
    if (currentChar == '\0') {
        g_numberRenderActive = false;
        g_numberRenderRow = 0;
        g_numberRenderCharIndex = 0;
        return;
    }

    const uint16_t* glyph = ClaudeNumericGlyphs::glyphData(currentChar);
    if (glyph == nullptr) {
        ++g_numberRenderCharIndex;
        g_numberRenderRow = 0;
        return;
    }

    for (uint8_t rowsDrawn = 0;
         rowsDrawn < CLAUDE_NUMBER_ROWS_PER_TICK && g_numberRenderRow < ClaudeNumericGlyphs::HEIGHT;
         ++rowsDrawn, ++g_numberRenderRow) {
        const int32_t rowOffset =
            static_cast<int32_t>(g_numberRenderRow) * static_cast<int32_t>(ClaudeNumericGlyphs::WIDTH);
        loadProgmemRgb565Row(&glyph[rowOffset], ClaudeNumericGlyphs::WIDTH);

        tft->startWrite();
        tft->writeAddrWindow(cursorX, static_cast<int16_t>(g_numberRenderY + g_numberRenderRow),
                             ClaudeNumericGlyphs::WIDTH, 1);
        tft->writePixels(g_petLineBuf.data(), ClaudeNumericGlyphs::WIDTH);
        tft->endWrite();
    }

    if (g_numberRenderRow >= ClaudeNumericGlyphs::HEIGHT) {
        ++g_numberRenderCharIndex;
        g_numberRenderRow = 0;
        if (g_numberRenderText[g_numberRenderCharIndex] == '\0') {
            g_numberRenderActive = false;
            g_numberRenderCharIndex = 0;
        }
    }

    yield();
}

static void drawFrame(Arduino_GFX* gfx) {
    gfx->fillScreen(LCD_CLAUDE_BG);
    yield();
    gfx->fillRoundRect(10, 10, 220, 220, 8, LCD_CLAUDE_PANEL);
    yield();
    gfx->drawRoundRect(10, 10, 220, 220, 8, LCD_CLAUDE_PANEL_EDGE);
    yield();
}

static auto textPixelHeight(uint8_t textSize) -> int16_t { return static_cast<int16_t>((8 * textSize) + 2); }

static void fillPanelRect(Arduino_GFX* gfx, int16_t x, int16_t y, int16_t w, int16_t h) {
    if (gfx == nullptr || w <= 0 || h <= 0) {
        return;
    }

    gfx->fillRect(x, y, w, h, LCD_CLAUDE_PANEL);
}

static void clearRightTextArea(Arduino_GFX* gfx, int16_t rightX, int16_t y, const char* maxText, uint8_t textSize,
                               int16_t padX = 2, int16_t padY = 1) {
    if (maxText == nullptr) {
        return;
    }

    const int16_t width = textPixelWidth(maxText, textSize);
    const int16_t height = textPixelHeight(textSize);
    const int16_t left = static_cast<int16_t>(rightX - width - padX);
    fillPanelRect(gfx, left, static_cast<int16_t>(y - padY), static_cast<int16_t>(width + (padX * 2)),
                  static_cast<int16_t>(height + (padY * 2)));
}

static void clearLargePercentArea(Arduino_GFX* gfx, int16_t rightX, int16_t y) {
    const int16_t width = largePercentWidth("100%");
    const int16_t left = static_cast<int16_t>(rightX - width - 2);
    fillPanelRect(gfx, left, static_cast<int16_t>(y - 1), static_cast<int16_t>(width + 4),
                  static_cast<int16_t>(ClaudeNumericGlyphs::HEIGHT + 2));
}

static void drawProgressBar(Arduino_GFX* gfx, int16_t x, int16_t y, int16_t w, int16_t h, const Limit& limit,
                            uint16_t fillColor) {
    const int16_t radius = static_cast<int16_t>(h / 2);
    gfx->fillRoundRect(x, y, w, h, radius, LCD_CLAUDE_BAR_BG);
    gfx->drawRoundRect(x, y, w, h, radius, LCD_CLAUDE_BAR_EDGE);
    yield();

    if (!limit.present) {
        return;
    }

    const float percent = clampPercent(limit.utilization);
    const int16_t fillInset = h >= 8 ? 1 : 0;
    const int16_t fillX = static_cast<int16_t>(x + fillInset);
    const int16_t fillY = static_cast<int16_t>(y + fillInset);
    const int16_t fillH = static_cast<int16_t>(h - (fillInset * 2));
    const int16_t fillTrackW = static_cast<int16_t>(w - (fillInset * 2));
    const auto fillW = static_cast<int16_t>((static_cast<float>(fillTrackW) * percent) / 100.0F);
    if (fillW <= 0 || fillH <= 0 || fillTrackW <= 0) {
        return;
    }

    if (fillW >= fillH) {
        gfx->fillRoundRect(fillX, fillY, fillW, fillH, static_cast<int16_t>(fillH / 2), fillColor);
    } else {
        gfx->fillRect(fillX, fillY, fillW, fillH, fillColor);
    }
    yield();
    if (fillW > 8 && h > 14) {
        gfx->fillRoundRect(static_cast<int16_t>(fillX + 3), static_cast<int16_t>(fillY + 3),
                           static_cast<int16_t>(fillW - 6), 3, 1, rgb565(0xF0, 0xA0, 0x84));
        yield();
    }
}

static auto currentLayout() -> char {
    return LCD_CLAUDE_FIXED_LAYOUT;
}

static void drawProgressRing(Arduino_GFX* gfx, int16_t cx, int16_t cy, int16_t radius, int16_t thickness,
                             const Limit& limit, uint16_t fillColor) {
    const int16_t ringRadius = static_cast<int16_t>(thickness / 2);
    gfx->fillCircle(cx, cy, static_cast<int16_t>(radius + ringRadius), LCD_CLAUDE_RING_BG);
    gfx->fillCircle(cx, cy, static_cast<int16_t>(radius - ringRadius), LCD_CLAUDE_SOFT);

    if (!limit.present) {
        return;
    }

    const float percent = clampPercent(limit.utilization);
    const int16_t segments = 120;
    const int16_t filledSegments = static_cast<int16_t>((static_cast<float>(segments) * percent) / 100.0F);
    static constexpr float DEG_TO_RAD_F = 3.14159265F / 180.0F;
    for (int16_t i = 0; i < filledSegments; ++i) {
        const float angle = (-90.0F + ((360.0F * static_cast<float>(i)) / static_cast<float>(segments))) *
                            DEG_TO_RAD_F;
        const int16_t x = static_cast<int16_t>(roundf(static_cast<float>(cx) + (cosf(angle) * radius)));
        const int16_t y = static_cast<int16_t>(roundf(static_cast<float>(cy) + (sinf(angle) * radius)));
        gfx->fillCircle(x, y, ringRadius, fillColor);
        if ((i % 16) == 15) {
            yield();
        }
    }
}

static void drawLargePercentRight(Arduino_GFX* gfx, int16_t rightX, int16_t y, const Limit& limit) {
    char percent[8];
    formatPercent(limit, percent, sizeof(percent));
    drawLargePercentTextRight(gfx, rightX, y, percent, LCD_CLAUDE_TEXT);
}

static void drawWaitingScreen(Arduino_GFX* gfx, int16_t screenW) {
    drawFrame(gfx);
    drawTextAt(gfx, 22, 34, "CLAUDE", 2, LCD_CLAUDE_TERRACOTTA, LCD_CLAUDE_PANEL);
    drawTextRight(gfx, 218, 34, currentLayout() == 'A' ? "LAYOUT A" : currentLayout() == 'B' ? "LAYOUT B" : "LAYOUT C",
                  1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_PANEL);
    drawPetImage(gfx, LCD_CLAUDE_IMAGE_X, LCD_CLAUDE_IMAGE_Y_WAITING);
    drawTextRight(gfx, 216, 60, "SESSION", 1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_PANEL);
    drawTextRight(gfx, 216, 84, "--%", 5, LCD_CLAUDE_TEXT, LCD_CLAUDE_PANEL);
    drawTextRight(gfx, 216, 152, "WAITING", 2, LCD_CLAUDE_TERRACOTTA, LCD_CLAUDE_PANEL);
    drawProgressBar(gfx, 22, 193, 196, 14, g_snapshot.fiveHour, LCD_CLAUDE_TERRACOTTA);

    char ipAddress[16];
    char ipLine[20];
    formatCurrentIP(ipAddress, sizeof(ipAddress));
    snprintf(ipLine, sizeof(ipLine), "IP %s", ipAddress);
    drawTextAt(gfx, centeredTextX(screenW, ipLine, 1), 222, ipLine, 1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_PANEL);
}

static void drawLayoutA(Arduino_GFX* gfx) {
    char resetText[18];
    char sevenDayPct[8];
    char weeklyReset[14];
    char freshness[12];
    formatResetCountdown(g_snapshot.fiveHour, resetText, sizeof(resetText));
    formatPercent(g_snapshot.sevenDay, sevenDayPct, sizeof(sevenDayPct));
    formatWeeklyReset(g_snapshot.sevenDay, weeklyReset, sizeof(weeklyReset));
    formatFreshness(freshness, sizeof(freshness));

    drawFrame(gfx);
    drawTextAt(gfx, 22, 26, "CLAUDE", 2, LCD_CLAUDE_TERRACOTTA, LCD_CLAUDE_PANEL);
    drawTextRight(gfx, 218, 28, freshness, 1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_PANEL);
    drawPetImage(gfx, LCD_CLAUDE_IMAGE_X, LCD_CLAUDE_IMAGE_Y_A);
    drawTextRight(gfx, 216, 58, "SESSION", 1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_PANEL);
    drawLargePercentRight(gfx, 216, 82, g_snapshot.fiveHour);
    drawTextRight(gfx, 216, 148, resetText, 2, LCD_CLAUDE_TERRACOTTA, LCD_CLAUDE_PANEL);
    drawProgressBar(gfx, 22, 193, 196, 14, g_snapshot.fiveHour, LCD_CLAUDE_TERRACOTTA);

    char weeklyLine[16];
    snprintf(weeklyLine, sizeof(weeklyLine), "7D %s", sevenDayPct);
    drawTextAt(gfx, 22, 222, weeklyLine, 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL);
    drawTextRight(gfx, 218, 222, weeklyReset, 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL);
}

static void drawLayoutBStatic(Arduino_GFX* gfx) {
    drawFrame(gfx);
    drawTextAt(gfx, 22, 26, "LIMITS", 2, LCD_CLAUDE_TERRACOTTA, LCD_CLAUDE_PANEL);
    drawTextRight(gfx, 216, 68, "SESSION", 1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_PANEL);
    drawTextAt(gfx, 22, 164, "SESSION", 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL);
    drawTextAt(gfx, 22, 185, "7D ALL", 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL);
    drawTextAt(gfx, 22, 206, "7D SONNET", 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL);
    drawPetImage(gfx, LCD_CLAUDE_IMAGE_X, LCD_CLAUDE_IMAGE_Y_B);
}

static void drawLayoutBHeaderDynamic(Arduino_GFX* gfx) {
    (void)gfx;
    char currentTime[10];
    char freshness[12];
    formatDeviceClock(currentTime, sizeof(currentTime));
    formatFreshness(freshness, sizeof(freshness));

    drawFixedTextDiffRight(218, 24, currentTime, 2, LCD_CLAUDE_TEXT, LCD_CLAUDE_PANEL, g_layoutBClockText);
    drawFixedTextDiffRight(218, 42, freshness, 1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_PANEL, g_layoutBFreshnessText);
}

static void drawLayoutBResetDynamic(Arduino_GFX* gfx) {
    (void)gfx;
    char resetText[18];
    formatResetCountdown(g_snapshot.fiveHour, resetText, sizeof(resetText));
    drawFixedTextDiffRight(216, 146, resetText, 1, LCD_CLAUDE_TERRACOTTA, LCD_CLAUDE_PANEL, g_layoutBResetText);
}

static void drawLayoutBUsageDynamic(Arduino_GFX* gfx) {
    char sessionPct[8];
    char sevenDayPct[8];
    char sonnetPct[8];
    formatPercent(g_snapshot.fiveHour, sessionPct, sizeof(sessionPct));
    formatPercent(g_snapshot.sevenDay, sevenDayPct, sizeof(sevenDayPct));
    formatPercent(g_snapshot.sevenDaySonnet, sonnetPct, sizeof(sonnetPct));

    drawLargePercentDiffRight(gfx, 218, 88, sessionPct, g_layoutBLargePercentText);
    drawLayoutBResetDynamic(gfx);

    drawFixedTextDiffRight(218, 164, sessionPct, 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL, g_layoutBSessionPctText);
    drawProgressBar(gfx, 22, 172, 196, 8, g_snapshot.fiveHour, LCD_CLAUDE_TERRACOTTA);

    drawFixedTextDiffRight(218, 185, sevenDayPct, 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL, g_layoutBSevenDayPctText);
    drawProgressBar(gfx, 22, 193, 196, 8, g_snapshot.sevenDay, LCD_CLAUDE_OK);

    drawFixedTextDiffRight(218, 206, sonnetPct, 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL, g_layoutBSonnetPctText);
    drawProgressBar(gfx, 22, 214, 196, 8, g_snapshot.sevenDaySonnet, LCD_CLAUDE_TAUPE);
}

static void drawLayoutBDynamic(Arduino_GFX* gfx) {
    drawLayoutBHeaderDynamic(gfx);
    drawLayoutBUsageDynamic(gfx);
}

static void drawLayoutB(Arduino_GFX* gfx) {
    drawLayoutBStatic(gfx);
    drawLayoutBDynamic(gfx);
}

static void drawLayoutC(Arduino_GFX* gfx) {
    char resetText[18];
    char sevenDayPct[8];
    char weeklyReset[14];
    char freshness[12];
    formatResetCountdown(g_snapshot.fiveHour, resetText, sizeof(resetText));
    formatPercent(g_snapshot.sevenDay, sevenDayPct, sizeof(sevenDayPct));
    formatWeeklyReset(g_snapshot.sevenDay, weeklyReset, sizeof(weeklyReset));
    formatFreshness(freshness, sizeof(freshness));

    drawFrame(gfx);
    drawTextAt(gfx, 22, 26, "USAGE", 2, LCD_CLAUDE_TERRACOTTA, LCD_CLAUDE_PANEL);
    drawTextRight(gfx, 218, 28, freshness, 1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_PANEL);

    drawProgressRing(gfx, 54, 52, 20, 5, g_snapshot.sevenDay, LCD_CLAUDE_OK);
    drawTextCenteredAt(gfx, 54, 43, "7D", 1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_SOFT);
    drawTextCenteredAt(gfx, 54, 57, sevenDayPct, 1, LCD_CLAUDE_TEXT, LCD_CLAUDE_SOFT);

    drawPetImage(gfx, LCD_CLAUDE_IMAGE_X, LCD_CLAUDE_IMAGE_Y_C);

    drawProgressRing(gfx, 176, 108, 45, 7, g_snapshot.fiveHour, LCD_CLAUDE_TERRACOTTA);
    drawTextCenteredAt(gfx, 176, 83, "SESSION", 1, LCD_CLAUDE_TAUPE, LCD_CLAUDE_SOFT);
    char fiveHourPct[8];
    formatPercent(g_snapshot.fiveHour, fiveHourPct, sizeof(fiveHourPct));
    drawTextCenteredAt(gfx, 176, 101, fiveHourPct, 3, LCD_CLAUDE_TEXT, LCD_CLAUDE_SOFT);
    const char* resetDetail = strncmp(resetText, "RESET ", 6) == 0 ? resetText + 6 : resetText;
    drawTextCenteredAt(gfx, 176, 134, resetDetail, 1, LCD_CLAUDE_TERRACOTTA, LCD_CLAUDE_SOFT);

    drawProgressBar(gfx, 22, 197, 196, 12, g_snapshot.fiveHour, LCD_CLAUDE_TERRACOTTA);
    drawTextAt(gfx, 22, 222, resetText, 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL);
    drawTextRight(gfx, 218, 222, weeklyReset, 1, LCD_CLAUDE_SUBTEXT, LCD_CLAUDE_PANEL);
}

}  // namespace

auto updateFromJsonText(const char* json, char* error, size_t errorSize) -> bool {
    if (json == nullptr || json[0] == '\0') {
        setErrorText(error, errorSize, "Expected a JSON object");
        return false;
    }

    const char* end = json + strlen(json);
    const char* root = skipJsonSpace(json, end);
    if (root == nullptr || root >= end || *root != '{') {
        setErrorText(error, errorSize, "Expected a JSON object");
        return false;
    }

    Snapshot next;
    parseLimitObjectText(root, end, "five_hour", next.fiveHour);
    parseLimitObjectText(root, end, "seven_day", next.sevenDay);
    parseLimitObjectText(root, end, "seven_day_opus", next.sevenDayOpus);
    parseLimitObjectText(root, end, "seven_day_sonnet", next.sevenDaySonnet);
    parseExtraText(root, end, next);

    if (!parseJsonString(root, end, "org_uuid", next.orgUuid, sizeof(next.orgUuid))) {
        parseJsonString(root, end, "organization_uuid", next.orgUuid, sizeof(next.orgUuid));
    }
    if (!parseJsonString(root, end, "source", next.source, sizeof(next.source))) {
        copyString(next.source, sizeof(next.source), "companion");
    }
    parseJsonString(root, end, "message", next.message, sizeof(next.message));

    double timezoneOffset = 0.0;
    if (parseJsonNumber(root, end, "timezone_offset_minutes", timezoneOffset) ||
        parseJsonNumber(root, end, "tz_offset_minutes", timezoneOffset)) {
        next.timezoneOffsetMinutes = static_cast<int16_t>(timezoneOffset);
    }

    next.receivedAtMillis = millis();
    time_t now = time(nullptr);
    if (now > REASONABLE_EPOCH) {
        next.receivedAtEpoch = static_cast<uint32_t>(now);
    } else {
        uint32_t pushedAt = 0;
        if (parseJsonEpoch(root, end, "fetched_at_epoch", pushedAt) || parseJsonEpoch(root, end, "fetched_at", pushedAt) ||
            parseJsonEpoch(root, end, "current_time", pushedAt)) {
            next.receivedAtEpoch = pushedAt;
        }
    }

    next.valid = snapshotHasData(next);
    if (!next.valid) {
        setErrorText(error, errorSize, "Payload did not include Claude usage fields");
        return false;
    }

    g_snapshot = next;
    g_lastHeaderTickSecond = currentDynamicTickSecond();
    g_lastResetTickMinute = currentResetTickMinute();
    resetLayoutBDiffCache();
    requestRedraw();
    Logger::info("Claude usage snapshot updated", TAG);

    return true;
}

auto updateFromJson(JsonVariantConst root, String& error) -> bool {
    if (root.isNull() || !root.is<JsonObjectConst>()) {
        error = "Expected a JSON object";
        return false;
    }

    Snapshot next;
    parseLimitObject(root["five_hour"], next.fiveHour);
    parseLimitObject(root["seven_day"], next.sevenDay);
    parseLimitObject(root["seven_day_opus"], next.sevenDayOpus);
    parseLimitObject(root["seven_day_sonnet"], next.sevenDaySonnet);
    parseExtra(root, next);

    const char* orgUuid = root["org_uuid"] | "";
    if (orgUuid[0] == '\0') {
        orgUuid = root["organization_uuid"] | "";
    }
    copyString(next.orgUuid, sizeof(next.orgUuid), orgUuid);
    copyString(next.source, sizeof(next.source), root["source"] | "companion");
    copyString(next.message, sizeof(next.message), root["message"] | "");
    if (!root["timezone_offset_minutes"].isNull()) {
        next.timezoneOffsetMinutes = root["timezone_offset_minutes"].as<int16_t>();
    } else if (!root["tz_offset_minutes"].isNull()) {
        next.timezoneOffsetMinutes = root["tz_offset_minutes"].as<int16_t>();
    }

    next.receivedAtMillis = millis();
    time_t now = time(nullptr);
    if (now > REASONABLE_EPOCH) {
        next.receivedAtEpoch = static_cast<uint32_t>(now);
    } else {
        uint32_t pushedAt = 0;
        if (parseEpoch(root["fetched_at_epoch"], pushedAt) || parseEpoch(root["fetched_at"], pushedAt) ||
            parseEpoch(root["current_time"], pushedAt)) {
            next.receivedAtEpoch = pushedAt;
        }
    }

    next.valid = snapshotHasData(next);
    if (!next.valid) {
        error = "Payload did not include Claude usage fields";
        return false;
    }

    g_snapshot = next;
    Logger::info("Claude usage snapshot updated", TAG);

    return true;
}

void writeJson(JsonDocument& doc) {
    doc["valid"] = g_snapshot.valid;
    doc["source"] = g_snapshot.source;
    doc["org_uuid"] = g_snapshot.orgUuid;
    doc["message"] = g_snapshot.message;
    doc["received_at_epoch"] = g_snapshot.receivedAtEpoch;
    doc["received_at_millis"] = g_snapshot.receivedAtMillis;
    doc["timezone_offset_minutes"] = g_snapshot.timezoneOffsetMinutes;
    doc["age_seconds"] = g_snapshot.receivedAtMillis == 0 ? 0 : (millis() - g_snapshot.receivedAtMillis) / 1000UL;
    char layoutText[2] = {currentLayout(), '\0'};
    doc["display_layout"] = layoutText;
    doc["pet_rotation"] = "disabled";

    JsonObject fiveHour = doc["five_hour"].to<JsonObject>();
    writeLimit(fiveHour, g_snapshot.fiveHour);
    JsonObject sevenDay = doc["seven_day"].to<JsonObject>();
    writeLimit(sevenDay, g_snapshot.sevenDay);
    JsonObject sevenDayOpus = doc["seven_day_opus"].to<JsonObject>();
    writeLimit(sevenDayOpus, g_snapshot.sevenDayOpus);
    JsonObject sevenDaySonnet = doc["seven_day_sonnet"].to<JsonObject>();
    writeLimit(sevenDaySonnet, g_snapshot.sevenDaySonnet);

    doc["extra_enabled"] = g_snapshot.extraEnabled;
    doc["extra_used_cents"] = g_snapshot.extraUsedCents;
    doc["extra_limit_cents"] = g_snapshot.extraLimitCents;
}

size_t writeJson(char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return 0;
    }

    out[0] = '\0';
    size_t offset = 0;
    char layoutText[2] = {currentLayout(), '\0'};
    const unsigned long ageSeconds =
        g_snapshot.receivedAtMillis == 0 ? 0UL : static_cast<unsigned long>((millis() - g_snapshot.receivedAtMillis) / 1000UL);

    if (!appendChar(out, outSize, offset, '{') ||
        !appendJsonKey(out, outSize, offset, "valid") ||
        !appendText(out, outSize, offset, g_snapshot.valid ? "true" : "false") ||
        !appendChar(out, outSize, offset, ',') ||
        !appendJsonKey(out, outSize, offset, "source") ||
        !appendJsonEscaped(out, outSize, offset, g_snapshot.source) ||
        !appendChar(out, outSize, offset, ',') ||
        !appendJsonKey(out, outSize, offset, "org_uuid") ||
        !appendJsonEscaped(out, outSize, offset, g_snapshot.orgUuid) ||
        !appendChar(out, outSize, offset, ',') ||
        !appendJsonKey(out, outSize, offset, "message") ||
        !appendJsonEscaped(out, outSize, offset, g_snapshot.message) ||
        !appendChar(out, outSize, offset, ',') ||
        !appendFormat(out, outSize, offset, "\"received_at_epoch\":%lu,\"received_at_millis\":%lu,"
                                             "\"timezone_offset_minutes\":%d,\"age_seconds\":%lu,",
                      static_cast<unsigned long>(g_snapshot.receivedAtEpoch),
                      static_cast<unsigned long>(g_snapshot.receivedAtMillis),
                      static_cast<int>(g_snapshot.timezoneOffsetMinutes), ageSeconds) ||
        !appendJsonKey(out, outSize, offset, "display_layout") ||
        !appendJsonEscaped(out, outSize, offset, layoutText) ||
        !appendChar(out, outSize, offset, ',') ||
        !appendJsonKey(out, outSize, offset, "pet_rotation") ||
        !appendJsonEscaped(out, outSize, offset, "disabled") ||
        !appendChar(out, outSize, offset, ',') ||
        !appendJsonLimit(out, outSize, offset, "five_hour", g_snapshot.fiveHour) ||
        !appendChar(out, outSize, offset, ',') ||
        !appendJsonLimit(out, outSize, offset, "seven_day", g_snapshot.sevenDay) ||
        !appendChar(out, outSize, offset, ',') ||
        !appendJsonLimit(out, outSize, offset, "seven_day_opus", g_snapshot.sevenDayOpus) ||
        !appendChar(out, outSize, offset, ',') ||
        !appendJsonLimit(out, outSize, offset, "seven_day_sonnet", g_snapshot.sevenDaySonnet) ||
        !appendFormat(out, outSize, offset, ",\"extra_enabled\":%s,\"extra_used_cents\":%lu,\"extra_limit_cents\":%lu}",
                      g_snapshot.extraEnabled ? "true" : "false",
                      static_cast<unsigned long>(g_snapshot.extraUsedCents),
                      static_cast<unsigned long>(g_snapshot.extraLimitCents))) {
        out[0] = '\0';
        return 0;
    }

    return offset;
}

void clear() {
    g_snapshot = {};
    g_lastHeaderTickSecond = 0;
    g_lastResetTickMinute = 0;
    resetLayoutBDiffCache();
    g_screenDrawn = false;
    g_lastRenderHadValidSnapshot = false;
    g_lastRenderLayout = '\0';
    g_petRenderActive = false;
    g_petRenderRow = 0;
    g_numberRenderActive = false;
    g_numberRenderRow = 0;
    g_numberRenderCharIndex = 0;
    g_numberRenderText[0] = '\0';
    requestRedraw();
    Logger::info("Claude usage snapshot cleared", TAG);
}

void draw() {
    Arduino_GFX* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    DisplayManager::suspendStartupScreen();

    g_redrawRequested = false;
    g_screenDrawn = true;
    g_lastHeaderTickSecond = currentDynamicTickSecond();
    g_lastResetTickMinute = currentResetTickMinute();
    resetLayoutBDiffCache();
    g_lastRenderHadValidSnapshot = g_snapshot.valid;
    g_lastRenderLayout = currentLayout();
    g_petRenderActive = false;
    g_petRenderRow = 0;
    g_numberRenderActive = false;
    g_numberRenderRow = 0;
    g_numberRenderCharIndex = 0;
    g_numberRenderText[0] = '\0';

    if (!g_snapshot.valid) {
        drawWaitingScreen(gfx, gfx->width());
        return;
    }

    switch (currentLayout()) {
        case 'B':
            drawLayoutB(gfx);
            return;
        case 'C':
            drawLayoutC(gfx);
            return;
        case 'A':
        default:
            drawLayoutA(gfx);
            return;
    }
}

void requestRedraw() {
    g_redrawRequested = true;
    g_redrawDueMs = millis() + CLAUDE_USAGE_REDRAW_DEFER_MS;
}

static auto canPartialRedraw() -> bool {
    return g_screenDrawn && g_lastRenderHadValidSnapshot && g_snapshot.valid && g_lastRenderLayout == 'B' &&
           currentLayout() == 'B';
}

static void resetDynamicRenderState() {
    g_petRenderActive = false;
    g_petRenderRow = 0;
    g_numberRenderActive = false;
    g_numberRenderRow = 0;
    g_numberRenderCharIndex = 0;
    g_numberRenderText[0] = '\0';
}

static void redrawUsageDynamicOnly() {
    Arduino_GFX* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    g_redrawRequested = false;
    g_lastResetTickMinute = currentResetTickMinute();
    resetDynamicRenderState();
    g_lastRenderHadValidSnapshot = true;
    g_lastRenderLayout = 'B';
    drawLayoutBUsageDynamic(gfx);
}

static void redrawHeaderDynamicOnly() {
    Arduino_GFX* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    g_lastHeaderTickSecond = currentDynamicTickSecond();
    drawLayoutBHeaderDynamic(gfx);
}

static void redrawResetDynamicOnly() {
    Arduino_GFX* gfx = DisplayManager::getGfx();
    if (gfx == nullptr) {
        return;
    }

    g_lastResetTickMinute = currentResetTickMinute();
    drawLayoutBResetDynamic(gfx);
}

void tick() {
    if (!CLAUDE_USAGE_LCD_RENDER_ENABLED) {
        g_redrawRequested = false;
        g_redrawDueMs = 0;
        g_petRenderActive = false;
        g_petRenderRow = 0;
        g_numberRenderActive = false;
        g_numberRenderRow = 0;
        g_numberRenderCharIndex = 0;
        g_numberRenderText[0] = '\0';
        return;
    }

    if (g_redrawRequested) {
        if (static_cast<int32_t>(millis() - g_redrawDueMs) < 0) {
            return;
        }
        if (canPartialRedraw()) {
            redrawUsageDynamicOnly();
        } else {
            draw();
        }
        return;
    }

    if (g_petRenderActive) {
        tickPetRender(DisplayManager::getGfx());
    }

    if (g_numberRenderActive) {
        tickNumberRender(DisplayManager::getGfx());
        return;
    }

    if (!g_snapshot.valid) {
        return;
    }

    if (!CLAUDE_USAGE_AUTO_SECOND_REFRESH_ENABLED) {
        return;
    }

    const uint32_t currentSecond = currentDynamicTickSecond();
    const uint32_t currentMinute = currentResetTickMinute();
    const bool headerTickChanged = currentSecond != 0 && currentSecond != g_lastHeaderTickSecond;
    const bool resetTickChanged = currentMinute != 0 && currentMinute != g_lastResetTickMinute;

    if (!headerTickChanged && !resetTickChanged) {
        return;
    }

    if (canPartialRedraw()) {
        if (headerTickChanged) {
            redrawHeaderDynamicOnly();
        }
        if (resetTickChanged) {
            redrawResetDynamicOnly();
        }
    } else {
        draw();
    }
}

auto hasSnapshot() -> bool { return g_snapshot.valid; }

}  // namespace ClaudeUsage
