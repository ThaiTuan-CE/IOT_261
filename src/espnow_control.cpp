#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_idf_version.h>
#include <atomic>

#include "espnow_control.h"
#include "global.h"
#include "sensor_avg.h"
#include "published_snapshot.h"
#include "tinyml.h"
#include "temp_humi_monitor.h"
#include <math.h>

// MAC ESP32 FAN NODE COM11
static uint8_t fanMAC[] = {
    0x3C, 0x84, 0x27,
    0xF6, 0x69, 0x60
};

static bool espnowReady = false;
static bool sending = false;

static int lastChannel = -1;

static unsigned long lastInitAttempt = 0;
static unsigned long lastSendTime = 0;

static std::atomic<int> sendResult{-1};
static std::atomic<int> fanFeedback{-1};

static std::atomic<int> mqttFanRequest{0};
static std::atomic<int> fanSnapshot{0};

void requestFanControl(FanCommand command)
{
    mqttFanRequest.store(
        static_cast<int>(command)
    );
}

void getFanStatus(
    bool &automatic,
    bool &requested,
    int &relay)
{
    int status = fanSnapshot.load();

    automatic = (status & 1) != 0;
    requested = (status & 2) != 0;

    relay = (status & 4)
        ? ((status & 8) ? 1 : 0)
        : -1;
}

// Callback ket qua gui ESP-NOW
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)

static void onDataSent(
    const esp_now_send_info_t *info,
    esp_now_send_status_t status)

#else

static void onDataSent(
    const uint8_t *mac,
    esp_now_send_status_t status)

#endif
{
    sendResult.store(
        status == ESP_NOW_SEND_SUCCESS ? 1 : 0
    );
}

// Nhan phan hoi tu ESP32 FAN NODE
static void onFanFeedback(
    const esp_now_recv_info_t *info,
    const uint8_t *data,
    int len)
{
    if (info == nullptr ||
        data == nullptr ||
        len != 1)
        return;

    if (memcmp(info->src_addr, fanMAC, 6) != 0)
        return;

    if (data[0] == 0xA1)
    {
        fanFeedback.store(1);
    }
    else if (data[0] == 0xA0)
    {
        fanFeedback.store(0);
    }
}

// Khoi tao ESP-NOW
static bool initESPNow()
{
    if (esp_now_init() != ESP_OK)
    {
        Serial.println("[ESP-NOW] INIT FAILED");
        return false;
    }

    if (esp_now_register_send_cb(onDataSent)
        != ESP_OK)
    {
        Serial.println("[ESP-NOW] TX CALLBACK FAILED");
        esp_now_deinit();
        return false;
    }

    if (esp_now_register_recv_cb(onFanFeedback)
        != ESP_OK)
    {
        Serial.println("[ESP-NOW] RX CALLBACK FAILED");
        esp_now_deinit();
        return false;
    }

    esp_now_peer_info_t peer = {};

    memcpy(peer.peer_addr, fanMAC, 6);

    // Su dung kenh WiFi hien tai
    peer.channel = 0;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;

    if (esp_now_add_peer(&peer) != ESP_OK)
    {
        Serial.println("[ESP-NOW] ADD PEER FAILED");
        esp_now_deinit();
        return false;
    }

    Serial.println("========================");
    Serial.println("[ESP-NOW] SENDER READY");

    Serial.print("[ESP-NOW] YoloUNO MAC: ");
    Serial.println(WiFi.macAddress());

    Serial.println(
        "[ESP-NOW] Fan MAC: 3C:84:27:F6:69:60"
    );

    Serial.printf(
        "[ESP-NOW] WiFi Channel: %d\n",
        WiFi.channel()
    );

    Serial.println("Nhap 1: FAN ON");
    Serial.println("Nhap 0: FAN OFF");
    Serial.println("Nhap m: Xem WiFi Channel");
    Serial.println("========================");

    return true;
}

// Gui lenh bat/tat quat
static void sendFanCommand(bool state)
{
    if (!espnowReady ||
        WiFi.status() != WL_CONNECTED)
    {
        Serial.println("[ESP-NOW] NOT READY");
        return;
    }

    if (sending)
    {
        Serial.println("[ESP-NOW] BUSY");
        return;
    }

    uint8_t command = state ? 1 : 0;

    sending = true;
    lastSendTime = millis();

    esp_err_t result = esp_now_send(
        fanMAC,
        &command,
        sizeof(command)
    );

    if (result == ESP_OK)
    {
        Serial.print("[ESP-NOW] SEND FAN: ");
        Serial.println(state ? "ON" : "OFF");
    }
    else
    {
        sending = false;

        Serial.printf(
            "[ESP-NOW] SEND ERROR: %s\n",
            esp_err_to_name(result)
        );
    }
}


void espnow_control_loop()
{
    static bool autoMode = false;
    static bool desiredFan = false;

    static int appliedFan = -1;
    static unsigned long lastFeedbackAt = 0;
    static int lastRequested = -1;
    static int candidate = -1;

    static unsigned long lastAttempt = 0;
    static unsigned long lastAICheck = 0;
    static unsigned long candidateSince = 0;
    static unsigned long lastValidAI = 0;

    unsigned long now = millis();

    // Ket qua gui ESP-NOW
    int result = sendResult.exchange(-1);

    if (result >= 0)
    {
        sending = false;

        Serial.println(
            result == 1
            ? "[ESP-NOW] DELIVERY SUCCESS"
            : "[ESP-NOW] DELIVERY FAILED"
        );
    }

    // Phan hoi trang thai relay
    int feedback = fanFeedback.exchange(-1);

    if (feedback >= 0)
    {
        appliedFan = feedback;
        lastFeedbackAt = now;

        Serial.print("[FEEDBACK RX] FAN: ");
        Serial.println(feedback == 1 ? "ON" : "OFF");
    }

    // Timeout gui goi tin
    if (sending && now - lastSendTime >= 2000)
    {
        sending = false;
        Serial.println("[ESP-NOW] SEND TIMEOUT");
    }

    // Cho ket noi WiFi
    if (WiFi.status() != WL_CONNECTED)
    {
        appliedFan = -1;
        lastRequested = -1;

        fanSnapshot.store(
            (autoMode ? 1 : 0) |
            (desiredFan ? 2 : 0)
        );

        return;
    }

    // Khoi tao ESP-NOW
    if (!espnowReady)
    {
        if (now - lastInitAttempt < 2000)
            return;

        lastInitAttempt = now;

        espnowReady = initESPNow();

        if (!espnowReady)
            return;

        Serial.println("[FAN] Default mode: MANUAL");
        Serial.println("a: AUTO MODE");
        Serial.println("1: MANUAL ON");
        Serial.println("0: MANUAL OFF");
        Serial.println("m: Show status");
    }

    // Theo doi kenh WiFi
    int currentChannel = WiFi.channel();

    if (currentChannel != lastChannel)
    {
        lastChannel = currentChannel;

        Serial.printf(
            "[ESP-NOW] Current Channel: %d\n",
            currentChannel
        );
    }

    // Dieu khien thu cong bang Serial
    int pending = mqttFanRequest.exchange(0);

    if (pending != 0 || Serial.available())
    {
        char ch;

        if (pending != 0)
        {
            ch = pending == 1 ? 'a' :
                 pending == 2 ? '1' : '0';

            Serial.println("[FAN] MQTT COMMAND");
        }
        else
        {
            ch = Serial.read();
        }

        if (ch == 'a' || ch == 'A')
        {
            autoMode = true;
            candidate = -1;
            lastValidAI = now;

            Serial.println("[FAN MODE] AUTO");
        }

        else if (ch == '1')
        {
            autoMode = false;
            desiredFan = true;

            Serial.println("[FAN MODE] MANUAL");
            Serial.println("[MANUAL] FAN ON");
        }

        else if (ch == '0')
        {
            autoMode = false;
            desiredFan = false;

            Serial.println("[FAN MODE] MANUAL");
            Serial.println("[MANUAL] FAN OFF");
        }

        else if (ch == 'm')
        {
            Serial.println("====================");

            Serial.print("MODE: ");
            Serial.println(autoMode ? "AUTO" : "MANUAL");

            Serial.print("FAN REQUEST: ");
            Serial.println(desiredFan ? "ON" : "OFF");

            Serial.print("RELAY FEEDBACK: ");

            if (appliedFan < 0)
                Serial.println("UNKNOWN");
            else
                Serial.println(appliedFan ? "ON" : "OFF");

            Serial.printf(
                "WiFi Channel: %d\n",
                WiFi.channel()
            );

            Serial.println("====================");
        }
    }

    // AUTO MODE - lay ket qua TinyML
    if (autoMode && now - lastAICheck >= 250)
    {
        lastAICheck = now;

        SensorSnapshot sensor;
        TinyMLResult ai{};

        bool valid =
            getDisplaySnapshot(&sensor) &&
            sensor.testMode == getTestMode() &&
            getTinyMLResult(ai) &&
            ai.predictedClass >= 0 &&
            ai.predictedClass < 3 &&
            fabsf(ai.temperature -
                  sensor.temperature) < 0.01f &&
            fabsf(ai.humidity -
                  sensor.humidity) < 0.01f;

        if (valid)
        {
            lastValidAI = now;

            // Class 0: COLD
            // Class 1: NEUTRAL
            // Class 2: HOT
            int target = ai.predictedClass == 2 ? 1 : 0;

            if (target != candidate)
            {
                candidate = target;
                candidateSince = now;
            }

            // Cho ket qua on dinh 2 giay
            if (now - candidateSince >= 2000 &&
                desiredFan != (candidate == 1))
            {
                desiredFan = candidate == 1;

                Serial.printf(
                    "[AUTO] AI Class: %d | T: %.1f | H: %.1f\n",
                    ai.predictedClass,
                    ai.temperature,
                    ai.humidity
                );

                Serial.print("[AUTO] FAN: ");
                Serial.println(desiredFan ? "ON" : "OFF");
            }
        }
        else
        {
            candidate = -1;

            // Khong co ket qua hop le trong 10 giay
            if (now - lastValidAI >= 10000 &&
                desiredFan)
            {
                desiredFan = false;

                Serial.println(
                    "[AUTO] AI INVALID - FAN OFF"
                );
            }
        }
    }

    if (appliedFan >= 0 &&
        now - lastFeedbackAt >= 12000)
    {
        appliedFan = -1;
        Serial.println("[FAN] FEEDBACK LOST");
    }

    int snapshot =
        (autoMode ? 1 : 0) |
        (desiredFan ? 2 : 0) |
        (appliedFan >= 0 ? 4 : 0) |
        (appliedFan == 1 ? 8 : 0);

    fanSnapshot.store(snapshot);

    int target = desiredFan ? 1 : 0;

    // Gui lai neu chua co phan hoi
    bool needRetry =
        appliedFan != target &&
        now - lastAttempt >= 1000;

    // Dong bo trang thai moi 5 giay
    bool needRefresh =
        now - lastAttempt >= 5000;

    if (!sending &&
        (target != lastRequested ||
         needRetry ||
         needRefresh))
    {
        lastRequested = target;
        lastAttempt = now;

        sendFanCommand(desiredFan);
    }
}


