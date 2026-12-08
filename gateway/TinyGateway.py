import paho.mqtt.client as mqtt
import json
import time
import threading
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
        with device_lock:
            registered_devices.clear()
        print("[COREIOT] Connected!")

        rc_sub, mid = client.subscribe(
            "v1/gateway/rpc", qos=1
        )

        if rc_sub == mqtt.MQTT_ERR_SUCCESS:
            print("[COREIOT] RPC subscribe requested")
        else:
            print("[COREIOT] RPC subscribe failed:", rc_sub)
    else:
        print("[COREIOT] Failed:", rc)


def rpc_reply(client, device, request_id, result):
    if request_id is None:
        return

    payload = {
        "device": device,
        "id": request_id,
        "data": result
    }

    client.publish(
        "v1/gateway/rpc",
        json.dumps(payload),
        qos=1
    )

    print("[RPC RESPONSE]", payload)


def on_cloud_subscribe(client, userdata, mid, granted_qos):
    if granted_qos and granted_qos[0] == 128:
        print("[COREIOT] RPC subscription rejected")
    else:
        print("[COREIOT] RPC READY")


def on_cloud_message(client, userdata, msg):
    if msg.topic != "v1/gateway/rpc":
        return

    device = None
    request_id = None

    try:
        payload = json.loads(msg.payload.decode())

        if not isinstance(payload, dict):
            return

        device = payload.get("device")
        data = payload.get("data", {})

        if not isinstance(data, dict):
            return

        # Ignore RPC responses
        if "method" not in data:
            return

        request_id = data.get("id")
        method = data.get("method")
        params = data.get("params")

        print("[COREIOT RPC RX]", payload)

        if device not in (SENSOR_DEVICE, FAN_DEVICE):
            rpc_reply(
                client, device, request_id,
                {"accepted": False, "error": "Unknown device"}
            )
            return

        if method != "setFanCommand":
            rpc_reply(
                client, device, request_id,
                {"accepted": False, "error": "Unknown method"}
            )
            return

        if isinstance(params, dict):
            params = params.get("command")

        command = str(params).strip().upper()

        commands = {
            "1": "ON",
            "0": "OFF",
            "2": "AUTO",
            "TRUE": "ON",
            "FALSE": "OFF",
            "ON": "ON",
            "OFF": "OFF",
            "AUTO": "AUTO"
        }

        command = commands.get(command)

        if command is None:
            rpc_reply(
                client, device, request_id,
                {"accepted": False, "error": "Invalid command"}
            )
            return

        if not local_client.is_connected():
            rpc_reply(
                client, device, request_id,
                {"accepted": False, "error": "Local broker offline"}
            )
            return

        topic = "iot/ESP32_001/fan/set"

        result = local_client.publish(
            topic,
            command,
            qos=1,
            retain=False
        )

        if result.rc != mqtt.MQTT_ERR_SUCCESS:
            rpc_reply(
                client, device, request_id,
                {"accepted": False, "error": "MQTT publish failed"}
            )
            return

        result.wait_for_publish(timeout=2.0)

        if not result.is_published():
            rpc_reply(
                client, device, request_id,
                {"accepted": False, "error": "Broker ACK timeout"}
            )
            return

        print("[RPC LOCAL TX]", topic, command)

        rpc_reply(
            client, device, request_id,
            {
                "accepted": True,
                "command": command,
                "status": "Forwarded to local broker"
            }
        )

    except Exception as e:
        print("[RPC ERROR]", e)

        if device is not None:
            rpc_reply(
                client, device, request_id,
                {"accepted": False, "error": str(e)}
            )

def on_local_connect(client, userdata, flags, rc):
    if rc == 0:
        print("[LOCAL] Connected!")
        client.subscribe(LOCAL_TOPIC)
    else:
        print("[LOCAL] Failed:", rc)

# ================= DEVICE MANAGEMENT =================

SENSOR_DEVICE = "ESP32_001_Gateway"
FAN_DEVICE = "ESP32_002_Gateway"

last_local_seen = 0
device_lock = threading.RLock()


def register_device(name):

    if name in registered_devices:
        return True

    result = cloud_client.publish(
        "v1/gateway/connect",
        json.dumps({"device": name}),
        qos=1
    )

    if result.rc != mqtt.MQTT_ERR_SUCCESS:
        print("[REGISTER FAILED]", name)
        return False

    registered_devices.add(name)

    print("[REGISTERED]", name)

    return True


def publish_telemetry(name, data):

    payload = {
        name: [{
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
        print("[COREIOT TX]", name, data)
        return True

    return False


def disconnect_device(name):

    if name not in registered_devices:
        return

    result = cloud_client.publish(
        "v1/gateway/disconnect",
        json.dumps({"device": name}),
        qos=1
    )

    if result.rc == mqtt.MQTT_ERR_SUCCESS:
        registered_devices.discard(name)
        print("[DEVICE DISCONNECTED]", name)


def mark_fan_offline():

    if FAN_DEVICE not in registered_devices:
        return

    if publish_telemetry(
        FAN_DEVICE,
        {"fan_online": False}
    ):
        disconnect_device(FAN_DEVICE)


# ================= LOCAL TELEMETRY =================

def on_local_message(client, userdata, msg):

    global last_local_seen

    try:
        data = json.loads(msg.payload.decode())

        if not isinstance(data, dict):
            return

        parts = msg.topic.split("/")

        if len(parts) != 3:
            return

        device_id = parts[1]

        print("[LOCAL RX]", device_id, data)

        with device_lock:

            if device_id == "ESP32_001":
                last_local_seen = time.monotonic()

            if not cloud_client.is_connected():
                return

            # Preserve telemetry of existing devices
            device_name = device_id + "_Gateway"

            if register_device(device_name):
                publish_telemetry(device_name, data)

            # Split actual ESP-NOW fan node
            if device_id == "ESP32_001":

                if data.get("fan_online") is True:

                    fan_data = {
                        "fan_online": True,
                        "protocol": "ESP-NOW",
                        "mac_address": "3C:84:27:F6:69:60"
                    }

                    for key in (
                        "fan_state",
                        "fan_mode",
                        "fan_requested"
                    ):
                        if key in data:
                            fan_data[key] = data[key]

                    if register_device(FAN_DEVICE):
                        publish_telemetry(
                            FAN_DEVICE,
                            fan_data
                        )

                else:
                    mark_fan_offline()

            cloud_client.publish(
                "v1/devices/me/telemetry",
                json.dumps({
                    "gateway_online": True
                }),
                qos=1
            )

    except Exception as e:
        print("[LOCAL ERROR]", e)


# Detect loss of the sensor node
def check_device_timeout():

    with device_lock:

        if not cloud_client.is_connected():
            return

        if last_local_seen == 0:
            return

        if time.monotonic() - last_local_seen > 15:

            mark_fan_offline()

            disconnect_device(SENSOR_DEVICE)



cloud_client = mqtt.Client("IOT_261_Gateway")
cloud_client.username_pw_set(TOKEN)
cloud_client.on_connect = on_cloud_connect
cloud_client.on_message = on_cloud_message
cloud_client.on_subscribe = on_cloud_subscribe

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
        check_device_timeout()
except KeyboardInterrupt:
    pass
finally:
    local_client.disconnect()
    cloud_client.disconnect()
    local_client.loop_stop()
    cloud_client.loop_stop()




