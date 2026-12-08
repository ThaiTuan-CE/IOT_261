#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_idf_version.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#define ESPNOW_CHANNEL 6
#define RELAY_PIN 4

#define RELAY_ON HIGH
#define RELAY_OFF LOW

QueueHandle_t commandQueue = nullptr;

bool fanState = false;
bool espnowReady = false;

// Xu ly lenh nhan duoc
void processPacket(const uint8_t *data, int len)
{
    if (len != 1 || commandQueue == nullptr)
        return;

    uint8_t command = data[0];

    if (command != 0 && command != 1)
        return;

    xQueueOverwrite(commandQueue, &command);
}

// Callback tuong thich Arduino ESP32 Core 2.x va 3.x
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 0)

void onDataRecv(
    const esp_now_recv_info_t *info,
    const uint8_t *data,
    int len)
{
    processPacket(data, len);
}

#else

void onDataRecv(
    const uint8_t *mac,
    const uint8_t *data,
    int len)
{
    processPacket(data, len);
}

#endif

// Cap nhat trang thai quat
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
// In thong tin thiet bi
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
    // Khoi tao relay
    digitalWrite(RELAY_PIN, RELAY_OFF);
    pinMode(RELAY_PIN, OUTPUT);
    digitalWrite(RELAY_PIN, RELAY_OFF);

    Serial.begin(115200);
    delay(2000);

    commandQueue = xQueueCreate(1, sizeof(uint8_t));

    if (commandQueue == nullptr) {
        Serial.println("QUEUE INIT FAILED");
        return;
    }

    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);

    esp_err_t result = esp_wifi_set_channel(
        ESPNOW_CHANNEL,
        WIFI_SECOND_CHAN_NONE
    );

    if (result != ESP_OK) {
        Serial.println("SET CHANNEL FAILED");
        return;
    }

    if (esp_now_init() != ESP_OK) {
        Serial.println("ESP-NOW INIT FAILED");
        return;
    }

    if (esp_now_register_recv_cb(onDataRecv) != ESP_OK) {
        Serial.println("REGISTER CALLBACK FAILED");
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
    // Test truc tiep bang Serial Monitor
    if (Serial.available()) {
        char c = Serial.read();

        if (c == '1') {
            Serial.println("[SERIAL TEST]");
            setFan(true);
        }

        if (c == '0') {
            Serial.println("[SERIAL TEST]");
            setFan(false);
        }

        if (c == 'm') {
            printInfo();
        }
    }

    // Nhan lenh tu ESP-NOW
    uint8_t command;

    if (espnowReady &&
        xQueueReceive(commandQueue, &command, 0) == pdTRUE) {

        Serial.println("[ESP-NOW] Received command");

        setFan(command == 1);
    }

    delay(10);
}