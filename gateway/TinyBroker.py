
import asyncio
import logging
from amqtt.broker import Broker

logging.basicConfig(level=logging.INFO)

broker_config = {
    "listeners": {
        "default": {
            "type": "tcp",
            "bind": "0.0.0.0:1883"
        }
    },
    "plugins": {
        "amqtt.plugins.authentication.AnonymousAuthPlugin": {
            "allow_anonymous": True
        }
    }
}

async def main():
    broker = Broker(broker_config)
    await broker.start()

    print("================================")
    print("LOCAL MQTT BROKER STARTED")
    print("Address: 0.0.0.0")
    print("Port: 1883")
    print("================================")

    try:
        await asyncio.Event().wait()
    finally:
        await broker.shutdown()

if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print("Broker stopped")
