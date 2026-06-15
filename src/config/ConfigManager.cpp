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

#include <Arduino.h>
#include <ArduinoJson.h>
#include <ESP8266WiFi.h>
#include <LittleFS.h>

#include <cctype>

#include <Logger.h>
#include "config/ConfigManager.h"
#include "config/SecureStorage.h"

static auto isUnsetApiToken(String token) -> bool {
    token.trim();
    return token.length() == 0 || token.equalsIgnoreCase("your_secure_token_here");
}

static auto generateApiTokenString() -> String {
    static constexpr size_t TOKEN_HEX_LEN = 48;
    static constexpr const char* HEX_DIGITS = "0123456789abcdef";

    String mac = WiFi.macAddress();
    uint32_t seed = micros() ^ millis() ^ ESP.getChipId() ^ ESP.getFlashChipId();

    for (size_t index = 0; index < mac.length(); ++index) {
        seed = (seed * 33U) ^ static_cast<uint8_t>(mac[index]);
    }

    randomSeed(seed);

    char token[TOKEN_HEX_LEN + 1];
    for (size_t index = 0; index < TOKEN_HEX_LEN; ++index) {
        token[index] = HEX_DIGITS[random(16)];
    }
    token[TOKEN_HEX_LEN] = '\0';

    return String(token);
}

ConfigManager::ConfigManager(const char* filename) : filename(filename), secure() {}

/**
 * @brief Loads the configuration from a file stored in SPIFFS
 *
 * @return true if the configuration was successfully loaded and parsed false otherwise
 */
auto ConfigManager::load() -> bool {
    if (!LittleFS.begin()) {
        Logger::error("Failed to mount LittleFS", "ConfigManager");
        return false;
    }

    File file = LittleFS.open(filename.c_str(), "r");
    if (!file) {
        Logger::error("Failed to open config file", "ConfigManager");
        return false;
    }

    size_t size = file.size();
    if (size == 0) {
        Logger::warn("Config file is empty", "ConfigManager");
        file.close();
        return false;
    }

    std::unique_ptr<char[]> buf(new char[size + 1]);
    file.readBytes(buf.get(), size);
    buf[size] = '\0';
    file.close();

    JsonDocument doc;
    DeserializationError error = deserializeJson(doc, buf.get());
    if (error) {
        Logger::error(("Failed to parse config file : " + String(error.c_str())).c_str(), "ConfigManager");
        return false;
    }

    String ssid = doc["wifi_ssid"] | "";
    String password = doc["wifi_password"] | "";
    if (ssid.length() == 0) {
        ssid = doc["a"] | "";
    }
    if (password.length() == 0) {
        password = doc["p"] | "";
    }
    String api_token = doc["api_token"] | "";
    String ntp_server_cfg = doc["ntp_server"] | "";
    int timezone_offset_cfg = doc["timezone_offset_minutes"] | timezone_offset_minutes;
    String startup_title_cfg = doc["startup_title"] | startup_title.c_str();
    String startup_subtitle_cfg = doc["startup_subtitle"] | startup_subtitle.c_str();
    String claude_usage_layout_cfg = doc["claude_usage_layout"] | claude_usage_layout.c_str();

    this->lcd_rotation = doc["lcd_rotation"] | lcd_rotation;
    this->setLCDBrightness(doc["lcd_brightness"] | lcd_brightness);
    this->setTimezoneOffsetMinutes(static_cast<int16_t>(timezone_offset_cfg));
    this->ntp_server = ntp_server_cfg.c_str();
    this->startup_title = startup_title_cfg.c_str();
    this->startup_subtitle = startup_subtitle_cfg.c_str();
    this->setClaudeUsageLayout(claude_usage_layout_cfg.c_str());

    String nvs_ssid = secure.get("wifi_ssid", "");
    String nvs_password = secure.get("wifi_password", "");
    String nvs_api_token = secure.get("api_token", "");

    if ((ssid.length() != 0 && nvs_ssid.length() == 0) || (password.length() != 0 && nvs_password.length() == 0)) {
        secure.put("wifi_ssid", ssid.c_str());
        secure.put("wifi_password", password.c_str());

        this->ssid = secure.get("wifi_ssid").c_str();
        this->password = secure.get("wifi_password").c_str();

        // Ensure we delete the wifi credentials from the json config after migrating
        ConfigManager::save();

        Logger::info("WiFi credentials migrated to SecureStorage", "ConfigManager");
    } else {
        this->ssid = secure.get("wifi_ssid").c_str();
        this->password = secure.get("wifi_password").c_str();
    }

    if (!isUnsetApiToken(api_token) && isUnsetApiToken(nvs_api_token)) {
        secure.put("api_token", api_token.c_str());
        this->api_token = secure.get("api_token").c_str();

        // Ensure we delete the api token from the json config after migrating
        ConfigManager::save();

        Logger::info("API token migrated to SecureStorage", "ConfigManager");
    } else if (!isUnsetApiToken(nvs_api_token)) {
        this->api_token = secure.get("api_token").c_str();
    } else {
        String generatedToken = generateApiTokenString();
        secure.put("api_token", generatedToken.c_str());
        this->api_token = secure.get("api_token").c_str();
        ConfigManager::save();

        Logger::info("Generated device API token in SecureStorage", "ConfigManager");
    }

    return true;
}

/**
 * @brief Retrieves the current Wi-Fi SSID
 *
 * @return The SSID as a c style string
 */
auto ConfigManager::getSSID() const -> const char* { return ssid.c_str(); }

/**
 * @brief Retrieves the current Wi-Fi password
 *
 * @return The password as a c style string
 */
auto ConfigManager::getPassword() const -> const char* { return password.c_str(); }

/**
 * @brief Retrieves the current API token
 *
 * @return The API token as a c style string
 */
auto ConfigManager::getApiToken() const -> const char* { return api_token.c_str(); }

/**
 * @brief Retrieves the LCD rotation setting
 *
 * @return The rotation of the LCD
 */
auto ConfigManager::getLCDRotation() const -> uint8_t { return lcd_rotation; }

/**
 * @brief Set LCD rotation in memory
 *
 * @param newRotation Rotation value in range [0, 7]
 *
 * @return void
 */
auto ConfigManager::setLCDRotation(uint8_t newRotation) -> void { lcd_rotation = newRotation; }

auto ConfigManager::getLCDBrightness() const -> uint8_t { return lcd_brightness; }

auto ConfigManager::setLCDBrightness(uint8_t newBrightness) -> void {
    if (newBrightness > 100) {
        lcd_brightness = 100;
        return;
    }

    lcd_brightness = newBrightness;
}

auto ConfigManager::getStartupTitle() const -> const char* { return startup_title.c_str(); }

auto ConfigManager::getStartupSubtitle() const -> const char* { return startup_subtitle.c_str(); }

auto ConfigManager::setStartupTitle(const char* title) -> void {
    if (title != nullptr) {
        startup_title = title;
    }
}

auto ConfigManager::setStartupSubtitle(const char* subtitle) -> void {
    if (subtitle != nullptr) {
        startup_subtitle = subtitle;
    }
}

auto ConfigManager::getClaudeUsageLayout() const -> const char* { return claude_usage_layout.c_str(); }

auto ConfigManager::setClaudeUsageLayout(const char* layout) -> void {
    if (layout == nullptr || layout[0] == '\0') {
        claude_usage_layout = "B";
        return;
    }

    char normalized = static_cast<char>(toupper(static_cast<unsigned char>(layout[0])));
    if (normalized < 'A' || normalized > 'C') {
        normalized = 'B';
    }

    claude_usage_layout.assign(1, normalized);
}

auto ConfigManager::getTimezoneOffsetMinutes() const -> int16_t { return timezone_offset_minutes; }

auto ConfigManager::setTimezoneOffsetMinutes(int16_t offsetMinutes) -> void {
    static constexpr int16_t MIN_OFFSET_MINUTES = -12 * 60;
    static constexpr int16_t MAX_OFFSET_MINUTES = 14 * 60;

    if (offsetMinutes < MIN_OFFSET_MINUTES) {
        timezone_offset_minutes = MIN_OFFSET_MINUTES;
        return;
    }
    if (offsetMinutes > MAX_OFFSET_MINUTES) {
        timezone_offset_minutes = MAX_OFFSET_MINUTES;
        return;
    }

    timezone_offset_minutes = offsetMinutes;
}

/**
 * @brief Set WiFi credentials in memory
 * @param newSsid The SSID
 * @param newPassword The password
 *
 * @return void
 */
auto ConfigManager::setWiFi(const char* newSsid, const char* newPassword) -> void {
    if (newSsid != nullptr) {
        ssid = newSsid;
    }
    if (newPassword != nullptr) {
        password = newPassword;
    }
}
/**
 * @brief Set WiFi credentials in memory
 * @param newSsid The SSID
 * @param newPassword The password
 *
 * @return void
 */
auto ConfigManager::setApiToken(const char* newApiToken) -> void {
    if (newApiToken != nullptr) {
        api_token = newApiToken;
    }
}

/**
 * @brief Save the current configuration to the file
 *
 * @param clearWifiCreds If true wifi credentials will be cleared from json config
 *
 * @return true if the configuration was successfully saved false otherwise
 */
auto ConfigManager::save() -> bool {
    if (!LittleFS.begin()) {
        Logger::error("Failed to mount LittleFS", "ConfigManager");

        return false;
    }

    File file = LittleFS.open(filename.c_str(), "w");

    if (!file) {
        Logger::error("Failed to open config file for writing", "ConfigManager");

        return false;
    }

    JsonDocument doc;

    secure.put("wifi_ssid", this->getSSID());
    secure.put("wifi_password", this->getPassword());
    if (this->api_token.empty()) {
        secure.remove("api_token");
    } else {
        secure.put("api_token", this->getApiToken());
    }

    doc["lcd_rotation"] = lcd_rotation;
    doc["lcd_brightness"] = lcd_brightness;
    if (!this->startup_title.empty()) {
        doc["startup_title"] = this->startup_title.c_str();
    }
    if (!this->startup_subtitle.empty()) {
        doc["startup_subtitle"] = this->startup_subtitle.c_str();
    }
    if (!this->claude_usage_layout.empty()) {
        doc["claude_usage_layout"] = this->claude_usage_layout.c_str();
    }
    if (!this->ntp_server.empty()) {
        doc["ntp_server"] = this->ntp_server.c_str();
    }
    doc["timezone_offset_minutes"] = timezone_offset_minutes;

    if (serializeJson(doc, file) == 0) {
        Logger::error("Failed to write config file", "ConfigManager");
        file.close();

        return false;
    }

    file.close();
    Logger::info("Configuration saved", "ConfigManager");

    return true;
}
