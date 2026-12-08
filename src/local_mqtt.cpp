
#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <math.h>

#include "local_mqtt.h"
#include "espnow_control.h"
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

static const char* FAN_TOPIC =
    "iot/ESP32_001/fan/set";

static void onLocalMessage(
    char* topic,
    byte* payload,
    unsigned int length)
{
    if (strcmp(topic, FAN_TOPIC) != 0)
        return;

    if (length == 4 &&
        memcmp(payload, "AUTO", 4) == 0)
    {
        requestFanControl(FanCommand::Auto);
        Serial.println("[LOCAL MQTT] FAN AUTO");
    }
    else if (length == 2 &&
             memcmp(payload, "ON", 2) == 0)
    {
        requestFanControl(FanCommand::On);
        Serial.println("[LOCAL MQTT] FAN ON");
    }
    else if (length == 3 &&
             memcmp(payload, "OFF", 3) == 0)
    {
        requestFanControl(FanCommand::Off);
        Serial.println("[LOCAL MQTT] FAN OFF");
    }
    else
    {
        Serial.println("[LOCAL MQTT] INVALID FAN COMMAND");
    }
}

void local_mqtt_task(void *pvParameters)
{
    localClient.setServer(BROKER_IP, BROKER_PORT);
    localClient.setBufferSize(1024);
    localClient.setCallback(onLocalMessage);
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
                    if (!localClient.subscribe(FAN_TOPIC, 1))
                    {
                        Serial.println("[LOCAL MQTT] SUBSCRIBE FAILED");
                        localClient.disconnect();
                        vTaskDelay(pdMS_TO_TICKS(100));
                        continue;
                    }

                    Serial.println("[LOCAL MQTT] Subscribed FAN_TOPIC");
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

            StaticJsonDocument<768> doc;

            SensorSnapshot sensor;

            bool sensorValid =
                getDisplaySnapshot(&sensor) &&
                sensor.testMode == getTestMode();

            doc["sensor_valid"] = sensorValid;

            if (sensorValid)
            {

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

            }

            // Lay trang thai LED hien tai
            bool led1, led2;

            if (getLedStates(led1, led2))
            {
                doc["led1_state"] = led1;
                doc["led2_state"] = led2;
            }

            bool automatic, requested;
            int relay;

            getFanStatus(
                automatic,
                requested,
                relay
            );

            doc["fan_mode"] =
                automatic ? "AUTO" : "MANUAL";

            doc["fan_requested"] = requested;
            doc["fan_online"] = relay >= 0;

            if (relay >= 0)
            {
                doc["fan_state"] = relay == 1;
            }

            char payload[768];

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

