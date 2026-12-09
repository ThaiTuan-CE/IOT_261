#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#define ESPNOW_CHANNEL 6
#define RELAY_PIN 4
#define RELAY_ON HIGH
#define RELAY_OFF LOW

// MAC YoloUNO COM10
static uint8_t yoloMAC[] = {
    0x10, 0x20, 0xBA,
    0x06, 0x17, 0xE8
};

QueueHandle_t commandQueue = nullptr;

bool fanState = false;
bool espnowReady = false;

// Nhan lenh tu YoloUNO
void onDataRecv(
    const esp_now_recv_info_t *info,
    const uint8_t *data,
    int len)
{
    if (info == nullptr ||
        data == nullptr ||
        len != 1 ||
        commandQueue == nullptr)
        return;

    // Chi nhan lenh tu YoloUNO
    if (memcmp(info->src_addr, yoloMAC, 6) != 0)
        return;

    uint8_t command = data[0];

    if (command != 0 && command != 1)
        return;

    xQueueOverwrite(commandQueue, &command);
}

// Dieu khien relay
void setFan(bool state)
{
    fanState = state;

    digitalWrite(
        RELAY_PIN,
        fanState ? RELAY_ON : RELAY_OFF
    );

    Serial.print("[FAN] STATE: ");
    Serial.println(fanState ? "ON" : "OFF");
}

// Gui trang thai ve YoloUNO
void sendFanFeedback()
{
    if (!espnowReady)
        return;

    uint8_t feedback = fanState ? 0xA1 : 0xA0;

    esp_err_t result = esp_now_send(
        yoloMAC,
        &feedback,
        sizeof(feedback)
    );

    if (result == ESP_OK)
    {
        Serial.print("[FEEDBACK TX] FAN: ");
        Serial.println(fanState ? "ON" : "OFF");
    }
    else
    {
        Serial.printf(
            "[FEEDBACK TX] ERROR: %s\n",
            esp_err_to_name(result)
        );
    }
}

void printInfo()
{
    Serial.println("========================");
    Serial.println("ESP32 FAN NODE");

    Serial.print("MAC Address: ");
    Serial.println(WiFi.macAddress());

    Serial.print("WiFi Channel: ");
    Serial.println(WiFi.channel());

    Serial.println(
        espnowReady ? "ESP-NOW READY"
                    : "ESP-NOW NOT READY"
    );

    Serial.print("FAN STATE: ");
    Serial.println(fanState ? "ON" : "OFF");

    Serial.println("========================");
}

void setup()
{
    digitalWrite(RELAY_PIN, RELAY_OFF);
    pinMode(RELAY_PIN, OUTPUT);
    digitalWrite(RELAY_PIN, RELAY_OFF);

    Serial.begin(115200);
    delay(2000);

    commandQueue = xQueueCreate(
        1, sizeof(uint8_t)
    );

    if (commandQueue == nullptr)
    {
        Serial.println("QUEUE INIT FAILED");
        return;
    }

    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);

    if (esp_wifi_set_channel(
        ESPNOW_CHANNEL,
        WIFI_SECOND_CHAN_NONE) != ESP_OK)
    {
        Serial.println("SET CHANNEL FAILED");
        return;
    }

    if (esp_now_init() != ESP_OK)
    {
        Serial.println("ESP-NOW INIT FAILED");
        return;
    }

    if (esp_now_register_recv_cb(onDataRecv)
        != ESP_OK)
    {
        Serial.println("CALLBACK FAILED");
        return;
    }

    // Dang ky YoloUNO de gui phan hoi
    esp_now_peer_info_t peer = {};

    memcpy(peer.peer_addr, yoloMAC, 6);

    peer.channel = ESPNOW_CHANNEL;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;

    if (esp_now_add_peer(&peer) != ESP_OK)
    {
        Serial.println("ADD YOLO PEER FAILED");
        return;
    }

    espnowReady = true;

    printInfo();

    Serial.println("Nhap 1: Test FAN ON");
    Serial.println("Nhap 0: Test FAN OFF");
    Serial.println("Nhap m: Xem lai MAC");
    Serial.println("Waiting for ESP-NOW...");
}

void loop()
{
    // Test truc tiep bang Serial
    if (Serial.available())
    {
        char c = Serial.read();

        if (c == '1')
        {
            Serial.println("[SERIAL TEST]");
            setFan(true);
            sendFanFeedback();
        }

        if (c == '0')
        {
            Serial.println("[SERIAL TEST]");
            setFan(false);
            sendFanFeedback();
        }

        if (c == 'm')
        {
            printInfo();
        }
    }

    // Nhan lenh tu YoloUNO
    uint8_t command;

    if (espnowReady &&
        xQueueReceive(commandQueue, &command, 0)
        == pdTRUE)
    {
        Serial.println("[ESP-NOW] Received command");

        setFan(command == 1);

        // Gui phan hoi sau khi dieu khien relay
        sendFanFeedback();
    }

    delay(10);
}

