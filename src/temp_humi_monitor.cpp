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
            // Cap nhat gia tri tho
            glob_temperature = temperature;
            glob_humidity = humidity;

            // Them mau vao circular buffer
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