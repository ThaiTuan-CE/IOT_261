import json
import time
import sqlite3
import threading

from pathlib import Path
from contextlib import closing
from datetime import datetime

import paho.mqtt.client as mqtt
from flask import Flask, jsonify, request, Response

app = Flask(__name__)

DB = Path(__file__).parent / "iot_history.db"

TOPIC_DATA = "iot/ESP32_001/telemetry"
TOPIC_FAN = "iot/ESP32_001/fan/set"

latest = {}
last_seen = 0
lock = threading.Lock()


# ============ DATABASE ============

def db_execute(sql, params=()):
    with closing(sqlite3.connect(DB, timeout=5)) as conn:
        with conn:
            return conn.execute(sql, params).fetchall()


db_execute("""
CREATE TABLE IF NOT EXISTS events (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    ts TEXT,
    message TEXT
)
""")

db_execute("""
CREATE TABLE IF NOT EXISTS samples (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    ts TEXT,
    temperature REAL,
    humidity REAL
)
""")


def now_text():
    return datetime.now().strftime("%Y-%m-%d %H:%M:%S")


def log_event(message):
    db_execute(
        "INSERT INTO events(ts,message) VALUES (?,?)",
        (now_text(), message)
    )


# ============ MQTT ============

def on_connect(client, userdata, flags, rc):
    if rc == 0:
        client.subscribe(TOPIC_DATA, qos=1)
        print("[MQTT] Connected")
        log_event("Dashboard connected to MQTT broker")
    else:
        print("[MQTT] Failed:", rc)


def on_message(client, userdata, msg):
    global latest, last_seen

    try:
        data = json.loads(msg.payload.decode())

        if not isinstance(data, dict):
            return

        with lock:
            old = latest.copy()
            latest = data.copy()
            last_seen = time.monotonic()

        for key in [
            "fan_state",
            "fan_mode",
            "fan_online",
            "sensor_mode",
            "comfort"
        ]:
            if key in data and old.get(key) != data[key]:
                log_event(f"{key}: {data[key]}")

        if data.get("sensor_valid") is True:
            t = data.get("temperature")
            h = data.get("humidity")

            if isinstance(t, (int, float)) and isinstance(h, (int, float)):
                db_execute(
                    """INSERT INTO samples
                    (ts,temperature,humidity)
                    VALUES (?,?,?)""",
                    (now_text(), t, h)
                )

        print("[RX]", data)

    except Exception as e:
        print("[ERROR]", e)


client = mqtt.Client(client_id="IOT261_Dashboard")
client.on_connect = on_connect
client.on_message = on_message
client.reconnect_delay_set(1, 10)


# ============ REST API ============

@app.route("/api/status")
def status():
    with lock:
        data = latest.copy()
        seen = last_seen

    connected = client.is_connected()

    online = (
        connected and seen > 0
        and time.monotonic() - seen < 15
    )

    data["broker_connected"] = connected
    data["device_online"] = online

    if not online:
        data["fan_online"] = False
        data["sensor_valid"] = False

    return jsonify(data)


@app.route("/api/history")
def history():
    samples = db_execute("""
        SELECT ts, temperature, humidity
        FROM samples ORDER BY id DESC LIMIT 60
    """)

    events = db_execute("""
        SELECT ts, message
        FROM events ORDER BY id DESC LIMIT 20
    """)

    return jsonify(
        samples=list(reversed(samples)),
        events=events
    )


@app.route("/api/fan", methods=["POST"])
def fan_control():

    body = request.get_json(silent=True)

    if not isinstance(body, dict):
        return jsonify(ok=False, error="Invalid JSON"), 400

    command = str(body.get("command", "")).upper()

    if command not in ("ON", "OFF", "AUTO"):
        return jsonify(ok=False, error="Invalid command"), 400

    if not client.is_connected():
        return jsonify(ok=False, error="Broker offline"), 503

    with lock:
        seen = last_seen
        fan_online = latest.get("fan_online") is True

    if not fan_online or not seen or time.monotonic() - seen >= 15:
        return jsonify(ok=False, error="Fan node offline"), 503

    try:
        result = client.publish(
            TOPIC_FAN, command, qos=1, retain=False
        )

        if result.rc != mqtt.MQTT_ERR_SUCCESS:
            raise RuntimeError("Publish failed")

        result.wait_for_publish(timeout=2)

        if not result.is_published():
            raise RuntimeError("MQTT timeout")

        log_event("Local dashboard command: " + command)

        print("[CONTROL]", command)

        return jsonify(ok=True, command=command)

    except Exception as e:
        return jsonify(ok=False, error=str(e)), 503


# ============ DASHBOARD HTML ============

HTML = """
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>IOT 261 - Local Gateway</title>

<style>
*{box-sizing:border-box}
body{
 margin:0;background:#0b1120;color:#e2e8f0;
 font-family:Arial,sans-serif
}
header{
 padding:25px 5%;background:#111827;
 border-bottom:1px solid #263449
}
h1{margin:0;font-size:25px}
h2{font-size:18px;margin-top:0}
small,.muted{color:#94a3b8}
main{max-width:1300px;margin:auto;padding:24px}
.grid{
 display:grid;grid-template-columns:repeat(4,1fr);gap:16px
}
.two{
 display:grid;grid-template-columns:1fr 1fr;
 gap:16px;margin-top:16px
}
.card{
 background:#111c2e;border:1px solid #263449;
 border-radius:16px;padding:22px
}
.label{color:#94a3b8;font-size:13px;margin-bottom:12px}
.value{font-size:32px;font-weight:bold}
.detail{color:#94a3b8;margin-top:10px;font-size:14px}
.green{color:#4ade80}
.red{color:#f87171}
.blue{color:#60a5fa}
.fan{text-align:center}
.fan svg{width:110px;color:#64748b;margin:16px}
.fan svg.running{
 color:#4ade80;animation:spin 1s linear infinite
}
@keyframes spin{
 from{transform:rotate(0)}
 to{transform:rotate(360deg)}
}
.buttons{
 display:flex;justify-content:center;
 flex-wrap:wrap;gap:10px;margin-top:20px
}
button{
 border:0;border-radius:9px;padding:14px 22px;
 font-size:14px;font-weight:bold;color:white;cursor:pointer
}
button:disabled{opacity:.4;cursor:not-allowed}
button:hover{filter:brightness(1.15)}
.on{background:#15803d}
.off{background:#b91c1c}
.auto{background:#2563eb}
.line{
 display:flex;justify-content:space-between;
 gap:10px;padding:14px 0;border-bottom:1px solid #263449
}
.chart{width:100%;height:auto}
.events{max-height:320px;overflow:auto}
table{width:100%;border-collapse:collapse;font-size:13px}
td,th{
 text-align:left;padding:10px;
 border-bottom:1px solid #263449
}
#message{min-height:20px;margin-top:15px}
@media(max-width:800px){
 .grid{grid-template-columns:repeat(2,1fr)}
 .two{grid-template-columns:1fr}
}
</style>
</head>

<body>
<header>
 <h1>IOT 261 | LOCAL GATEWAY</h1>
 <p class="muted">MQTT / TinyML / ESP-NOW / Smart Environment</p>
</header>

<main>

<div class="grid">

 <div class="card">
  <div class="label">TEMPERATURE</div>
  <div class="value red" id="temp">--</div>
  <div class="detail" id="tempLevel">--</div>
 </div>

 <div class="card">
  <div class="label">HUMIDITY</div>
  <div class="value blue" id="hum">--</div>
  <div class="detail" id="humLevel">--</div>
 </div>

 <div class="card">
  <div class="label">TINYML PREDICTION</div>
  <div class="value" id="ai">--</div>
  <div class="detail" id="confidence">--</div>
 </div>

 <div class="card">
  <div class="label">SENSOR MODE</div>
  <div class="value blue" id="sensorMode">--</div>
  <div class="detail">REAL / TEST</div>
 </div>

</div>

<div class="two">

 <div class="card fan">
  <h2>SMART FAN CONTROL</h2>

  <svg id="fanIcon" viewBox="0 0 150 150" fill="currentColor">
   <path d="M75 68 C40 40 58 7 85 22 C108 36 100 61 81 75Z"/>
   <path transform="rotate(90 75 75)" d="M75 68 C40 40 58 7 85 22 C108 36 100 61 81 75Z"/>
   <path transform="rotate(180 75 75)" d="M75 68 C40 40 58 7 85 22 C108 36 100 61 81 75Z"/>
   <path transform="rotate(270 75 75)" d="M75 68 C40 40 58 7 85 22 C108 36 100 61 81 75Z"/>
   <circle cx="75" cy="75" r="12"/>
  </svg>

  <div class="value" id="fanState">UNKNOWN</div>
  <div class="detail">Mode: <b id="fanMode">--</b></div>
  <div class="detail">Requested: <b id="requested">--</b></div>

  <div class="buttons">
   <button class="on" onclick="sendFan('ON')" disabled>FAN ON</button>
   <button class="off" onclick="sendFan('OFF')" disabled>FAN OFF</button>
   <button class="auto" onclick="sendFan('AUTO')" disabled>AUTO</button>
  </div>

  <div id="message" class="blue"></div>

 </div>

 <div class="card">
  <h2>DEVICE MANAGEMENT</h2>

  <div class="line">
   <span>MQTT Broker</span><b id="broker">--</b>
  </div>

  <div class="line">
   <span>ESP32_001 - YoloUNO</span><b id="node1">--</b>
  </div>

  <div class="line">
   <span>ESP32_002 - Fan Node</span><b id="node2">--</b>
  </div>

  <div class="line">
   <span>Sensor data</span><b id="sensorValid">--</b>
  </div>

  <div class="line">
   <span>LED 1</span><b id="led1">--</b>
  </div>

  <div class="line">
   <span>LED 2</span><b id="led2">--</b>
  </div>

  <div class="line">
   <span>Connection type</span><b>ESP-NOW + MQTT</b>
  </div>

  <div class="line">
   <span>Dashboard</span><b class="green">LOCAL</b>
  </div>

 </div>

</div>

<div class="two">
 <div class="card">
  <h2>Temperature History (C)</h2>
  <svg class="chart" id="tempChart" viewBox="0 0 500 190"></svg>
 </div>
 <div class="card">
  <h2>Humidity History (%)</h2>
  <svg class="chart" id="humChart" viewBox="0 0 500 190"></svg>
 </div>
</div>

<div class="card" style="margin-top:16px">
 <h2>EVENT HISTORY - SQLite</h2>
 <div class="events">
  <table>
   <thead><tr><th>Time</th><th>Event</th></tr></thead>
   <tbody id="events"></tbody>
  </table>
 </div>
</div>

</main>

<script>
const el = id => document.getElementById(id);
let busy = false;
let controllable = false;

function text(id, value, color) {
 el(id).textContent = value;
 if(color) el(id).style.color = color;
}

function state(id, online) {
 text(id, online ? "ONLINE" : "OFFLINE",
 online ? "#4ade80" : "#f87171");
}

function boolText(v) {
 return typeof v === "boolean" ? (v ? "ON" : "OFF") : "--";
}

function buttons(){
 document.querySelectorAll("button").forEach(
  b => b.disabled = busy || !controllable
 );
}

async function refresh(){

 try{
  const response = await fetch("/api/status",{cache:"no-store"});
  const d = await response.json();

  const valid = d.device_online && d.sensor_valid === true;
  const fanOnline = d.device_online && d.fan_online === true;
  const running = fanOnline && d.fan_state === true;

  text("temp",valid && Number.isFinite(d.temperature)
   ? d.temperature.toFixed(1)+" C":"--");

  text("hum",valid && Number.isFinite(d.humidity)
   ? d.humidity.toFixed(1)+"%":"--");

  text("tempLevel",valid ? d.temp_level || "--":"--");
  text("humLevel",valid ? d.hum_level || "--":"--");

  const aiValid = valid && d.ai_valid !== false;
  const ai = aiValid ? d.comfort || "--":"--";

  text("ai",ai,ai==="HOT"?"#f87171":
   ai==="COLD"?"#60a5fa":"#4ade80");

  const confidence = d.confidence ?? d.ai_confidence;

  text("confidence",aiValid && Number.isFinite(confidence)
   ? "Confidence: "+confidence.toFixed(2)+"%":"--");

  text("sensorMode",valid
   ? String(d.sensor_mode || "--").toUpperCase():"--");

  text("fanState",fanOnline
   ? boolText(d.fan_state):"UNKNOWN",
   running?"#4ade80":"#94a3b8");

  text("fanMode",d.device_online ? d.fan_mode || "--":"--");

  text("requested",d.device_online
   ? boolText(d.fan_requested):"--");

  el("fanIcon").classList.toggle("running",running);

  state("broker",d.broker_connected);
  state("node1",d.device_online);
  state("node2",fanOnline);

  text("sensorValid",valid?"VALID":"NO DATA",
   valid?"#4ade80":"#f87171");

  text("led1",d.device_online?boolText(d.led1_state):"--");
  text("led2",d.device_online?boolText(d.led2_state):"--");

  controllable = d.broker_connected && fanOnline;
  buttons();

 }catch(e){
  controllable = false;
  buttons();
  state("broker",false);
  state("node1",false);
  state("node2",false);
  text("fanState","UNKNOWN","#94a3b8");
  el("fanIcon").classList.remove("running");
 }
}

async function sendFan(command){

 busy = true;
 buttons();

 text("message","Sending "+command+"...");

 try{
  const response = await fetch("/api/fan",{
   method:"POST",
   headers:{"Content-Type":"application/json"},
   body:JSON.stringify({command:command})
  });

  const d = await response.json();

  text("message",d.ok
   ?"Broker accepted "+command+". Waiting for relay feedback."
   :d.error,d.ok?"#4ade80":"#f87171");

 }catch(e){
  text("message","Connection error","#f87171");
 }finally{
  busy = false;
  buttons();
  refresh();
 }
}

function drawChart(id,rows,index,color){

 const svg = el(id);
 const values = rows.map(r=>r[index]).filter(Number.isFinite);

 if(!values.length){
  svg.innerHTML='<text x="20" y="90" fill="#94a3b8">Waiting for data...</text>';
  return;
 }

 const min = Math.floor(Math.min(...values)-1);
 const max = Math.ceil(Math.max(...values)+1);

 const points = values.map((v,i)=>{
  const x = 48+i*430/Math.max(values.length-1,1);
  const y = 150-(v-min)*125/(max-min);
  return x+","+y;
 }).join(" ");

 svg.innerHTML = [0,1,2,3,4].map(i=>{
  const y=25+i*31.25;
  const v=max-i*(max-min)/4;
  return `<line x1="45" y1="${y}" x2="485" y2="${y}" stroke="#263449"/>
  <text x="5" y="${y+4}" font-size="12" fill="#94a3b8">${v.toFixed(1)}</text>`;
 }).join("")+
 `<polyline points="${points}" fill="none" stroke="${color}" stroke-width="3"/>
 <text x="48" y="180" fill="#94a3b8" font-size="12">Last ${values.length} samples</text>`;
}

async function history(){

 try{
  const r=await fetch("/api/history",{cache:"no-store"});
  const d=await r.json();

  drawChart("tempChart",d.samples,1,"#f87171");
  drawChart("humChart",d.samples,2,"#60a5fa");

  el("events").replaceChildren();

  d.events.forEach(event=>{
   const tr=document.createElement("tr");

   event.forEach(value=>{
    const td=document.createElement("td");
    td.textContent=value;
    tr.appendChild(td);
   });

   el("events").appendChild(tr);
  });

 }catch(e){}
}

refresh();
history();

setInterval(refresh,1500);
setInterval(history,5000);

</script>
</body>
</html>
"""


@app.route("/")
def dashboard():
    return Response(HTML, mimetype="text/html")


if __name__ == "__main__":

    print("=== IOT 261 LOCAL GATEWAY DASHBOARD ===")

    client.connect_async("127.0.0.1", 1883, 60)
    client.loop_start()

    try:
        app.run(
            host="127.0.0.1",
            port=5000,
            debug=False,
            use_reloader=False
        )
    finally:
        client.disconnect()
        client.loop_stop()

