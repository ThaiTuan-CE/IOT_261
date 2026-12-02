#ifndef SENSOR_AVG_H
#define SENSOR_AVG_H

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

extern SemaphoreHandle_t xSensorMutex;

void addSample(float t, float h);

bool getAverage(float *t_avg, float *h_avg);

#endif