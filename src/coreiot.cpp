#include "coreiot.h"
#include "sensor_avg.h"
#include "global.h"

// ----------- CONFIGURATION -----------
const char* coreIOT_Server = "app.coreiot.io";
const char* coreIOT_Token = "uwavo5f7rzgrep1z0wkj";
const int mqttPort = 1883;
// -------------------------------------

WiFiClient espClient;
PubSubClient client(espClient);

static const char* TELEMETRY_TOPIC =
    "v1/devices/me/telemetry";

static const unsigned long PUBLISH_INTERVAL = 10000;
static const unsigned long MAX_BACKOFF = 30000;


// Kiem tra WiFi
static bool wifiReady()
{
    return isWifiConnected &&
           WiFi.status() == WL_CONNECTED;
}


// Ket noi MQTT mot lan
void reconnect()
{
    if (!wifiReady() || client.connected())
        return;

    Serial.println("[MQTT] Attempting connection...");

    String clientId = "YoloUNO-" + WiFi.macAddress();

    if (client.connect(clientId.c_str(),
                       coreIOT_Token, NULL))
    {
        Serial.println("[MQTT] Connected to CoreIOT!");

        client.subscribe("v1/devices/me/rpc/request/+");
    }
    else
    {
        Serial.printf("[MQTT] Failed, rc=%d\n",
                      client.state());
    }
}


// Xu ly RPC - giu chuc nang cua thay
void callback(char* topic,
              byte* payload,
              unsigned int length)
{
    Serial.printf("[RPC] Topic: %s\n", topic);

    StaticJsonDocument<256> doc;

    DeserializationError error =
        deserializeJson(doc, payload, length);

    if (error)
    {
        Serial.println("[RPC] Invalid JSON");
        return;
    }

    const char* method = doc["method"];

    if (method == NULL)
        return;

    if (strcmp(method, "setStateLED") == 0)
    {
        const char* params = doc["params"];

        if (params == NULL)
            return;

        if (strcmp(params, "ON") == 0)
        {
            Serial.println("Device turned ON.");
            // TODO
        }
        else
        {
            Serial.println("Device turned OFF.");
            // TODO
        }
    }
    else
    {
        Serial.printf("[RPC] Unknown method: %s\n",
                      method);
    }
}


// Cau hinh MQTT
void setup_coreiot()
{
    client.setServer(coreIOT_Server, mqttPort);
    client.setCallback(callback);

    client.setSocketTimeout(2);
    client.setKeepAlive(30);
}


// Gui canh bao danger
static bool publishAlarm(const char* alarmType,
                         uint32_t eventId)
{
    if (!wifiReady() || !client.connected())
        return false;

    String payload =
        "{\"alarm\":\"" + String(alarmType) +
        "\",\"alarm_event_id\":" + String(eventId) +
        "}";

    bool success = client.publish(
        TELEMETRY_TOPIC,
        payload.c_str()
    );

    if (success)
    {
        Serial.printf("[MQTT][ALARM] %s\n",
                      payload.c_str());
    }
    else
    {
        Serial.println("[MQTT] Alarm publish failed");
    }

    return success;
}


// Task MQTT - Exercise 5
void coreiot_task(void *pvParameters)
{
    Serial.println("[MQTT] Task started");

    setup_coreiot();

    // So su kien da gui thanh cong
    // Khong reset khi nhan BOOT
    uint32_t sentTempDanger = 0;
    uint32_t sentHumDanger = 0;

    while (1)
    {
        Serial.println("[MQTT] Waiting for semaphore...");

        xSemaphoreTake(
            xBinarySemaphoreInternet,
            portMAX_DELAY
        );

        Serial.println("[MQTT] Semaphore received");

        unsigned long lastPublish =
            millis() - PUBLISH_INTERVAL;

        unsigned long lastReconnect = millis();

        unsigned long retryWait = 0;
        unsigned long backoff = 1000;

        while (isWifiConnected)
        {
            // 1. Kiem tra WiFi
            if (!wifiReady())
            {
                client.disconnect();
                espClient.stop();

                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            // 2. Ket noi MQTT va back-off
            if (!client.connected())
            {
                if (millis() - lastReconnect >= retryWait)
                {
                    reconnect();

                    lastReconnect = millis();

                    if (!wifiReady())
                        break;

                    if (client.connected())
                    {
                        backoff = 1000;
                        retryWait = 0;

                        // Gui ngay khi vua ket noi
                        lastPublish =
                            millis() - PUBLISH_INTERVAL;
                    }
                    else
                    {
                        retryWait = backoff;

                        Serial.printf(
                            "[MQTT] Retry after %lu ms\n",
                            retryWait
                        );

                        backoff *= 2;

                        if (backoff > MAX_BACKOFF)
                            backoff = MAX_BACKOFF;
                    }
                }

                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            // 3. Duy tri ket noi MQTT
            if (!client.loop())
            {
                espClient.stop();

                lastReconnect = millis();
                retryWait = 1000;

                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            if (!wifiReady())
                break;

            // 4. Lay du lieu trung binh va muc canh bao
            SensorSnapshot data;

            if (!getSensorSnapshot(&data))
            {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            // 5. Gui telemetry moi 10 giay
            if (millis() - lastPublish >= PUBLISH_INTERVAL)
            {
                String payload =
                    "{\"temperature\":" +
                    String(data.temperature, 2) +

                    ",\"humidity\":" +
                    String(data.humidity, 2) +

                    ",\"temp_level\":\"" +
                    String(data.temp_level) +

                    "\",\"hum_level\":\"" +
                    String(data.hum_level) +

                    "\"}";

                if (!wifiReady())
                    break;

                if (client.publish(
                        TELEMETRY_TOPIC,
                        payload.c_str()))
                {
                    Serial.printf(
                        "[MQTT][%lu ms] Telemetry: %s\n",
                        millis(),
                        payload.c_str()
                    );
                }
                else
                {
                    Serial.println("[MQTT] Publish failed");

                    espClient.stop();

                    lastReconnect = millis();
                    retryWait = 1000;

                    vTaskDelay(pdMS_TO_TICKS(100));
                    continue;
                }

                lastPublish = millis();
            }

            // 6. Gui canh bao nhiet do
            if (sentTempDanger < data.tempDangerCount)
            {
                if (publishAlarm(
                        "temperature_danger",
                        sentTempDanger + 1))
                {
                    sentTempDanger++;
                }
                else
                {
                    espClient.stop();
                    lastReconnect = millis();
                    retryWait = 1000;

                    vTaskDelay(pdMS_TO_TICKS(100));
                    continue;
                }
            }

            // 7. Gui canh bao do am
            if (sentHumDanger < data.humDangerCount)
            {
                if (publishAlarm(
                        "humidity_danger",
                        sentHumDanger + 1))
                {
                    sentHumDanger++;
                }
                else
                {
                    espClient.stop();
                    lastReconnect = millis();
                    retryWait = 1000;

                    vTaskDelay(pdMS_TO_TICKS(100));
                    continue;
                }
            }

            vTaskDelay(pdMS_TO_TICKS(100));
        }

        // 8. Nhan BOOT - ngat MQTT
        client.disconnect();
        espClient.stop();

        Serial.println("[MQTT] Stopped - Return to AP");

        // Quay lai cho semaphore
    }
}