#include "sensor_avg.h"
#include <string.h>

// Exercise 1: circular buffer and mutex.
static constexpr int AVG_N = 10;
static float temp_buf[AVG_N], hum_buf[AVG_N];
static int buf_idx = 0, buf_count = 0;
SemaphoreHandle_t xSensorMutex = NULL;

// Exercise 5: one consistent snapshot for WebServer and MQTT.
static SensorSnapshot latest = {0, 0, "unknown", "unknown", 0, 0, 0, 0, false, 0};
static constexpr float T_CAUTION = 30.0f;
static constexpr float T_WARNING = 35.0f;
static constexpr float T_DANGER = 40.0f;
static constexpr float H_DRY = 30.0f;
static constexpr float H_HUMID = 60.0f;
static constexpr float H_DANGER = 70.0f;
static constexpr float H_HYST = 1.0f;

static const char *tempLevel(float t) {
    if (t >= T_DANGER) return "danger";
    if (t >= T_WARNING) return "warning";
    if (t >= T_CAUTION) return "caution";
    return "ok";
}

enum HumidityLevel { HUM_DRY, HUM_OK, HUM_HUMID, HUM_DANGER, HUM_UNKNOWN };
static HumidityLevel previous = HUM_UNKNOWN;

// Only the sensor writer calls this, while holding xSensorMutex.
static const char *humLevel(float h) {
    static const char *const names[] = {"dry", "ok", "humid", "danger", "unknown"};
    HumidityLevel current;
    if (h >= H_DANGER || (previous == HUM_DANGER && h >= H_DANGER - H_HYST)) {
        current = HUM_DANGER;
    } else if (h >= H_HUMID || ((previous == HUM_HUMID || previous == HUM_DANGER) && h >= H_HUMID - H_HYST)) {
        current = HUM_HUMID;
    } else if (h < H_DRY || (previous == HUM_DRY && h < H_DRY + H_HYST)) {
        current = HUM_DRY;
    } else {
        current = HUM_OK;
    }
    previous = current;
    return names[current];
}

void resetSensorAverage(bool testMode) {
    xSemaphoreTake(xSensorMutex, portMAX_DELAY);
    buf_idx = buf_count = 0;
    previous = HUM_UNKNOWN;
    latest.temp_level = latest.hum_level = "unknown";
    latest.testMode = testMode;
    ++latest.generation;
    // Keep event counters monotonic for the MQTT task.
    xSemaphoreGive(xSensorMutex);
}

void addSample(float t, float h) {
    xSemaphoreTake(xSensorMutex, portMAX_DELAY);
    temp_buf[buf_idx] = t;
    hum_buf[buf_idx] = h;
    buf_idx = (buf_idx + 1) % AVG_N;
    if (buf_count < AVG_N) ++buf_count;

    float sumT = 0, sumH = 0;
    for (int i = 0; i < buf_count; ++i) {
        sumT += temp_buf[i];
        sumH += hum_buf[i];
    }

    const char *oldTemp = latest.temp_level;
    const char *oldHum = latest.hum_level;
    latest.rawTemperature = t;
    latest.rawHumidity = h;
    latest.temperature = sumT / buf_count;
    latest.humidity = sumH / buf_count;
    latest.temp_level = tempLevel(latest.temperature);
    latest.hum_level = humLevel(latest.humidity);

    bool tempEntered = strcmp(oldTemp, "danger") != 0 && strcmp(latest.temp_level, "danger") == 0;
    bool humEntered = strcmp(oldHum, "danger") != 0 && strcmp(latest.hum_level, "danger") == 0;
    if (tempEntered) ++latest.tempDangerCount;
    if (humEntered) ++latest.humDangerCount;
    SensorSnapshot s = latest;
    xSemaphoreGive(xSensorMutex);

    // Log outside the mutex so readers do not wait for Serial.
    if (strcmp(oldHum, "unknown") != 0 && strcmp(oldHum, s.hum_level) != 0) {
        Serial.printf("[HUM] level %s -> %s (%.2f %%)\n", oldHum, s.hum_level, s.humidity);
    }
    if (tempEntered) Serial.printf("[ALARM] Temperature entered danger, event=%lu\n", (unsigned long)s.tempDangerCount);
    if (humEntered) Serial.printf("[ALARM] Humidity entered danger, event=%lu\n", (unsigned long)s.humDangerCount);
}

bool getSensorSnapshot(SensorSnapshot *out) {
    if (!out) return false;
    xSemaphoreTake(xSensorMutex, portMAX_DELAY);
    bool ready = buf_count != 0;
    if (ready) *out = latest;
    xSemaphoreGive(xSensorMutex);
    return ready;
}

bool getAverage(float *t_avg, float *h_avg) {
    if (!t_avg || !h_avg) return false;
    SensorSnapshot s;
    if (!getSensorSnapshot(&s)) return false;
    *t_avg = s.temperature;
    *h_avg = s.humidity;
    return true;
}
