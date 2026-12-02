#ifndef __GLOBAL_H__
#define __GLOBAL_H__

#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <atomic>

extern float glob_temperature;
extern float glob_humidity;


extern String ssid;
extern String password;
extern String wifi_ssid;
extern String wifi_password;

extern std::atomic<bool> isWifiConnected;
extern SemaphoreHandle_t xBinarySemaphoreInternet;
#endif