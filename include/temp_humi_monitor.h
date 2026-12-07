#pragma once
#include <Arduino.h>
#include "LiquidCrystal_I2C.h"
#include "DHT20.h"
#include "global.h"

constexpr uint8_t MAX_TEST_STAGES = 12;
struct TestStage { float temperature, humidity; uint16_t seconds; };
struct TestPlan {
    TestStage stages[MAX_TEST_STAGES];
    uint8_t count;
    uint32_t revision;
};
void temp_humi_monitor(void *pvParameters);
bool getTestMode();
void setTestMode(bool enabled);
void getTestPlan(TestPlan &out);
bool setTestPlan(const TestPlan &plan);
bool isLcdAvailable();
int getActiveTestStage(); // zero based, -1 when REAL

bool isDhtAvailable();
int getDhtError();
