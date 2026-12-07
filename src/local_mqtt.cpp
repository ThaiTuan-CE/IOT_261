
#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <math.h>

#include "local_mqtt.h"
#include "global.h"
#include "sensor_avg.h"
#include "published_snapshot.h"
#include "tinyml.h"
#include "temp_humi_monitor.h"
#include "led_control.h"

// SUA THANH IP LAPTOP CUA BAN
static const char* BROKER_IP = "172.20.10.5";

static const int BROKER_PORT = 1883;

static const char* TOPIC =
    "iot/ESP32_001/telemetry";

// MQTT client rieng, khong dung chung voi CoreIOT
static WiFiClient localWiFiClient;
static PubSubClient localClient(localWiFiClient);

void local_mqtt_task(void *pvParameters)
{
    localClient.setServer(BROKER_IP, BROKER_PORT);
    localClient.setBufferSize(512);
    localClient.setSocketTimeout(2);
    localClient.setKeepAlive(30);

    unsigned long lastPublish = 0;
    unsigned long lastReconnect = 0;

    const char* labels[] = {
        "COLD", "NEUTRAL", "HOT"
    };

    Serial.println("[LOCAL MQTT] Task started");

    while (true)
    {
        // Cho WiFi, khong lay semaphore cua CoreIOT
        if (!isWifiConnected.load() ||
            WiFi.status() != WL_CONNECTED)
        {
            localWiFiClient.stop();
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        // Ket noi Broker
        if (!localClient.connected())
        {
            if (millis() - lastReconnect >= 5000)
            {
                lastReconnect = millis();

                String clientId =
                    "Local-" + WiFi.macAddress();

                Serial.println(
                    "[LOCAL MQTT] Connecting..."
                );

                if (localClient.connect(clientId.c_str()))
                {
                    Serial.println(
                        "[LOCAL MQTT] Connected!"
                    );
                }
                else
                {
                    Serial.printf(
                        "[LOCAL MQTT] Failed, rc=%d\n",
                        localClient.state()
                    );
                }
            }

            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        localClient.loop();

        // Gui du lieu moi 5 giay
        if (millis() - lastPublish >= 5000)
        {
            lastPublish = millis();

            SensorSnapshot sensor;

            if (!getDisplaySnapshot(&sensor) ||
                sensor.testMode != getTestMode())
            {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            StaticJsonDocument<512> doc;

            doc["temperature"] = sensor.temperature;
            doc["humidity"] = sensor.humidity;

            doc["raw_temperature"] =
                sensor.rawTemperature;

            doc["raw_humidity"] =
                sensor.rawHumidity;

            doc["temp_level"] = sensor.temp_level;
            doc["hum_level"] = sensor.hum_level;

            doc["sensor_mode"] =
                sensor.testMode ? "test" : "real";

            // Lay ket qua TinyML da tinh tren ESP32
            TinyMLResult ai{};

            bool aiValid =
                getTinyMLResult(ai) &&
                ai.predictedClass >= 0 &&
                ai.predictedClass < 3 &&
                fabsf(ai.temperature -
                      sensor.temperature) < 0.01f &&
                fabsf(ai.humidity -
                      sensor.humidity) < 0.01f;

            doc["ai_valid"] = aiValid;

            if (aiValid)
            {
                doc["comfort"] =
                    labels[ai.predictedClass];

                float scores[] = {
                    ai.cold, ai.neutral, ai.hot
                };

                doc["confidence"] =
                    scores[ai.predictedClass] * 100;

                doc["inference_us"] = ai.inferenceUs;
            }

            // Lay trang thai LED hien tai
            bool led1, led2;

            if (getLedStates(led1, led2))
            {
                doc["led1_state"] = led1;
                doc["led2_state"] = led2;
            }

            char payload[512];

            serializeJson(
                doc, payload, sizeof(payload)
            );

            if (localClient.publish(TOPIC, payload))
            {
                Serial.print("[LOCAL MQTT] SENT: ");
                Serial.println(payload);
            }
            else
            {
                Serial.println(
                    "[LOCAL MQTT] Publish failed"
                );
            }
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
