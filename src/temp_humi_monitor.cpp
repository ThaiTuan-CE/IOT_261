#include "temp_humi_monitor.h"
#include "sensor_avg.h"

DHT20 dht20;
LiquidCrystal_I2C lcd(33, 16, 2);

void temp_humi_monitor(void *pvParameters)
{
    Wire.begin(11, 12);
    Serial.begin(115200);

    dht20.begin();

    // Khoi tao LCD
    lcd.begin();
    lcd.backlight();
    lcd.clear();

    lcd.setCursor(0, 0);
    lcd.print("Waiting data...");

    TickType_t lastWakeTime = xTaskGetTickCount();
    // true: Kiem thu Bai 2 va Bai 3
// false: Su dung cam bien that
const bool TEST_MODE = true;

// Kich ban nhiet do - Exercise 2
const float testTemp[] = {
    28.0f,
    32.0f,
    37.0f,
    42.0f,
    28.0f,
    32.0f,
    37.0f,
    42.0f,
    28.0f,
    32.0f,
    28.0f
};

// Kich ban do am - Exercise 3
const float testHum[] = {
    55.0f,
    25.0f,
    30.5f,
    31.2f,
    65.0f,
    59.8f,
    58.9f,
    75.0f,
    69.5f,
    68.9f,
    55.0f
};

const int HOLD_SAMPLES = 8;

const int NUM_STAGES =
    sizeof(testHum) / sizeof(testHum[0]);

unsigned long sampleIndex = 0;

    while (1)
    {
        int result = dht20.read();

        float temperature = dht20.getTemperature();
        float humidity = dht20.getHumidity();

        if (result != DHT20_OK ||
            isnan(temperature) ||
            isnan(humidity))
        {
            Serial.println("Failed to read from DHT sensor!");
        }
        else
        {
            if (TEST_MODE)
{
    int stage = (sampleIndex / HOLD_SAMPLES)
                % NUM_STAGES;

    temperature = testTemp[stage];
    humidity = testHum[stage];

    if (sampleIndex % HOLD_SAMPLES == 0)
    {
        Serial.printf(
            "\n[TEST %02d] Temp: %.2f C | Hum: %.2f %%\n",
            stage + 1,
            temperature,
            humidity
        );
    }

    sampleIndex++;
}
            // Cap nhat gia tri tho
            glob_temperature = temperature;
            glob_humidity = humidity;

            // Them mau vao circular buffer
           // temperature =  28 + random(0, 1300) / 100.0;
            addSample(temperature, humidity);

            float t_avg, h_avg;

            if (getAverage(&t_avg, &h_avg))
            {
                // In Serial
                Serial.printf(
                    "[RAW] Temp: %.2f C | Humi: %.2f %%"
                    " || [AVG] Temp: %.2f C | Humi: %.2f %%\n",
                    temperature, humidity,
                    t_avg, h_avg
                );

                // Hien thi trung binh tren LCD
                char line[17];

                snprintf(line, sizeof(line),
                         "Temp:%6.2f C   ", t_avg);

                lcd.setCursor(0, 0);
                lcd.print(line);

                snprintf(line, sizeof(line),
                         "Humi:%6.2f %%   ", h_avg);

                lcd.setCursor(0, 1);
                lcd.print(line);
            }
        }

        vTaskDelayUntil(&lastWakeTime,
                        pdMS_TO_TICKS(2000));
    }
}