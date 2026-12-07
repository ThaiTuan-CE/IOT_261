#include "tinyml.h"
#include "global.h"
#include "sensor_avg.h"
#include "published_snapshot.h"
#include "temp_humi_monitor.h"
#include "thermal_comfort_model.h"
#include <math.h>
#include <Chirale_TensorFlowLite.h>
#include "tensorflow/lite/micro/all_ops_resolver.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/schema/schema_generated.h"

namespace {
    const tflite::Model *model = nullptr;
    tflite::MicroInterpreter *interpreter = nullptr;
    TfLiteTensor *input = nullptr;
    TfLiteTensor *output = nullptr;
    constexpr int kTensorArenaSize = 16 * 1024;
    alignas(16) uint8_t tensor_arena[kTensorArenaSize];
    bool tinyml_ready = false;
    uint32_t inferenceCount = 0;
    const char *labels[] = {"COLD", "NEUTRAL", "HOT"};
    portMUX_TYPE resultMux = portMUX_INITIALIZER_UNLOCKED;
    TinyMLResult latestResult{};
    uint32_t resultGeneration = 0;
    uint32_t resultSampleId = 0;
}

bool getTinyMLResult(TinyMLResult &out)
{
    portENTER_CRITICAL(&resultMux);
    out = latestResult;
    uint32_t generation = resultGeneration;
    uint32_t sampleId = resultSampleId;
    portEXIT_CRITICAL(&resultMux);
    SensorSnapshot s;
    uint32_t currentId = 0;
    return out.valid && getDisplaySnapshot(&s, &currentId) &&
           s.testMode == getTestMode() && s.generation == generation && currentId == sampleId;
}

void setupTinyML()
{
    tinyml_ready = false;
    Serial.println("[TinyML] Initializing...");
    model = tflite::GetModel(thermal_comfort_model_tflite);
    if (model->version() != TFLITE_SCHEMA_VERSION) {
        Serial.println("[TinyML] Schema mismatch!"); return;
    }
    static tflite::AllOpsResolver resolver;
    static tflite::MicroInterpreter static_interpreter(
        model, resolver, tensor_arena, kTensorArenaSize);
    interpreter = &static_interpreter;
    if (interpreter->AllocateTensors() != kTfLiteOk) {
        Serial.println("[TinyML] AllocateTensors FAILED"); return;
    }
    input = interpreter->input(0);
    output = interpreter->output(0);
    if (!input || !output || input->type != kTfLiteFloat32 ||
        output->type != kTfLiteFloat32 || input->bytes != 2 * sizeof(float) ||
        output->bytes != 3 * sizeof(float)) {
        Serial.println("[TinyML] Invalid model format"); return;
    }
    Serial.printf("[TinyML] Input: %u floats\n", (unsigned)(input->bytes / sizeof(float)));
    Serial.printf("[TinyML] Output: %u floats\n", (unsigned)(output->bytes / sizeof(float)));
    tinyml_ready = true;
    Serial.println("[TinyML] Ready.");
}

void tiny_ml_task(void *pvParameters)
{
    setupTinyML();
    if (!tinyml_ready) { vTaskDelete(NULL); return; }
    while (1) {
        // Filtered AVG inputs; TEST follows rapid changes, REAL retains 5 s interval.
        SensorSnapshot s;
        uint32_t sampleId = 0;
        if (!getDisplaySnapshot(&s, &sampleId) || s.testMode != getTestMode()) {
            vTaskDelay(pdMS_TO_TICKS(1000)); continue;
        }
        float temperature = s.temperature;
        float humidity = s.humidity;
        if (!isfinite(temperature) || !isfinite(humidity) || humidity < 0 || humidity > 100) {
            vTaskDelay(pdMS_TO_TICKS(1000)); continue;
        }
        input->data.f[0] = temperature;
        input->data.f[1] = humidity;
        uint32_t start = micros();
        if (interpreter->Invoke() != kTfLiteOk) {
            Serial.println("[TinyML] Invoke FAILED");
            vTaskDelay(pdMS_TO_TICKS(5000)); continue;
        }
        uint32_t elapsed = micros() - start;
        if (!isfinite(output->data.f[0]) || !isfinite(output->data.f[1]) || !isfinite(output->data.f[2])) {
            Serial.println("[TinyML] Invalid output");
            vTaskDelay(pdMS_TO_TICKS(5000)); continue;
        }
        int predicted = 0;
        for (int i = 1; i < 3; ++i)
            if (output->data.f[i] > output->data.f[predicted]) predicted = i;
        TinyMLResult result{};
        result.valid = true;
        result.temperature = temperature;
        result.humidity = humidity;
        result.cold = output->data.f[0];
        result.neutral = output->data.f[1];
        result.hot = output->data.f[2];
        result.predictedClass = predicted;
        result.inferenceCount = ++inferenceCount;
        result.inferenceUs = elapsed;
        result.updatedMs = millis();
        result.stackFree = uxTaskGetStackHighWaterMark(NULL);
        SensorSnapshot check;
        uint32_t checkId = 0;
        if (!getDisplaySnapshot(&check, &checkId) || checkId != sampleId || check.generation != s.generation || getTestMode() != s.testMode) {
            vTaskDelay(pdMS_TO_TICKS(20)); continue;
        }
        // Publish one coherent POD snapshot; never invoke the model in WebServer.
        portENTER_CRITICAL(&resultMux);
        latestResult = result;
        resultGeneration = s.generation;
        resultSampleId = sampleId;
        portEXIT_CRITICAL(&resultMux);
        Serial.println("\n========== TINYML ==========");
        Serial.printf("Inference: #%lu\n", (unsigned long)result.inferenceCount);
        Serial.printf("Source: %s | Input: AVG 10\n", s.testMode ? "TEST" : "REAL");
        if (sampleId) Serial.printf("[SYNC] MQTT sample #%lu\n", (unsigned long)sampleId);
        else Serial.println("[SYNC] Local AVG (waiting for MQTT)");
        Serial.printf("Temperature: %.2f C\nHumidity: %.2f %%\n", temperature, humidity);
        Serial.printf("Cold: %.2f %%\nNeutral: %.2f %%\nHot: %.2f %%\n", result.cold*100, result.neutral*100, result.hot*100);
        Serial.printf("Prediction: %s\nConfidence: %.2f %%\n", labels[predicted], output->data.f[predicted]*100);
        Serial.printf("Inference time: %.3f ms\n", elapsed / 1000.0);
        Serial.printf("WiFi connected: %s\n", isWifiConnected.load() ? "YES" : "NO");
        Serial.printf("Free stack minimum: %u bytes\n", (unsigned)result.stackFree);
        Serial.println("============================");
        // Poll mode/revision so switching to TEST is responsive.
        const uint32_t period = s.testMode ? 1000U : 5000U;
        const uint32_t beginWait = millis();
        while (millis() - beginWait < period) {
            vTaskDelay(pdMS_TO_TICKS(100));
            if (getTestMode() != s.testMode) break;
            SensorSnapshot next;
            uint32_t nextId = 0;
            if (!getDisplaySnapshot(&next, &nextId) || nextId != sampleId || next.generation != s.generation) break;
        }
    }
}
