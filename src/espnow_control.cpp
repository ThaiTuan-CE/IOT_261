#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_idf_version.h>
#include <atomic>

#include "espnow_control.h"

// MAC cua ESP32 so 2
static uint8_t fanMAC[] = {
    0x3C, 0x84, 0x27,
    0xF6, 0x69, 0x60
};

static bool espnowReady = false;
static bool sending = false;

static int lastChannel = -1;

static unsigned long lastInitAttempt = 0;

// -1: Chua co ket qua
//  0: Gui that bai
//  1: Gui thanh cong
static std::atomic<int> sendResult{-1};

// Callback ESP-NOW tuong thich IDF cu va moi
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

// Khoi tao ESP-NOW sau khi da ket noi WiFi
static bool initESPNow()
{
    if (esp_now_init() != ESP_OK)
    {
        Serial.println("[ESP-NOW] INIT FAILED");
        return false;
    }

    if (esp_now_register_send_cb(onDataSent) != ESP_OK)
    {
        Serial.println("[ESP-NOW] CALLBACK FAILED");
        esp_now_deinit();
        return false;
    }

    esp_now_peer_info_t peer = {};

    memcpy(peer.peer_addr, fanMAC, 6);

    // Dung kenh WiFi hien tai cua YoloUNO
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

    Serial.print("[ESP-NOW] WiFi Channel: ");
    Serial.println(WiFi.channel());

    Serial.println("Nhap 1: FAN ON");
    Serial.println("Nhap 0: FAN OFF");
    Serial.println("Nhap m: Xem WiFi Channel");
    Serial.println("========================");

    return true;
}

// Gui lenh bat/tat quat
static void sendFanCommand(bool state)
{
    if (!espnowReady || WiFi.status() != WL_CONNECTED)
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
    // Kiem tra ket qua gui tu callback
    int result = sendResult.exchange(-1);

    if (result >= 0)
    {
        sending = false;

        if (result == 1)
        {
            Serial.println(
                "[ESP-NOW] DELIVERY SUCCESS"
            );
        }
        else
        {
            Serial.println(
                "[ESP-NOW] DELIVERY FAILED"
            );
        }
    }

    // Cho YoloUNO ket noi WiFi
    if (WiFi.status() != WL_CONNECTED)
        return;

    // Khoi tao ESP-NOW
    if (!espnowReady)
    {
        if (millis() - lastInitAttempt < 2000)
            return;

        lastInitAttempt = millis();

        espnowReady = initESPNow();

        if (!espnowReady)
            return;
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

    // Test gui lenh bang Serial Monitor
    if (Serial.available())
    {
        char c = Serial.read();

        if (c == '1')
        {
            sendFanCommand(true);
        }

        if (c == '0')
        {
            sendFanCommand(false);
        }

        if (c == 'm')
        {
            Serial.print("[ESP-NOW] WiFi Channel: ");
            Serial.println(WiFi.channel());
        }
    }
}