#include "sensor_avg.h"

#define AVG_N 10

static float temp_buf[AVG_N];
static float hum_buf[AVG_N];

static int buf_idx = 0;
static int buf_count = 0;

SemaphoreHandle_t xSensorMutex = NULL;

void addSample(float t, float h)
{
    // TODO 1: Take mutex
    xSemaphoreTake(xSensorMutex, portMAX_DELAY);

    // TODO 2: Luu mau vao circular buffer
    temp_buf[buf_idx] = t;
    hum_buf[buf_idx] = h;

    buf_idx = (buf_idx + 1) % AVG_N;

    if (buf_count < AVG_N)
    {
        buf_count++;
    }

    // TODO 3: Give mutex
    xSemaphoreGive(xSensorMutex);
}

bool getAverage(float *t_avg, float *h_avg)
{
    xSemaphoreTake(xSensorMutex, portMAX_DELAY);

    // TODO 5: Chua co mau
    if (buf_count == 0)
    {
        xSemaphoreGive(xSensorMutex);
        return false;
    }

    // TODO 4: Tinh trung binh
    float sum_t = 0.0f;
    float sum_h = 0.0f;

    for (int i = 0; i < buf_count; i++)
    {
        sum_t += temp_buf[i];
        sum_h += hum_buf[i];
    }

    *t_avg = sum_t / buf_count;
    *h_avg = sum_h / buf_count;

    xSemaphoreGive(xSensorMutex);

    return true;
}