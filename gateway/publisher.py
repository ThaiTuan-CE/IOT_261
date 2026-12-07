
import paho.mqtt.client as mqtt
import json
import time

client = mqtt.Client("TestPublisher")
client.connect("127.0.0.1", 1883, 60)
client.loop_start()

while True:
    data = {
        "temperature": 28.5,
        "humidity": 65.0,
        "comfort": "NEUTRAL"
    }

    payload = json.dumps(data)

    client.publish(
        "iot/ESP32_001/telemetry",
        payload
    )

    print("[SENT]", payload)

    time.sleep(5)
