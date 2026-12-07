#include "task_check_info.h"
static const char *CONFIG_FILE = "/info.dat";
static const char *TEMP_FILE = "/info.tmp";
static bool storageReady = false;
// Set to 1 for one-time initialization ONLY if LittleFS data may be erased.
#ifndef IOT_FORMAT_LITTLEFS_ON_FAIL
#define IOT_FORMAT_LITTLEFS_ON_FAIL 0
#endif
static bool validateConfig(const DeviceConfig &config)
{
    return !config.wifi_ssid.isEmpty() && config.wifi_ssid.length() <= 32 &&
        config.wifi_pass.length() <= 64 && !config.coreiot_server.isEmpty() &&
        config.coreiot_server.length() <= 253 && config.coreiot_token.length() <= 256 &&
        config.coreiot_port != 0;
}
bool initConfigStorage()
{
    if (storageReady) return true;
    Serial.println("[CONFIG] Mounting LittleFS...");
    // Preserve existing profiles by default.
    if (!LittleFS.begin(IOT_FORMAT_LITTLEFS_ON_FAIL != 0)) {
        Serial.println("[CONFIG] LittleFS mount failed!");
        return false;
    }
    storageReady = true;
    Serial.println("[CONFIG] LittleFS ready");
    Serial.printf("[CONFIG] Total: %u bytes\n", (unsigned)LittleFS.totalBytes());
    Serial.printf("[CONFIG] Used: %u bytes\n", (unsigned)LittleFS.usedBytes());
    return true;
}
bool Load_info_File(DeviceConfig &config)
{
    if (!initConfigStorage()) return false;
    if (!LittleFS.exists(CONFIG_FILE)) {
        Serial.println("[CONFIG] No saved configuration"); return false;
    }
    File file = LittleFS.open(CONFIG_FILE, "r");
    if (!file) return false;
    DynamicJsonDocument doc(2048);
    DeserializationError error = deserializeJson(doc, file);
    file.close();
    if (error) { Serial.printf("[CONFIG] JSON error: %s\n", error.c_str()); return false; }
    DeviceConfig loaded;
    loaded.wifi_ssid = doc["WIFI_SSID"] | "";
    loaded.wifi_pass = doc["WIFI_PASS"] | "";
    loaded.coreiot_token = doc["CORE_IOT_TOKEN"] | "";
    loaded.coreiot_server = doc["CORE_IOT_SERVER"] | "app.coreiot.io";
    uint32_t port = doc["CORE_IOT_PORT"] | 1883UL;
    if (!port || port > 65535) return false;
    loaded.coreiot_port = (uint16_t)port;
    if (!validateConfig(loaded)) return false;
    config = loaded;
    Serial.println("[CONFIG] Configuration loaded");
    Serial.printf("[CONFIG] WiFi SSID: %s\n", config.wifi_ssid.c_str());
    Serial.printf("[CONFIG] Token saved: %s\n", config.coreiot_token.isEmpty() ? "NO" : "YES");
    return true;
}
bool Save_info_File(const DeviceConfig &config)
{
    if (!initConfigStorage() || !validateConfig(config)) return false;
    DynamicJsonDocument doc(2048);
    doc["WIFI_SSID"] = config.wifi_ssid;
    doc["WIFI_PASS"] = config.wifi_pass;
    doc["CORE_IOT_TOKEN"] = config.coreiot_token;
    doc["CORE_IOT_SERVER"] = config.coreiot_server;
    doc["CORE_IOT_PORT"] = config.coreiot_port;
    if (doc.overflowed()) return false;
    File file = LittleFS.open(TEMP_FILE, "w");
    if (!file) return false;
    size_t expected = measureJson(doc), written = serializeJson(doc, file);
    file.flush(); file.close();
    if (written != expected || !LittleFS.rename(TEMP_FILE, CONFIG_FILE)) {
        LittleFS.remove(TEMP_FILE); Serial.println("[CONFIG] Write/rename failed"); return false;
    }
    Serial.println("[CONFIG] Configuration saved!");
    Serial.printf("[CONFIG] Saved file: %s\n", CONFIG_FILE);
    return true;
}
bool Delete_info_File()
{
    if (!initConfigStorage()) return false;
    if (LittleFS.exists(TEMP_FILE) && !LittleFS.remove(TEMP_FILE)) return false;
    if (LittleFS.exists(CONFIG_FILE) && !LittleFS.remove(CONFIG_FILE)) return false;
    Serial.println("[CONFIG] Configuration deleted"); return true;
}
bool check_info_File(DeviceConfig &config) { return Load_info_File(config); }
