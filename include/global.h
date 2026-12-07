#ifndef __GLOBAL_H__
#define __GLOBAL_H__

#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <atomic>
#include "task_check_info.h"

extern float glob_temperature;
extern float glob_humidity;
extern String ssid;
extern String password;
extern String wifi_ssid;
extern String wifi_password;
extern std::atomic<bool> isWifiConnected;
extern std::atomic<uint32_t> wifiSession;
extern SemaphoreHandle_t xBinarySemaphoreInternet;

// Access deviceConfig through the functions below after tasks start.
extern DeviceConfig deviceConfig;
extern bool hasSavedConfig;
bool initDeviceConfigMutex();
bool getDeviceConfig(DeviceConfig &out);
void setDeviceConfig(const DeviceConfig &config, bool saved);

#endif
