// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef CLAUDE_USAGE_H
#define CLAUDE_USAGE_H

#include <Arduino.h>
#include <ArduinoJson.h>
#include <cstdint>

namespace ClaudeUsage {

struct Limit {
    bool present = false;
    float utilization = 0.0F;
    uint32_t resetsAt = 0;
};

struct Snapshot {
    Limit fiveHour;
    Limit sevenDay;
    Limit sevenDayOpus;
    Limit sevenDaySonnet;
    bool extraEnabled = false;
    uint32_t extraLimitCents = 0;
    uint32_t extraUsedCents = 0;
    char orgUuid[48] = {0};
    char source[32] = {0};
    char message[64] = {0};
    uint32_t receivedAtEpoch = 0;
    uint32_t receivedAtMillis = 0;
    int16_t timezoneOffsetMinutes = 0;
    bool valid = false;
};

bool updateFromJson(JsonVariantConst root, String& error);
bool updateFromJsonText(const char* json, char* error, size_t errorSize);
void writeJson(JsonDocument& doc);
size_t writeJson(char* out, size_t outSize);
void clear();
void draw();
void requestRedraw();
void tick();
bool hasSnapshot();

}  // namespace ClaudeUsage

#endif  // CLAUDE_USAGE_H
