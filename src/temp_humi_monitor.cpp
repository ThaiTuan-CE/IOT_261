// #include "temp_humi_monitor.h"
// #include "sensor_avg.h"

// DHT20 dht20;
// LiquidCrystal_I2C lcd(33, 16, 2);

// void temp_humi_monitor(void *pvParameters)
// {
//     Wire.begin(11, 12);
//     Serial.begin(115200);

//     dht20.begin();

//     // Khoi tao LCD
//     lcd.begin();
//     lcd.backlight();
//     lcd.clear();

//     lcd.setCursor(0, 0);
//     lcd.print("Waiting data...");

//     TickType_t lastWakeTime = xTaskGetTickCount();
//     // true: Kiem thu Bai 2 va Bai 3
// // false: Su dung cam bien that
// const bool TEST_MODE = 0;

// const float testTemp[] = {
//     28, 32, 37, 42, 42, 28, 42
// };

// const float testHum[] = {
//     55, 55, 65, 75, 75, 55, 75
// };

// const int HOLD_SAMPLES = 10;

// const int NUM_STAGES =
//     sizeof(testHum) / sizeof(testHum[0]);


// unsigned long sampleIndex = 0;

//     while (1)
//     {
//         int result = dht20.read();

//         float temperature = dht20.getTemperature();
//         float humidity = dht20.getHumidity();

//         if (result != DHT20_OK ||
//             isnan(temperature) ||
//             isnan(humidity))
//         {
//             Serial.println("Failed to read from DHT sensor!");
//         }
//         else
//         {
//             if (TEST_MODE)
// {
//     int stage = (sampleIndex / HOLD_SAMPLES)
//                 % NUM_STAGES;

//     temperature = testTemp[stage];
//     humidity = testHum[stage];

//     if (sampleIndex % HOLD_SAMPLES == 0)
//     {
//         Serial.printf(
//             "\n[TEST %02d] Temp: %.2f C | Hum: %.2f %%\n",
//             stage + 1,
//             temperature,
//             humidity
//         );
//     }

//     sampleIndex++;
// }
//             // Cap nhat gia tri tho
//             glob_temperature = temperature;
//             glob_humidity = humidity;

//             // Them mau vao circular buffer
//            // temperature =  28 + random(0, 1300) / 100.0;
//             addSample(temperature, humidity);

//             float t_avg, h_avg;

//             if (getAverage(&t_avg, &h_avg))
//             {
//                 // In Serial
//                 Serial.printf(
//                     "[RAW] Temp: %.2f C | Humi: %.2f %%"
//                     " || [AVG] Temp: %.2f C | Humi: %.2f %%\n",
//                     temperature, humidity,
//                     t_avg, h_avg
//                 );

//                 // Hien thi trung binh tren LCD
//                 char line[17];

//                 snprintf(line, sizeof(line),
//                          "Temp:%6.2f C   ", t_avg);

//                 lcd.setCursor(0, 0);
//                 lcd.print(line);

//                 snprintf(line, sizeof(line),
//                          "Humi:%6.2f %%   ", h_avg);

//                 lcd.setCursor(0, 1);
//                 lcd.print(line);
//             }
//         }

//         vTaskDelayUntil(&lastWakeTime,
//                         pdMS_TO_TICKS(2000));
//     }
// }

#include "temp_humi_monitor.h"
#include "sensor_avg.h"
#include "global.h"

void temp_humi_monitor(void *pvParameters)
{
  const float testTemp[] = {
    18, 22, 25, 28, 32, 37, 42, 42, 28, 42
};

const float testHum[] = {
    55, 50, 55, 55, 25, 65, 75, 75, 55, 75
};

    const int HOLD_SAMPLES = 15;

    const int NUM_STAGES =
        sizeof(testTemp) / sizeof(testTemp[0]);

    unsigned long sampleIndex = 0;

    TickType_t lastWakeTime = xTaskGetTickCount();

    while (1)
    {
        int stage =
            (sampleIndex / HOLD_SAMPLES) % NUM_STAGES;

        // Du lieu gia lap thay cho DHT20
        float temperature = testTemp[stage];
        float humidity = testHum[stage];

        glob_temperature = temperature;
        glob_humidity = humidity;

        // Dua vao bo trung binh truot Bai 1
        addSample(temperature, humidity);

        float t_avg, h_avg;

        if (getAverage(&t_avg, &h_avg))
        {
            Serial.printf(
                "[TEST %d] [RAW] Temp: %.2f C | Hum: %.2f %%"
                " || [AVG] Temp: %.2f C | Hum: %.2f %%\n",
                stage + 1,
                temperature,
                humidity,
                t_avg,
                h_avg
            );
        }

        sampleIndex++;

        vTaskDelayUntil(
            &lastWakeTime,
            pdMS_TO_TICKS(2000)
        );
    }
}