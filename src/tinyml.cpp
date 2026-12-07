#include "tinyml.h"
#include "global.h"
#include "thermal_comfort_model.h"

#include <math.h>
#include <Chirale_TensorFlowLite.h>

#include "tensorflow/lite/micro/all_ops_resolver.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/schema/schema_generated.h"

// ------------------------------------------------
// TFLite Micro globals
// ------------------------------------------------
namespace
{
    const tflite::Model *model = nullptr;

    tflite::MicroInterpreter *interpreter = nullptr;

    TfLiteTensor *input = nullptr;
    TfLiteTensor *output = nullptr;

    constexpr int kTensorArenaSize = 16 * 1024;

    alignas(16) uint8_t tensor_arena[kTensorArenaSize];
}

static bool tinyml_ready = false;

static uint32_t inferenceCount = 0;

static const char *labels[] = {
    "COLD",
    "NEUTRAL",
    "HOT"
};

// ------------------------------------------------
// Khoi tao TensorFlow Lite Micro
// ------------------------------------------------
void setupTinyML()
{
    tinyml_ready = false;

    Serial.println("[TinyML] Initializing...");

    model = tflite::GetModel(
        thermal_comfort_model_tflite
    );

    if (model->version() != TFLITE_SCHEMA_VERSION)
    {
        Serial.println("[TinyML] Schema mismatch!");
        return;
    }

    static tflite::AllOpsResolver resolver;

    static tflite::MicroInterpreter static_interpreter(
        model,
        resolver,
        tensor_arena,
        kTensorArenaSize
    );

    interpreter = &static_interpreter;

    if (interpreter->AllocateTensors() != kTfLiteOk)
    {
        Serial.println("[TinyML] AllocateTensors FAILED");
        return;
    }

    input = interpreter->input(0);
    output = interpreter->output(0);

    if (input == nullptr || output == nullptr)
    {
        Serial.println("[TinyML] Invalid tensor");
        return;
    }

    // Kiem tra model: 2 input, 3 output
    if (input->type != kTfLiteFloat32 ||
        output->type != kTfLiteFloat32 ||
        input->bytes != 2 * sizeof(float) ||
        output->bytes != 3 * sizeof(float))
    {
        Serial.println("[TinyML] Invalid model format");
        return;
    }

    Serial.printf(
        "[TinyML] Input: %u floats\n",
        (unsigned int)(input->bytes / sizeof(float))
    );

    Serial.printf(
        "[TinyML] Output: %u floats\n",
        (unsigned int)(output->bytes / sizeof(float))
    );

    tinyml_ready = true;

    Serial.println("[TinyML] Ready.");
}

// ------------------------------------------------
// FreeRTOS TinyML Task
// ------------------------------------------------
void tiny_ml_task(void *pvParameters)
{
    setupTinyML();

    if (!tinyml_ready)
    {
        Serial.println("[TinyML] Setup failed");

        vTaskDelete(NULL);
        return;
    }

    while (1)
    {
        // Lay du lieu RAW tu task monitor
        float temperature = glob_temperature;
        float humidity = glob_humidity;

        // Cho du lieu hop le
        if (!isfinite(temperature) ||
            !isfinite(humidity) ||
            humidity <= 0 ||
            humidity > 100)
        {
            Serial.println("[TinyML] Waiting sensor data");

            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        // Dua du lieu vao model
        input->data.f[0] = temperature;
        input->data.f[1] = humidity;

        // Bat dau do thoi gian inference
        unsigned long startTime = micros();

        // Chay AI truc tiep tren ESP32
        if (interpreter->Invoke() != kTfLiteOk)
        {
            Serial.println("[TinyML] Invoke FAILED");

            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        unsigned long inferenceTime =
            micros() - startTime;

        // Lay ket qua 3 lop
        float cold = output->data.f[0];
        float neutral = output->data.f[1];
        float hot = output->data.f[2];

        // Argmax: tim lop co gia tri lon nhat
        int predictedClass = 0;

        for (int i = 1; i < 3; i++)
        {
            if (output->data.f[i] >
                output->data.f[predictedClass])
            {
                predictedClass = i;
            }
        }

        float confidence =
            output->data.f[predictedClass];

        inferenceCount++;

        // In ket qua ra Serial
        Serial.println(
            "\n========== TINYML =========="
        );

        Serial.printf(
            "Inference: #%lu\n",
            (unsigned long)inferenceCount
        );

        Serial.printf(
            "Temperature: %.2f C\n",
            temperature
        );

        Serial.printf(
            "Humidity: %.2f %%\n",
            humidity
        );

        Serial.printf(
            "Cold: %.2f %%\n",
            cold * 100
        );

        Serial.printf(
            "Neutral: %.2f %%\n",
            neutral * 100
        );

        Serial.printf(
            "Hot: %.2f %%\n",
            hot * 100
        );

        Serial.printf(
            "Prediction: %s\n",
            labels[predictedClass]
        );

        Serial.printf(
            "Confidence: %.2f %%\n",
            confidence * 100
        );

        Serial.printf(
            "Inference time: %.3f ms\n",
            inferenceTime / 1000.0
        );

        Serial.printf(
            "WiFi connected: %s\n",
            isWifiConnected.load() ? "YES" : "NO"
        );

        Serial.printf(
            "Free stack minimum: %u bytes\n",
            (unsigned int)
            uxTaskGetStackHighWaterMark(NULL)
        );

        Serial.println(
            "============================"
        );

        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}