#ifndef IOT_TASK_CHECK_INFO_H
#define IOT_TASK_CHECK_INFO_H
#include <Arduino.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
struct DeviceConfig {
    String wifi_ssid;
    String wifi_pass;
    String coreiot_token;
    String coreiot_server = "app.coreiot.io";
    uint16_t coreiot_port = 1883;
};
bool initConfigStorage();
bool Load_info_File(DeviceConfig &config);
bool Save_info_File(const DeviceConfig &config);
bool Delete_info_File();
bool check_info_File(DeviceConfig &config);
#endif
