
import paho.mqtt.client as mqtt

def on_connect(client, userdata, flags, rc):
    print("Connected, rc =", rc)
    client.subscribe("#")

def on_message(client, userdata, msg):
    print("\n[RECEIVED]")
    print("Topic:", msg.topic)
    print("Data:", msg.payload.decode())

client = mqtt.Client("LocalSubscriber")
client.on_connect = on_connect
client.on_message = on_message

client.connect("127.0.0.1", 1883, 60)
client.loop_forever()
