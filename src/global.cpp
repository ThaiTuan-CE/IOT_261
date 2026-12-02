#include "global.h"
float glob_temperature = 0;
float glob_humidity = 0;


String ssid = "ESP32-2313767!!!";
String password = "12345678";
String wifi_ssid = "2313767";
String wifi_password = "12345678";
std::atomic<bool> isWifiConnected{false};
SemaphoreHandle_t xBinarySemaphoreInternet = xSemaphoreCreateBinary();