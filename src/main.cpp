#include "global.h"
#include "sensor_avg.h"
#include "led_blinky.h"
#include "neo_blinky.h"
#include "temp_humi_monitor.h"
#include "mainserver.h"
#include "tinyml.h"
#include "coreiot.h"
#include "local_mqtt.h"

// THEM MOI: ESP-NOW
#include "espnow_control.h"

void setup()
{
    Serial.begin(115200);
    delay(1000);
    Serial.println("[SYSTEM] Starting ESP32-S3");

    xSensorMutex = xSemaphoreCreateMutex();
    xBinarySemaphoreInternet = xSemaphoreCreateBinary();

    if (xSensorMutex == NULL ||
        xBinarySemaphoreInternet == NULL ||
        !initDeviceConfigMutex())
    {
        Serial.println(
            "[SYSTEM] Failed to create synchronization objects!"
        );

        return;
    }

    DeviceConfig loaded;

    bool saved = check_info_File(loaded);

    setDeviceConfig(loaded, saved);

    Serial.println(
        saved ? "[SYSTEM] Saved configuration found" :
                "[SYSTEM] No saved configuration - start AP"
    );

    pinMode(LED1_PIN, OUTPUT);
    digitalWrite(LED1_PIN, LOW);

    if (xTaskCreate(
        temp_humi_monitor,
        "Task TEMP HUMI Monitor",
        4096, NULL, 2, NULL) != pdPASS)

        Serial.println("[SYSTEM] Sensor task creation failed!");

    if (xTaskCreate(
        main_server_task,
        "Task Main Server",
        8192, NULL, 2, NULL) != pdPASS)

        Serial.println("[SYSTEM] WebServer task creation failed!");

    if (xTaskCreate(
        tiny_ml_task,
        "Tiny ML Task",
        8192, NULL, 2, NULL) != pdPASS)

        Serial.println("[SYSTEM] TinyML task creation failed!");

    if (xTaskCreate(
        coreiot_task,
        "CoreIOT Task",
        4096, NULL, 2, NULL) != pdPASS)

        Serial.println("[SYSTEM] CoreIOT task creation failed!");

    if (xTaskCreate(
        local_mqtt_task,
        "Local MQTT Task",
        8192, NULL, 2, NULL) != pdPASS)

        Serial.println("[SYSTEM] Local MQTT task creation failed!");
}

void loop()
{
    // THEM MOI: Xu ly ESP-NOW
    espnow_control_loop();

    delay(50);
}