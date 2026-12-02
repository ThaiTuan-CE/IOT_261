#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

extern SemaphoreHandle_t xSensorMutex;

struct SensorSnapshot {
    float temperature;
    float humidity;
    const char *temp_level;
    const char *hum_level;
    uint32_t tempDangerCount;
    uint32_t humDangerCount;
};

void addSample(float t, float h);
bool getAverage(float *t_avg, float *h_avg);
bool getSensorSnapshot(SensorSnapshot *out);
