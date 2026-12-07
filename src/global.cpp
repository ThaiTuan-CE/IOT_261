#include "global.h"

float glob_temperature = 0;
float glob_humidity = 0;
DeviceConfig deviceConfig;
bool hasSavedConfig = false;

String ssid = "ESP32-2313767!!!";
String password = "12345678";
String wifi_ssid;
String wifi_password;
std::atomic<bool> isWifiConnected{false};
std::atomic<uint32_t> wifiSession{0};
SemaphoreHandle_t xBinarySemaphoreInternet = nullptr;
static SemaphoreHandle_t configMutex = nullptr;

bool initDeviceConfigMutex()
{
    if (configMutex == nullptr) configMutex = xSemaphoreCreateMutex();
    return configMutex != nullptr;
}

bool getDeviceConfig(DeviceConfig &out)
{
    if (configMutex == nullptr) return false;
    if (xSemaphoreTake(configMutex, portMAX_DELAY) != pdTRUE) return false;
    out = deviceConfig;
    bool saved = hasSavedConfig;
    xSemaphoreGive(configMutex);
    return saved;
}

void setDeviceConfig(const DeviceConfig &config, bool saved)
{
    if (configMutex == nullptr) return;
    if (xSemaphoreTake(configMutex, portMAX_DELAY) != pdTRUE) return;
    deviceConfig = config;
    hasSavedConfig = saved;
    xSemaphoreGive(configMutex);
}
