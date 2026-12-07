#include "coreiot.h"
#include "sensor_avg.h"
#include "global.h"
#include "tinyml.h"
#include "led_control.h"
#include "temp_humi_monitor.h"

WiFiClient espClient;
PubSubClient client(espClient);

// These strings belong to the MQTT task only. Keep the host string alive
// because PubSubClient stores its c_str() pointer.
static String mqttHost;
static String mqttToken;
static uint16_t mqttPort = 1883;
static uint32_t mqttSession = 0;
static const char *TELEMETRY_TOPIC = "v1/devices/me/telemetry";
static const unsigned long PUBLISH_INTERVAL = 10000;
static const unsigned long TEST_PUBLISH_INTERVAL = 1000;
static const unsigned long MAX_BACKOFF = 30000;
static bool ledAttributesValid = false;
static bool lastLed1 = false, lastLed2 = false, lastTestMode = false;
static unsigned long lastLedPublishAttempt = 0;

static bool wifiReady()
{
    return isWifiConnected.load() && wifiSession.load() == mqttSession &&
           WiFi.status() == WL_CONNECTED;
}

void reconnect()
{
    if (!wifiReady() || client.connected()) return;
    Serial.println("[MQTT] Attempting connection...");
    String clientId = "YoloUNO-" + WiFi.macAddress();
    if (client.connect(clientId.c_str(), mqttToken.c_str(), NULL))
    {
        Serial.println("[MQTT] Connected to CoreIOT!");
        if (!client.subscribe("v1/devices/me/rpc/request/+")) {
            Serial.println("[RPC] Subscribe failed; reconnecting");
            client.disconnect();
            espClient.stop();
            return;
        }
        ledAttributesValid = false;
        lastLedPublishAttempt = millis() - 1000;
    }
    else
    {
        Serial.printf("[MQTT] Failed, rc=%d\n", client.state());
    }
}

// Publish actual commanded LED states as client-side attributes.
// Called only by the MQTT task, never by the WebServer task.
static void publishLedStatesIfChanged()
{
    if (!wifiReady() || !client.connected()) return;
    bool a, b;
    if (!getLedStates(a, b)) return;
    bool test = getTestMode();
    if (ledAttributesValid && a == lastLed1 && b == lastLed2 && test == lastTestMode) return;
    if (millis() - lastLedPublishAttempt < 1000) return;
    lastLedPublishAttempt = millis();
    StaticJsonDocument<192> doc;
    doc["led1_state"] = a;
    doc["led2_state"] = b;
    doc["test_mode"] = test;
    char json[128];
    serializeJson(doc, json, sizeof(json));
    if (client.publish("v1/devices/me/attributes", json)) {
        lastLed1 = a;
        lastLed2 = b;
        lastTestMode = test;
        ledAttributesValid = true;
        Serial.printf("[MQTT][LED] %s\n", json);
    }
}

static bool parseLedValue(JsonVariantConst value, bool &on)
{
    if (value.is<bool>()) { on = value.as<bool>(); return true; }
    if (value.is<int>()) {
        int n = value.as<int>();
        if (n == 0 || n == 1) { on = n == 1; return true; }
    }
    if (value.is<const char*>()) {
        const char *str = value.as<const char*>();
        if (!strcmp(str, "ON") || !strcmp(str, "true") || !strcmp(str, "1")) { on = true; return true; }
        if (!strcmp(str, "OFF") || !strcmp(str, "false") || !strcmp(str, "0")) { on = false; return true; }
    }
    return false;
}

void callback(char* topic, byte* payload, unsigned int length)
{
    const char *prefix = "v1/devices/me/rpc/request/";
    if (strncmp(topic, prefix, strlen(prefix)) != 0 || !wifiReady()) return;
    // Copy the request ID before publishing (PubSubClient uses a shared buffer).
    String responseTopic = String("v1/devices/me/rpc/response/") + (topic + strlen(prefix));
    StaticJsonDocument<256> doc;
    if (deserializeJson(doc, payload, length)) {
        client.publish(responseTopic.c_str(), "{\"error\":\"Invalid JSON\"}");
        return;
    }
    const char *method = doc["method"] | "";
    if (!strcmp(method,"getTestMode") || !strcmp(method,"setTestMode")) {
        if (!strcmp(method,"setTestMode")) {
            bool test;
            if (!parseLedValue(doc["params"],test)) {
                client.publish(responseTopic.c_str(),"{\"error\":\"Invalid mode\"}");
                return;
            }
            setTestMode(test);
            Serial.printf("[RPC] Test mode requested: %s\n",test?"TEST":"REAL");
        }
        client.publish(responseTopic.c_str(),getTestMode()?"true":"false");
        return;
    }
    uint8_t led = 0;
    bool write = false;
    if (!strcmp(method, "setLed1") || !strcmp(method, "setStateLED")) { led = 1; write = true; }
    else if (!strcmp(method, "setLed2")) { led = 2; write = true; }
    else if (!strcmp(method, "getLed1")) led = 1;
    else if (!strcmp(method, "getLed2")) led = 2;
    else {
        client.publish(responseTopic.c_str(), "{\"error\":\"Unknown method\"}");
        return;
    }
    if (write) {
        bool on;
        if (!parseLedValue(doc["params"], on)) {
            client.publish(responseTopic.c_str(), "{\"error\":\"Invalid LED value\"}");
            return;
        }
        if (!setLedState(led, on)) {
            client.publish(responseTopic.c_str(), "{\"error\":\"LED busy\"}");
            return;
        }
    }
    bool a, b;
    if (!getLedStates(a, b)) {
        client.publish(responseTopic.c_str(), "{\"error\":\"LED busy\"}");
        return;
    }
    bool state = led == 1 ? a : b;
    Serial.printf("[RPC] %s -> LED%u %s\n", method, (unsigned)led, state ? "ON" : "OFF");
    // Boolean response for two-way RPC (including getLed1/getLed2).
    client.publish(responseTopic.c_str(), state ? "true" : "false");
}

void setup_coreiot()
{
    client.setCallback(callback);
    client.setSocketTimeout(2);
    client.setKeepAlive(30);
    if (!client.setBufferSize(512))
        Serial.println("[MQTT] Buffer allocation failed!");
}

static bool publishAlarm(const char* alarmType, uint32_t eventId)
{
    if (!wifiReady() || !client.connected()) return false;
    String payload = "{\"alarm\":\"" + String(alarmType) +
                     "\",\"alarm_event_id\":" + String(eventId) + "}";
    bool success = client.publish(TELEMETRY_TOPIC, payload.c_str());
    if (success) Serial.printf("[MQTT][ALARM] %s\n", payload.c_str());
    else Serial.println("[MQTT] Alarm publish failed");
    return success;
}

void coreiot_task(void *pvParameters)
{
    Serial.println("[MQTT] Task started");
    setup_coreiot();
    uint32_t sentTempDanger = 0;
    uint32_t sentHumDanger = 0;

    while (1)
    {
        Serial.println("[MQTT] Waiting for semaphore...");
        xSemaphoreTake(xBinarySemaphoreInternet, portMAX_DELAY);
        mqttSession = wifiSession.load();
        // A stale semaphore can remain after BOOT; ignore it if offline.
        if (!wifiReady()) continue;
        Serial.println("[MQTT] Semaphore received");

        // Read one synchronized snapshot; RAM config also works if save failed.
        DeviceConfig config;
        getDeviceConfig(config);
        if (config.coreiot_token.isEmpty() || config.coreiot_server.isEmpty() ||
            config.coreiot_port == 0)
        {
            Serial.println("[MQTT] Missing configuration - use Web Settings");
            continue;
        }
        if (!wifiReady()) continue;
        mqttHost = config.coreiot_server;
        mqttToken = config.coreiot_token;
        mqttPort = config.coreiot_port;
        client.setServer(mqttHost.c_str(), mqttPort);
        Serial.printf("[MQTT] Server: %s:%u\n", mqttHost.c_str(), (unsigned)mqttPort);

        unsigned long lastPublish = millis() - PUBLISH_INTERVAL;
        bool publishedGeneration = false;
        uint32_t lastGeneration = 0;
        unsigned long lastReconnect = millis();
        unsigned long retryWait = 0;
        unsigned long backoff = 1000;

        while (isWifiConnected.load() && wifiSession.load() == mqttSession)
        {
            if (!wifiReady())
            {
                client.disconnect();
                espClient.stop();
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            if (!client.connected())
            {
                if (millis() - lastReconnect >= retryWait)
                {
                    reconnect();
                    lastReconnect = millis();
                    if (!wifiReady()) break;
                    if (client.connected())
                    {
                        backoff = 1000;
                        retryWait = 0;
                        lastPublish = millis() - PUBLISH_INTERVAL;
                        publishedGeneration = false;
                    }
                    else
                    {
                        retryWait = backoff;
                        Serial.printf("[MQTT] Retry after %lu ms\n", retryWait);
                        backoff *= 2;
                        if (backoff > MAX_BACKOFF) backoff = MAX_BACKOFF;
                    }
                }
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            if (!client.loop())
            {
                espClient.stop();
                lastReconnect = millis();
                retryWait = 1000;
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            if (!wifiReady()) break;
            publishLedStatesIfChanged();

            SensorSnapshot data;
            if (!getSensorSnapshot(&data) || data.testMode != getTestMode())
            {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            const unsigned long interval = data.testMode ? TEST_PUBLISH_INTERVAL : PUBLISH_INTERVAL;
            if (!publishedGeneration || data.generation != lastGeneration || millis() - lastPublish >= interval)
            {
                String payload = "{\"temperature\":" + String(data.temperature, 2) +
                    ",\"humidity\":" + String(data.humidity, 2) +
                    ",\"temp_level\":\"" + String(data.temp_level) +
                    "\",\"hum_level\":\"" + String(data.hum_level) +
                    "\",\"sensor_mode\":\"" + String(data.testMode?"test":"real") + "\"}";
                if (!wifiReady()) break;
                if (client.publish(TELEMETRY_TOPIC, payload.c_str()))
                    Serial.printf("[MQTT][%lu ms] Telemetry: %s\n", millis(), payload.c_str());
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
                lastGeneration = data.generation;
                publishedGeneration = true;
            }
            if (sentTempDanger < data.tempDangerCount)
            {
                if (publishAlarm("temperature_danger", sentTempDanger + 1)) sentTempDanger++;
                else
                {
                    espClient.stop();
                    lastReconnect = millis();
                    retryWait = 1000;
                    vTaskDelay(pdMS_TO_TICKS(100));
                    continue;
                }
            }
            if (sentHumDanger < data.humDangerCount)
            {
                if (publishAlarm("humidity_danger", sentHumDanger + 1)) sentHumDanger++;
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
        client.disconnect();
        espClient.stop();
        Serial.println("[MQTT] Stopped - waiting for Wi-Fi");
    }
}
