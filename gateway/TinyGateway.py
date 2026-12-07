import paho.mqtt.client as mqtt
import json
import time
from pathlib import Path
from dotenv import dotenv_values

LOCAL_HOST = "127.0.0.1"
LOCAL_PORT = 1883
LOCAL_TOPIC = "iot/+/telemetry"

CLOUD_HOST = "app.coreiot.io"
CLOUD_PORT = 1883

TOKEN = dotenv_values(Path(__file__).parent / ".env")["COREIOT_GATEWAY_TOKEN"].strip()

registered_devices = set()

def on_cloud_connect(client, userdata, flags, rc):
    if rc == 0:
        registered_devices.clear()
        print("[COREIOT] Connected!")
    else:
        print("[COREIOT] Failed:", rc)

def on_local_connect(client, userdata, flags, rc):
    if rc == 0:
        print("[LOCAL] Connected!")
        client.subscribe(LOCAL_TOPIC)
    else:
        print("[LOCAL] Failed:", rc)

def on_local_message(client, userdata, msg):
    try:
        data = json.loads(msg.payload.decode())

        if not isinstance(data, dict):
            return

        device_name = msg.topic.split("/")[1] + "_Gateway"

        print("[LOCAL RX]", device_name, data)

        if not cloud_client.is_connected():
            print("[COREIOT] Not connected")
            return

        if device_name not in registered_devices:
            result = cloud_client.publish(
                "v1/gateway/connect",
                json.dumps({"device": device_name}),
                qos=1
            )

            if result.rc != mqtt.MQTT_ERR_SUCCESS:
                print("[REGISTER] Failed:", result.rc)
                return

            registered_devices.add(device_name)
            print("[REGISTERED]", device_name)

        payload = {
            device_name: [{
                "ts": int(time.time() * 1000),
                "values": data
            }]
        }

        result = cloud_client.publish(
            "v1/gateway/telemetry",
            json.dumps(payload),
            qos=1
        )

        if result.rc == mqtt.MQTT_ERR_SUCCESS:
            print("[COREIOT TX] Queued:", device_name)
        else:
            print("[COREIOT TX] Failed:", result.rc)

        cloud_client.publish(
            "v1/devices/me/telemetry",
            json.dumps({"gateway_online": True}),
            qos=1
        )

    except Exception as e:
        print("[ERROR]", e)

cloud_client = mqtt.Client("IOT_261_Gateway")
cloud_client.username_pw_set(TOKEN)
cloud_client.on_connect = on_cloud_connect

local_client = mqtt.Client("IOT_Local_Gateway")
local_client.on_connect = on_local_connect
local_client.on_message = on_local_message

print("=== IOT 261 REAL DATA GATEWAY ===")

cloud_client.connect_async(CLOUD_HOST, CLOUD_PORT, 60)
cloud_client.loop_start()

local_client.connect_async(LOCAL_HOST, LOCAL_PORT, 60)
local_client.loop_start()

try:
    while True:
        time.sleep(1)
except KeyboardInterrupt:
    pass
finally:
    local_client.disconnect()
    cloud_client.disconnect()
    local_client.loop_stop()
    cloud_client.loop_stop()


