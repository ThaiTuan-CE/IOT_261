#ifndef TINYML_H
#define TINYML_H
#include <Arduino.h>

struct TinyMLResult {
    bool valid;
    float temperature, humidity;
    float cold, neutral, hot; // 0..1 softmax scores
    int predictedClass;
    uint32_t inferenceCount;
    uint32_t inferenceUs;
    uint32_t stackFree;
    uint32_t updatedMs;
};

void setupTinyML();
void tiny_ml_task(void *pvParameters);
bool getTinyMLResult(TinyMLResult &out);
#endif
