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
    float rawTemperature, rawHumidity;
    bool testMode;
    uint32_t generation;
};

void addSample(float t, float h);
void resetSensorAverage(bool testMode);
bool getAverage(float *t_avg, float *h_avg);
bool getSensorSnapshot(SensorSnapshot *out);
