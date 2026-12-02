#include "global.h"
#include "sensor_avg.h"
#include "led_blinky.h"
#include "neo_blinky.h"
#include "temp_humi_monitor.h"
#include "mainserver.h"
// #include "tinyml.h"
#include "coreiot.h"

void setup()
{
    Serial.begin(115200);

    // LAB4 - Bai 1: Tao Mutex
    xSensorMutex = xSemaphoreCreateMutex();

    if (xSensorMutex == NULL)
    {
        Serial.println("Failed to create sensor mutex!");
        return;
    }

    // Cau hinh LED cho WebServer
    pinMode(LED1_PIN, OUTPUT);
   

    digitalWrite(LED1_PIN, LOW);
    

    // Tam tat cac task khong can thiet
    // xTaskCreate(led_blinky, "Task LED Blink", 2048, NULL, 2, NULL);
    // xTaskCreate(neo_blinky, "Task NEO Blink", 2048, NULL, 2, NULL);
    // xTaskCreate(tiny_ml_task, "Tiny ML Task", 2048, NULL, 2, NULL);
    // xTaskCreate(coreiot_task, "CoreIOT Task", 4096, NULL, 2, NULL);

    xTaskCreate(temp_humi_monitor,
                "Task TEMP HUMI Monitor",
                4096, NULL, 2, NULL);

    xTaskCreate(main_server_task,
                "Task Main Server",
                8192, NULL, 2, NULL);
}

void loop()
{
}