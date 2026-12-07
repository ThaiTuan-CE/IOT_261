#include "mainserver.h"
#include <WiFi.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <esp_wifi.h>
#include <WebServer.h>
#include "sensor_avg.h"
#include "published_snapshot.h"
#include "temp_humi_monitor.h"
#include "global.h"
#include "tinyml.h"
#include "led_control.h"
#include <Adafruit_NeoPixel.h>
Adafruit_NeoPixel strip(1, LED2_PIN, NEO_GRB + NEO_KHZ800);

bool led1_state = false;
bool led2_state = false;
bool isAPMode = true;

WebServer server(80);

unsigned long connect_start_ms = 0;
bool connecting = false;

// LAB4 - Exercise 4: Wi-Fi state machine
// isAPMode = true whenever the AP is still active.
enum class WifiState {
    AP_READY, CONNECT_REQUESTED, CONNECTING,
    WAIT_ACK, SWITCH_PENDING, STA_READY, FAILED
};
static WifiState wifiState = WifiState::AP_READY;
static const unsigned long CONNECT_TIMEOUT_MS = 20000;
static const unsigned long ACK_TIMEOUT_MS = 60000;
static const unsigned long AP_GRACE_MS = 2000;
static const unsigned long BOOT_DEBOUNCE_MS = 30;
static unsigned long success_ms = 0;
static unsigned long ack_ms = 0;
static String staIp;
static String wifiError;
static DeviceConfig pendingConfig;
static bool autoConnect = false; // true only for startup, no browser ACK
static bool usingSavedConfig = false;
static bool configSaved = false;
static unsigned long staLostSince = 0;
static bool staLossPending = false;


// Wi-Fi history is independent from the active /info.dat and CoreIOT token.
// All history and scan functions are owned by main_server_task.
static constexpr uint8_t MAX_PROFILES = 12, MAX_SCAN = 30;
static const char *PROFILES_FILE = "/wifi_profiles.json";
static const char *PROFILES_TEMP = "/wifi_profiles.tmp";
struct WifiProfile { String name, pass; };
static WifiProfile profiles[MAX_PROFILES];
static uint8_t profileCount = 0;
struct ScanEntry { String name; int32_t rssi; bool secured; };
static ScanEntry scanEntries[MAX_SCAN];
static uint8_t scanCount = 0;
static bool scanRequested = false, scanRunning = false, scanDone = false;
static unsigned long scanStarted = 0;
static String scanError;
static bool historySaved = true;

static int profileIndex(const String &name) {
    for (uint8_t i=0; i<profileCount; ++i) if (profiles[i].name == name) return i;
    return -1;
}
static void rememberProfile(const String &name, const String &pass) {
    if (name.isEmpty() || name.length()>32 || pass.length()>64) return;
    int at=profileIndex(name);
    // Most recently used first; evict oldest only when full.
    if (at<0) { if (profileCount<MAX_PROFILES) ++profileCount; at=profileCount-1; }
    for (int i=at; i>0; --i) profiles[i]=profiles[i-1];
    profiles[0].name=name; profiles[0].pass=pass;
}
static void loadProfiles() {
    profileCount=0;
    if (!initConfigStorage()) return;
    if (LittleFS.exists(PROFILES_FILE)) {
        File f=LittleFS.open(PROFILES_FILE,"r");
        DynamicJsonDocument doc(4096);
        if (f && !deserializeJson(doc,f) && doc.is<JsonArray>()) {
            for (JsonObject v : doc.as<JsonArray>()) {
                String n=v["ssid"]|"", p=v["pass"]|"";
                if (profileCount>=MAX_PROFILES) break;
                if (!n.isEmpty() && n.length()<=32 && p.length()<=64 && profileIndex(n)<0) {
                    profiles[profileCount].name=n; profiles[profileCount++].pass=p;
                }
            }
        } else { historySaved=false; Serial.println("[WIFI] Cannot read profile history"); }
        f.close();
    }
    DeviceConfig previous;
    if (getDeviceConfig(previous)) rememberProfile(previous.wifi_ssid,previous.wifi_pass);
    Serial.printf("[WIFI] Known profiles: %u\n",(unsigned)profileCount);
}
static bool saveProfiles() {
    if (!initConfigStorage()) return false;
    DynamicJsonDocument doc(4096);
    JsonArray arr=doc.to<JsonArray>();
    for(uint8_t i=0;i<profileCount;++i) {
        JsonObject v=arr.createNestedObject(); v["ssid"]=profiles[i].name; v["pass"]=profiles[i].pass;
    }
    if(doc.overflowed()) return false;
    File f=LittleFS.open(PROFILES_TEMP,"w");
    if(!f) return false;
    size_t expected=measureJson(doc), written=serializeJson(doc,f);
    f.flush(); f.close();
    if(written!=expected || !LittleFS.rename(PROFILES_TEMP,PROFILES_FILE)) {
        LittleFS.remove(PROFILES_TEMP); return false;
    }
    Serial.printf("[WIFI] Saved profiles: %u\n",(unsigned)profileCount);
    return true;
}
static bool configIdle() {
    return wifiState==WifiState::AP_READY || wifiState==WifiState::FAILED;
}
static bool scanBusy() { return scanRequested || scanRunning; }
static void cancelScan() {
    if(scanRunning) esp_wifi_scan_stop();
    if(scanRunning || scanRequested) WiFi.scanDelete();
    scanRequested=false; scanRunning=false; scanDone=false; scanCount=0; scanError="";
}
static void handleScanStart() {
    if(!configIdle()) { server.send(409,"text/plain","Return to AP with BOOT first"); return; }
    if(!scanBusy()) { scanRequested=true; scanDone=false; scanCount=0; scanError=""; }
    server.send(202,"text/plain","Scan requested");
}
static void handleScanStatus() {
    DynamicJsonDocument doc(6144);
    doc["busy"]=scanBusy(); doc["done"]=scanDone; doc["error"]=scanError;
    JsonArray arr=doc.createNestedArray("networks");
    for(uint8_t i=0;i<scanCount;++i) {
        JsonObject v=arr.createNestedObject(); v["ssid"]=scanEntries[i].name;
        v["rssi"]=scanEntries[i].rssi; v["secured"]=scanEntries[i].secured;
        v["saved"]=profileIndex(scanEntries[i].name)>=0;
    }
    String json; serializeJson(doc,json);
    server.sendHeader("Cache-Control","no-store"); server.send(200,"application/json",json);
}
static void finishScan(int16_t count) {
    scanCount=0;
    if(count>=0) {
        for(int16_t i=0;i<count && i<255;++i) {
            String n=WiFi.SSID(i); if(n.isEmpty() || n==ssid) continue;
            int32_t r=WiFi.RSSI(i); bool sec=WiFi.encryptionType(i)!=WIFI_AUTH_OPEN;
            int found=-1;
            for(uint8_t j=0;j<scanCount;++j) if(scanEntries[j].name==n) {found=j;break;}
            if(found>=0) { if(r>scanEntries[found].rssi) scanEntries[found]={n,r,sec}; continue; }
            if(scanCount<MAX_SCAN) scanEntries[scanCount++]={n,r,sec};
            else { uint8_t weakest=0; for(uint8_t j=1;j<scanCount;++j) if(scanEntries[j].rssi<scanEntries[weakest].rssi) weakest=j;
                   if(r>scanEntries[weakest].rssi) scanEntries[weakest]={n,r,sec}; }
        }
        for(uint8_t i=0;i<scanCount;++i) for(uint8_t j=i+1;j<scanCount;++j)
            if(scanEntries[j].rssi>scanEntries[i].rssi) { ScanEntry tmp=scanEntries[i]; scanEntries[i]=scanEntries[j]; scanEntries[j]=tmp; }
        Serial.printf("[WIFI] Scan complete: %u networks\n",(unsigned)scanCount);
    } else { scanError="Scan failed; retry"; Serial.println("[WIFI] Scan failed"); }
    WiFi.scanDelete(); scanRunning=false; scanDone=true;
    // Restore AP-only after scanning; AP stays available in setup mode.
    if(!WiFi.mode(WIFI_AP)) scanError="Cannot restore AP mode";
}
static void processScan() {
    if(!configIdle()) return;
    if(scanRequested) {
        scanRequested=false;
        WiFi.setAutoReconnect(false);
        if(!WiFi.mode(WIFI_AP_STA)) { finishScan(-2); return; }
        WiFi.scanDelete(); scanStarted=millis();
        int16_t r=WiFi.scanNetworks(true,false,false,120);
        if(r==WIFI_SCAN_RUNNING) { scanRunning=true; Serial.println("[WIFI] Async scan started"); }
        else finishScan(r);
    } else if(scanRunning) {
        int16_t r=WiFi.scanComplete();
        if(r!=WIFI_SCAN_RUNNING) finishScan(r);
        else if(millis()-scanStarted>=15000) { esp_wifi_scan_stop(); finishScan(-2); }
    }
}

static const char *dashboardPage()
{
    return R"IOTDASH(
<!doctype html>
<html lang="vi"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>ESP32 IoT Dashboard</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#f2f5fa;color:#142238;font:15px/1.5 system-ui,Arial,sans-serif}main{max-width:980px;margin:auto;padding:20px}header{display:flex;align-items:center;justify-content:space-between;gap:12px;margin-bottom:20px}h1{font-size:clamp(21px,4vw,30px);margin:0}h2{font-size:17px;margin:0 0 14px}small,.muted{color:#64748b}section,details{background:white;border:1px solid #e2e8f0;border-radius:18px;padding:18px;margin-bottom:15px;box-shadow:0 3px 12px #14223808}summary{cursor:pointer;font-weight:700}summary+div{padding-top:16px}.grid{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:12px}.metric{background:#f8fafc;border:1px solid #e2e8f0;border-radius:12px;padding:14px}.value{font-size:clamp(24px,5vw,34px);font-weight:750;overflow-wrap:anywhere}.badge{border-radius:20px;padding:6px 10px;background:#e2e8f0;font-size:12px;font-weight:700}.good{color:#15803d}.warn{color:#b45309}.danger{color:#dc2626}.cold{color:#2563eb}.hot{color:#ea580c}.neutral{color:#15803d}.bar{height:9px;border-radius:20px;background:#e5e7eb;overflow:hidden;margin:5px 0 12px}.bar i{display:block;height:100%;width:0;transition:width .3s}.line{display:flex;justify-content:space-between;gap:10px}.stat{border-top:1px solid #e2e8f0;padding-top:12px;margin-top:10px}.stat strong{display:block}button,input{font:inherit}button{cursor:pointer;border:0;border-radius:10px;background:#2563eb;color:white;font-weight:650;padding:12px 16px}button:disabled{opacity:.5;cursor:not-allowed}button.secondary{background:#e8eef9;color:#1e40af}button.on{background:#15803d}button.reset{background:#fff;color:#b91c1c;border:1px solid #fecaca}label{display:block;color:#475569;font-weight:600;margin-bottom:4px}input{width:100%;border:1px solid #cbd5e1;border-radius:9px;padding:11px;background:#fff;color:#142238}form .grid{margin-bottom:12px}.actions{display:flex;flex-wrap:wrap;gap:9px}.msg{white-space:pre-wrap;overflow-wrap:anywhere;margin-top:10px}.heading{display:flex;justify-content:space-between;align-items:center;gap:10px}.link{color:#2563eb;overflow-wrap:anywhere}a{color:#2563eb}@media(max-width:550px){main{padding:12px}section,details{padding:14px}.configgrid{grid-template-columns:1fr}.actions button{width:100%}}
.wifi-list{display:grid;gap:6px;margin:10px 0;max-height:320px;overflow:auto}.wifi-row{display:flex;align-items:center;gap:10px;text-align:left;background:#f8fafc;color:#142238;border:1px solid #e2e8f0;width:100%;padding:10px 12px}.wifi-row:hover{background:#e8eef9}.wifi-row span:first-child{flex:1;overflow-wrap:anywhere;min-width:0}.wifi-row small{display:block;font-weight:400}.wifi-rssi{white-space:nowrap;font-size:12px;color:#475569}.cloud-config{margin:12px 0;padding:12px;box-shadow:none}.cloud-config summary{font-size:14px}

/* iOS-inspired, local CSS only: no Internet/CDN dependency. */
:root{color-scheme:light;--blue:#007aff;--green:#34c759;--bg:#f2f2f7;--text:#1c1c1e;--sub:#636366;--line:#e5e5ea;--card:#fff}
*{-webkit-tap-highlight-color:transparent}body{background:var(--bg);color:var(--text);font:16px/1.48 -apple-system,BlinkMacSystemFont,"Segoe UI",system-ui,sans-serif}main{max-width:850px;padding:28px 22px 42px}header{margin:8px 0 24px;align-items:flex-end}header small{font-size:12px;font-weight:700;letter-spacing:.1em;text-transform:uppercase}h1{font-size:clamp(27px,5.6vw,38px);letter-spacing:-.045em;line-height:1.12;font-weight:800;margin-top:6px}h2{font-size:18px;letter-spacing:-.025em;font-weight:700}section,details{background:var(--card);border:0;border-radius:23px;padding:20px;margin-bottom:16px;box-shadow:0 4px 18px #1c1c1e08}small,.muted{color:var(--sub)}.metric{background:#f2f2f7;border:0;border-radius:17px;padding:17px}.value{font-size:clamp(26px,6vw,40px);letter-spacing:-.045em;font-variant-numeric:tabular-nums;font-weight:750}.badge{background:#f2f2f7;color:#636366;font-size:12px;white-space:normal;text-align:center}.badge.good{background:#e4f6e8;color:#167a34}.badge.warn{background:#fff1d7;color:#9a5500}.badge.danger{background:#ffe8e5;color:#c62828}.line{padding:8px 0;border-bottom:1px solid var(--line);align-items:center}.stat{border-color:var(--line)}.bar{height:7px;background:#e5e5ea}.good,.neutral{color:#16863c}.danger{color:#d92d20}.warn,.hot{color:#b66a00}.cold{color:#007aff}button{background:var(--blue);border-radius:13px;padding:12px 16px}button.secondary{background:#e9e9ef;color:#007aff}button.on{background:#34c759;color:#fff}button.reset{color:#d92d20;border:0;background:#fff0ef}input{border:1px solid #e5e5ea;border-radius:12px;background:#f8f8fa;color:var(--text);padding:12px;min-width:0;font-size:16px}input:focus{outline:2px solid #007aff55;outline-offset:1px}label{color:#636366}a,.link{color:var(--blue)}.segmented{display:grid;grid-template-columns:1fr 1fr;gap:3px;background:#e9e9ed;padding:3px;border-radius:13px}.segmented button{border-radius:10px;background:transparent;color:#636366;padding:10px;font-size:14px;box-shadow:none}.segmented button.on{background:#fff;color:#1c1c1e;box-shadow:0 2px 6px #00000016;opacity:1}.segmented button:disabled:not(.on){opacity:.5}.wifi-list{gap:0;background:#f2f2f7;border-radius:15px}.wifi-row{border:0;border-bottom:1px solid #e5e5ea;border-radius:0;background:transparent;padding:13px;color:#1c1c1e}.wifi-row:last-child{border-bottom:0}.wifi-row:hover{background:#e5e5ea}.cloud-config{background:#f2f2f7;border-radius:14px}.test-row{display:grid;grid-template-columns:24px repeat(3,minmax(0,1fr)) 35px;gap:6px;align-items:center;margin:7px 0}.test-row input{padding:8px;min-width:0}.test-row button{padding:8px}.test-row small{text-align:center;font-size:11px}#testEditor[hidden]{display:none}#activeStage{font-weight:650;color:#007aff}#led1,#led2{position:relative;min-height:58px;text-align:left;padding-right:58px;background:#f2f2f7;color:#1c1c1e}#led1:after,#led2:after{content:"";position:absolute;right:12px;top:50%;transform:translateY(-50%);width:44px;height:26px;border-radius:20px;background:#c7c7cc}#led1:before,#led2:before{content:"";position:absolute;right:33px;top:50%;transform:translateY(-50%);width:22px;height:22px;border-radius:50%;background:white;z-index:1;box-shadow:0 1px 3px #0003;transition:right .2s}#led1.on:after,#led2.on:after{background:#34c759}#led1.on:before,#led2.on:before{right:14px}footer{font-size:12px;text-align:center;padding:12px 0}@media(max-width:550px){main{padding:16px 12px 32px}section,details{padding:15px;border-radius:20px}.metric{padding:12px}.grid{gap:9px}.test-row{gap:4px;grid-template-columns:18px repeat(3,minmax(0,1fr)) 30px}.test-row input{padding:7px 4px}.actions button{width:auto;flex:1 1 auto}.badge{max-width:125px}}
</style></head><body><main>
<header><div><small>YOLO UNO · ESP32-S3</small><h1>ESP32 IoT Dashboard</h1></div><span class="badge" id="localState">Đang kết nối</span></header>
<section><div class="heading"><h2>Chế độ dữ liệu</h2><span class="badge" id="dataMode">Đang chờ</span></div><div class="segmented"><button id="realMode" class="secondary" disabled>Thật · REAL</button><button id="testMode" class="secondary" disabled>Giả lập · TEST</button></div><p id="modeMsg" class="muted" role="status">REAL: DHT20 / 2 giây · TEST: chỉnh dữ liệu trên web.</p><div class="line"><span>DHT20 (0x38)</span><strong id="dhtState">--</strong></div><div class="line"><span>LCD I2C (0x21)</span><strong id="lcdState">--</strong></div>
<div id="testEditor" hidden style="margin-top:16px;border-top:1px solid #e2e8f0;padding-top:14px"><h2>Kịch bản kiểm thử</h2><p class="muted">Nhập một dòng để giữ giá trị cố định, hoặc nhiều dòng để chạy lặp tự động. Mỗi dòng 5–120 giây. Dữ liệu giả vẫn kích hoạt cảnh báo thật trên CoreIOT. Chỉ bật TEST khi demo.</p><div class="actions"><button type="button" id="presetAuto" class="secondary">Danger ~10 giây</button><button type="button" id="presetManual" class="secondary">Giá trị cố định</button></div><div class="test-row"><small>#</small><small>Nhiệt độ °C</small><small>Độ ẩm %</small><small>Giây</small><span></span></div><div id="testRows"></div><div class="actions"><button type="button" id="addStage" class="secondary">+ Thêm bước</button><button type="button" id="applyTest">Áp dụng &amp; chạy lại</button><button type="button" id="reloadTest" class="secondary">Đọc cấu hình</button></div><p id="testStatus" class="muted" role="status"></p><p id="activeStage" class="muted"></p><small>Kịch bản lưu trong RAM. Khi khởi động lại, thiết bị về REAL. Wi-Fi và Token vẫn lưu trong LittleFS nếu đã ghi thành công.</small></div></section>
<section><div class="heading"><h2>CoreIOT Sync</h2><span class="badge" id="syncState">Đang chờ</span></div>
<div class="line"><span>Mã mẫu MQTT</span><strong id="syncId">--</strong></div>
<div class="line"><span>Lần gửi gần nhất</span><strong id="syncAge">--</strong></div>
<div class="line"><span>AVG trực tiếp (local)</span><strong id="liveAvg">--</strong></div>
<p class="muted" id="syncNote">Đang chờ dữ liệu. MQTT giữ chu kỳ 10 giây.</p></section>
<section><h2>Giám sát môi trường <small>· AVG 10</small></h2><div class="grid"><div class="metric"><small>Nhiệt độ</small><div class="value" id="temp">--</div><div id="temp_level" class="muted">Chưa có dữ liệu</div></div><div class="metric"><small>Độ ẩm</small><div class="value" id="hum">--</div><div id="hum_level" class="muted">Chưa có dữ liệu</div></div></div></section>
<section><div class="heading"><h2>TinyML · Thermal Comfort</h2><span id="aiState" class="badge">Đang chờ</span></div><div class="grid"><div class="metric"><small>Dự đoán</small><div class="value" id="pred">--</div></div><div class="metric"><small>Confidence</small><div class="value" id="conf">--</div></div></div><div style="margin-top:16px"><div class="line"><span>Cold</span><strong id="cold">--</strong></div><div class="bar"><i id="bcold" style="background:#3b82f6"></i></div><div class="line"><span>Neutral</span><strong id="neutral">--</strong></div><div class="bar"><i id="bneutral" style="background:#22c55e"></i></div><div class="line"><span>Hot</span><strong id="hot">--</strong></div><div class="bar"><i id="bhot" style="background:#f97316"></i></div></div><div class="grid stat"><div><small>AI input (AVG 10)</small><strong id="raw">--</strong></div><div><small>Inference time</small><strong id="latency">--</strong></div><div><small>Inference count</small><strong id="count">--</strong></div><div><small>Minimum free stack</small><strong id="stack">--</strong></div></div><p class="muted" style="margin-bottom:0">AI suy luận trên ESP32, không cần Internet. Cùng nguồn AVG 10 mẫu với LCD, Dashboard và CoreIOT. Giá trị AI là tại thời điểm suy luận.</p></section>
<section><h2>Điều khiển thiết bị</h2><div class="grid"><button id="led1" class="secondary" disabled>LED 1: --</button><button id="led2" class="secondary" disabled>LED 2: --</button></div><div id="ledMsg" class="muted"></div></section>
<details id="settings" open><summary>Cấu hình Wi-Fi &amp; CoreIOT</summary><div>
<p id="wifiState" class="muted">Đang kiểm tra Wi-Fi...</p><p id="savedState" class="muted">Đang kiểm tra cấu hình...</p>
<div class="heading"><h2>Wi-Fi xung quanh</h2><button id="scanBtn" class="secondary" type="button" disabled>Quét lại</button></div>
<p id="scanMsg" class="muted">Nhấn BOOT để cấu hình khi đang STA.</p><div id="networks" class="wifi-list"></div>
<div class="actions" style="margin-bottom:14px"><button id="useSaved" type="button" disabled>Kết nối mạng dùng lần cuối</button></div>
<form id="wifiForm"><div class="grid configgrid"><div><label for="ssid">Wi-Fi đã chọn / SSID nhập tay</label><input id="ssid" required maxlength="32" autocomplete="off"></div><div><label for="pass">Mật khẩu Wi-Fi mới</label><input id="pass" type="password" maxlength="64" autocomplete="new-password" placeholder="Để trống nếu mạng mở"></div></div>
<details class="cloud-config" id="cloudConfig"><summary>Cấu hình CoreIOT <span id="cloudState" class="muted"></span></summary><div><div class="grid configgrid"><div><label for="mqttServer">MQTT Server</label><input id="mqttServer" value="app.coreiot.io" required maxlength="253"></div><div><label for="mqttPort">MQTT Port</label><input id="mqttPort" type="number" value="1883" min="1" max="65535" required></div></div><label for="mqttToken">CoreIOT Access Token</label><input id="mqttToken" type="password" maxlength="256" autocomplete="off" placeholder="Để trống để dùng Token đã lưu"></div></details>
<div class="actions"><button id="save" type="submit" disabled>Lưu mật khẩu &amp; kết nối</button><button id="resetConfig" class="reset" type="button" disabled>Xóa toàn bộ cấu hình</button></div></form>
<div id="msg" class="msg" role="status"></div><p id="staLink" hidden>IP Dashboard mới: <a id="ipLink" href="#"></a></p><small>Bấm mạng đã nhớ để kết nối ngay. Nếu đổi mật khẩu, nhập lại SSID và mật khẩu trong form. Chỉ lưu sau khi Wi-Fi nhận IP. Nhấn BOOT để đổi mạng; AP tắt khi STA thành công.</small></div></details>
<footer class="muted">REAL: lấy mẫu 2s · MQTT 10s · AI 5s | TEST: lấy mẫu 250ms · MQTT 1s · AI 1s</footer></main>
<script>
const $=id=>document.getElementById(id);
const put=(id,v)=>{$(id).textContent=v;};
async function request(url,options={}){const c=new AbortController();const t=setTimeout(()=>c.abort(),6500);try{const r=await fetch(url,{cache:'no-store',...options,signal:c.signal});if(!r.ok)throw Error(await r.text()||r.status);return r;}finally{clearTimeout(t);}}
const fixed=(v,n=2)=>typeof v==='number'&&Number.isFinite(v)?v.toFixed(n):'--';
const levels={normal:['Bình thường','good'],ok:['Bình thường','good'],caution:['Chú ý','warn'],warning:['Cảnh báo','warn'],dry:['Chú ý - Khô','warn'],humid:['Cảnh báo - Ẩm','warn'],danger:['Nguy hiểm','danger'],unknown:['Chưa có dữ liệu','muted']};
function level(id,key){const [t,c]=levels[key]||levels.unknown;put(id,t);$(id).className=c;}
function leds(d){for(let i=1;i<=2;i++){const s=d['led'+i];put('led'+i,'LED '+i+': '+s);$('led'+i).className=s==='ON'?'on':'secondary';$('led'+i).disabled=false;}}
let modeBusy=false, planBusy=false, planLoaded=false, testConnected=false;
const defaultTest=()=>[{temperature:25,humidity:50,seconds:5},{temperature:48,humidity:55,seconds:5},{temperature:25,humidity:50,seconds:5},{temperature:28,humidity:90,seconds:5},{temperature:25,humidity:50,seconds:5},{temperature:48,humidity:90,seconds:5}];
function renumberStages(){[...$('testRows').children].forEach((r,i)=>{r.firstChild.textContent=i+1;});$('addStage').disabled=planBusy||$('testRows').children.length>=12||!testConnected;}
function addTestRow(v={temperature:25,humidity:50,seconds:5}){if($('testRows').children.length>=12)return;const r=document.createElement('div');r.className='test-row';r.append(document.createElement('small'));for(const [k,min,max,step] of [['temperature',-20,80,0.1],['humidity',0,100,0.1],['seconds',5,120,1]]){const inp=document.createElement('input');inp.type='number';inp.min=min;inp.max=max;inp.step=step;inp.required=true;inp.value=v[k];inp.dataset.key=k;inp.setAttribute('aria-label',k);r.append(inp);}const del=document.createElement('button');del.type='button';del.className='reset';del.textContent='×';del.onclick=()=>{if($('testRows').children.length>1){r.remove();renumberStages();}};r.append(del);$('testRows').append(r);renumberStages();}
function fillTestRows(arr){$('testRows').replaceChildren();for(const x of arr)addTestRow(x);}
async function loadPlan(){if(planBusy)return;planBusy=true;try{const p=await(await request('/test-plan')).json();fillTestRows(p.stages);planLoaded=true;put('testStatus','Đã đọc kịch bản từ ESP32.');}catch(e){put('testStatus','Không đọc được: '+e.message);}finally{planBusy=false;renumberStages();}}
$('presetAuto').onclick=()=>fillTestRows(defaultTest());$('presetManual').onclick=()=>fillTestRows([{temperature:25,humidity:50,seconds:5}]);$('addStage').onclick=()=>addTestRow();$('reloadTest').onclick=loadPlan;
$('applyTest').onclick=async()=>{if(planBusy||!testConnected)return;const stages=[];for(const r of $('testRows').children){const o={};for(const inp of r.querySelectorAll('input')){if(!inp.checkValidity()||!Number.isFinite(inp.valueAsNumber)){inp.reportValidity();return;}o[inp.dataset.key]=inp.valueAsNumber;}stages.push(o);}if(!stages.length)return;planBusy=true;$('applyTest').disabled=true;try{await request('/test-plan',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({stages})});put('testStatus','Đã áp dụng. AVG reset, bắt đầu từ bước 1.');}catch(e){put('testStatus','Không áp dụng được: '+e.message);}finally{planBusy=false;$('applyTest').disabled=!testConnected;renumberStages();}};

function renderMode(d){const requested=d.test_mode;testConnected=true;$('testEditor').hidden=!requested;put('dhtState',d.dht_available?'Có kết nối':'Không phát hiện');put('lcdState',d.lcd_available?'Có kết nối':'Không cắm / bỏ qua');put('activeStage',d.test_stage>0?'Đang chạy bước '+d.test_stage:'Đang chờ kịch bản');$('applyTest').disabled=planBusy||!requested;if(requested&&!planLoaded&&!planBusy)loadPlan();put('dataMode',d.mode_pending?'Đang chuyển...':requested?'TEST · Giả lập':'REAL · DHT20');$('dataMode').className='badge '+(requested?'warn':'good');$('realMode').className=requested?'secondary':'on';$('testMode').className=requested?'on':'secondary';$('realMode').disabled=modeBusy||!requested;$('testMode').disabled=modeBusy||requested;put('modeMsg',d.mode_pending?'Đang đổi nguồn dữ liệu và làm mới AVG...':!d.sensor_ready?(requested?'Đang chờ mẫu TEST.':d.dht_available?'DHT20 chưa đọc được mẫu (mã '+d.dht_error+'). Kiểm tra cảm biến hoặc chọn TEST.':'Không tìm thấy DHT20. Chọn TEST để xem dữ liệu giả lập và TinyML.'):requested?'Dữ liệu GIẢ LẬP · MQTT 1 giây · Có thể kích hoạt cảnh báo thật.':'Dữ liệu DHT20 · MQTT 10 giây');}
async function changeMode(test){if(modeBusy)return;modeBusy=true;$('realMode').disabled=$('testMode').disabled=true;try{await request('/sensor-mode',{method:'POST',body:new URLSearchParams({mode:test?'test':'real'})});put('modeMsg','Đã gửi yêu cầu chuyển chế độ.');}catch(e){put('modeMsg','Không đổi được chế độ: '+e.message);}finally{modeBusy=false;}}
$('realMode').onclick=()=>changeMode(false);$('testMode').onclick=()=>changeMode(true);
let ledBusy=false;
async function toggle(i){if(ledBusy)return;ledBusy=true;$('led1').disabled=$('led2').disabled=true;try{leds(await (await request('/toggle?led='+i)).json());put('ledMsg','');}catch(e){put('ledMsg','Không gửi được lệnh');}finally{ledBusy=false;$('led1').disabled=$('led2').disabled=false;}}
$('led1').onclick=()=>toggle(1);$('led2').onclick=()=>toggle(2);
function renderSync(d){
 const synced=Number(d.sync_id)>0;
 put('syncState',synced?'Đã gửi MQTT':'Local · chưa đồng bộ');
 $('syncState').className='badge '+(synced?'good':'warn');
 put('syncId',synced?'#'+d.sync_id:'--');
 put('syncAge',typeof d.sent_age_ms==='number'?(d.sent_age_ms/1000).toFixed(1)+' giây · #'+d.last_sent_id:'Chưa gửi');
 put('liveAvg',fixed(d.live_temp)+' °C · '+fixed(d.live_hum)+' %');
 put('syncNote',synced?'Các ô giám sát dùng mẫu đã gửi MQTT. Đối chiếu sample_id trên CoreIOT; chưa xác nhận server đã lưu.':(!d.wifi_connected?'Wi-Fi mất kết nối: đang hiển thị AVG local.':'Chờ MQTT gửi mẫu mới hoặc mẫu cũ đã quá hạn. Hiển thị AVG local.'));
}
async function pollData(){try{const d=await (await request('/sensors')).json();if(!modeBusy)renderMode(d);renderSync(d);put('temp',fixed(d.temp)+(typeof d.temp==='number'?' °C':''));put('hum',fixed(d.hum)+(typeof d.hum==='number'?' %':''));level('temp_level',d.temp_level);level('hum_level',d.hum_level);if(!ledBusy)leds(d);put('localState','Đã kết nối ESP32');$('localState').className='badge good';}catch(e){put('syncState','Mất kết nối');$('syncState').className='badge danger';put('syncNote','Không đọc được ESP32; số liệu cũ.');put('localState','Mất kết nối · dữ liệu cũ');$('localState').className='badge danger';$('led1').disabled=$('led2').disabled=true;$('realMode').disabled=$('testMode').disabled=true;testConnected=false;$('applyTest').disabled=true;put('lcdState','Mất kết nối');}
try{const a=await (await request('/ai')).json();if(!a.valid){put('aiState','Đang chờ dữ liệu mới');for(const id of ['pred','conf','cold','neutral','hot','raw','latency','count','stack'])put(id,'--');for(const k of ['cold','neutral','hot'])$('b'+k).style.width='0%';}else{put('aiState',a.age_ms>12000?'Dữ liệu cũ':'Đang hoạt động');put('pred',a.label);$('pred').className='value '+a.label.toLowerCase();put('conf',fixed(a.confidence)+'%');for(const key of ['cold','neutral','hot']){put(key,fixed(a[key])+'%');$('b'+key).style.width=Math.max(0,Math.min(100,a[key]))+'%';}put('raw',fixed(a.temperature)+'°C · '+fixed(a.humidity)+'%');put('latency',fixed(a.inference_us/1000,3)+' ms');put('count','#'+a.count);put('stack',a.stack_free+' B');}}catch(e){put('aiState','Mất kết nối · dữ liệu cũ');}finally{setTimeout(pollData,2000);}}
const form=$('wifiForm');
let formBusy=false,ackSent=false,gotIP=false,resetBusy=false,readyBefore=false;
let lastIP='';
let scanOnce=false,scanUiBusy=false,apReady=false,cloudKnown=false;
let knownNetworks=[];
function refreshNetworkButtons(){for(const b of $('networks').querySelectorAll('button'))b.disabled=!apReady||scanUiBusy||formBusy||resetBusy; $('scanBtn').disabled=!apReady||scanUiBusy||formBusy||resetBusy;}
function renderNetworks(){const list=$('networks');list.replaceChildren();for(const n of knownNetworks){const b=document.createElement('button');b.type='button';b.className='wifi-row';const name=document.createElement('span');name.textContent=n.ssid;const sub=document.createElement('small');sub.textContent=n.saved?'Đã lưu · Bấm để kết nối':n.secured?'Chưa lưu · Cần mật khẩu':'Mạng mở';name.append(sub);const r=document.createElement('span');r.className='wifi-rssi';r.textContent=n.rssi+' dBm';b.append(name,r);b.onclick=()=>{ $('ssid').value=n.ssid;$('pass').value='';if(!cloudKnown){$('cloudConfig').open=true;put('msg','Nhập CoreIOT Token lần đầu.');}if(n.saved&&cloudKnown){connectRequest('/connect',payload(true));}else{put('msg',n.saved?'Nhập Token lần đầu, rồi bấm kết nối.':n.secured?'Nhập mật khẩu Wi-Fi rồi bấm kết nối.':'Mạng mở: bấm kết nối, không cần mật khẩu.');if(n.saved){$('cloudConfig').open=true;}else if(n.secured)$('pass').focus();}};list.append(b);}refreshNetworkButtons();}
function payload(useKnown=false){return new URLSearchParams({ssid:$('ssid').value,pass:$('pass').value,mqttServer:$('mqttServer').value,mqttPort:$('mqttPort').value,mqttToken:$('mqttToken').value,useKnown:useKnown?'1':'0'});}
async function scanNetworks(){if(scanUiBusy||!apReady||formBusy||resetBusy)return;scanUiBusy=true;refreshNetworkButtons();setForm(false);$('useSaved').disabled=true;put('scanMsg','Đang quét Wi-Fi 2.4 GHz...');try{await request('/wifi-scan',{method:'POST'});for(let i=0;i<35;i++){await new Promise(r=>setTimeout(r,700));if(formBusy||resetBusy)break;try{const d=await(await request('/wifi-scan')).json();if(d.done&&!d.busy){knownNetworks=d.networks||[];renderNetworks();put('scanMsg',d.error|| (knownNetworks.length?knownNetworks.length+' mạng tìm thấy':'Không tìm thấy mạng. Quét lại hoặc nhập SSID tay.'));return;}}catch(e){/* AP radio can be briefly busy during scan */}}put('scanMsg','Chưa nhận được kết quả. Kết nối lại AP và bấm Quét lại.');}catch(e){put('scanMsg','Không bắt đầu được quét: '+e.message);}finally{scanUiBusy=false;refreshNetworkButtons();}}
$('scanBtn').onclick=scanNetworks;
try { lastIP=localStorage.getItem('esp32.lastStaIp')||''; } catch(e) {}
function showIP(ip){
  if(!/^\d{1,3}(\.\d{1,3}){3}$/.test(ip))return;
  lastIP=ip;
  try {localStorage.setItem('esp32.lastStaIp',ip);}catch(e){}
  const url='http://'+ip+'/';
  $('ipLink').href=url;put('ipLink',url);$('staLink').hidden=false;
}
function forgetIP(){lastIP='';gotIP=false;try{localStorage.removeItem('esp32.lastStaIp');}catch(e){}$('staLink').hidden=true;}
function setForm(enabled){for(const el of form.elements)el.disabled=!enabled;}
function disableConfig(){setForm(false);$('useSaved').disabled=true;$('scanBtn').disabled=true;for(const b of $('networks').querySelectorAll('button'))b.disabled=true;}
function switchMessage(){return 'Đã nhận IP STA. ESP32 sẽ tắt AP theo Lab 4. Kết nối máy tính vào Wi-Fi router, rồi mở IP mới bên dưới. Không cần nhập lại cấu hình.';}
async function pollWifi(){
  try{
    const d=await (await request('/wifi-status')).json();
    const ready=d.state==='ready'||d.state==='failed';
    const connected=['connected','switching','sta'].includes(d.state);
    const busy=formBusy||resetBusy||scanUiBusy||d.scanBusy;
    apReady=ready;cloudKnown=!!d.cloudKnown;
    $('mqttToken').required=!cloudKnown;put('cloudState',cloudKnown?'· Đã có Token':'· Cần nhập Token');
    if(!busy){setForm(ready);$('useSaved').disabled=!(ready&&d.saved);refreshNetworkButtons();}else disableConfig();
    put('savedState',(d.saved?'LittleFS: Đã lưu cấu hình · '+d.profileCount+' mạng đã nhớ':'LittleFS: Chưa xác nhận cấu hình lưu Flash')+(d.historySaved?'':' · Lịch sử Wi-Fi chưa lưu được')); 
    if(ready){
      put('wifiState','AP · Sẵn sàng cấu hình');
      if(!readyBefore&&!busy){$('ssid').value=d.ssid||'';$('mqttServer').value=d.mqttServer||'app.coreiot.io';$('mqttPort').value=d.mqttPort||1883;$('cloudConfig').open=!cloudKnown;}
      if(!scanOnce&&!busy){scanOnce=true;scanNetworks();}
      gotIP=false;ackSent=false;$('staLink').hidden=true;
      if(d.state==='failed'&&!busy)put('msg','Kết nối thất bại: '+d.error+' — Có thể thử lại bằng cấu hình đã lưu nếu có.');
      else if(!readyBefore&&!busy)put('msg',d.saved?'Bấm một mạng đã nhớ hoặc kết nối mạng dùng lần cuối.':'Nhập cấu hình lần đầu.');
    }else if(connected){
      scanOnce=false;knownNetworks=[];$('networks').replaceChildren();put('scanMsg','Nhấn BOOT để chọn mạng khác.');
      gotIP=true;showIP(d.ip);
      put('wifiState','STA · Wi-Fi '+d.ssid+' · IP '+d.ip);
      if(d.state==='sta'&&location.hostname===d.ip){
        put('msg',d.saved?'Đang truy cập qua STA. Cấu hình đã lưu; không cần nhập lại.':'Đang truy cập qua STA. Lưu Flash chưa thành công.');
      }else{
        put('msg',(d.saved?'Đã lưu cấu hình. ':'Chưa lưu được vào Flash. ')+switchMessage());
      }
      if(d.state==='connected'&&!ackSent&&!resetBusy&&gotIP&&d.ip===lastIP){
        ackSent=true;
        setTimeout(async()=>{try{await request('/confirm-sta',{method:'POST'});}catch(e){ackSent=false;}},5000);
      }
    }else{
      put('wifiState','Đang kết nối Wi-Fi...');
      put('msg',d.state==='reconnecting'?'STA đang thử khôi phục kết nối.':'Đang kết nối. AP vẫn được giữ trong giai đoạn này.');
    }
    readyBefore=ready;
  }catch(e){
    apReady=false;disableConfig();if(!scanUiBusy)readyBefore=false;
    put('wifiState','Mất kết nối với WebServer');
    put('savedState','Không xác minh được trạng thái lưu khi mất kết nối.');
    if(gotIP&&lastIP){showIP(lastIP);put('msg',switchMessage());}
    else if(lastIP){showIP(lastIP);put('msg','IP STA lần trước (có thể đã đổi). Kết nối Wi-Fi router và thử IP này, hoặc xem STA IP mới trên Serial.');}
    else if(!formBusy&&!resetBusy)put('msg','Kiểm tra Wi-Fi đang dùng. Nếu ESP32 đã chuyển STA, xem IP mới trên Serial Monitor.');
  }finally{setTimeout(pollWifi,1200);}
}
async function connectRequest(url,body){
  if(formBusy||resetBusy)return;
  formBusy=true;ackSent=false;gotIP=false;readyBefore=false;
  disableConfig();put('msg','Đang gửi yêu cầu...');
  try{await request(url,{method:'POST',...(body?{body}:{})});$('pass').value='';$('mqttToken').value='';}
  catch(e){put('msg','Yêu cầu chưa xác nhận: '+e.message);}
  finally{formBusy=false;}
}
form.onsubmit=e=>{e.preventDefault();connectRequest('/connect',payload(false));};
$('useSaved').onclick=()=>connectRequest('/connect-saved');
$('resetConfig').onclick=async()=>{
  if(resetBusy||formBusy||!confirm('Xóa toàn bộ mật khẩu Wi-Fi đã nhớ và cấu hình CoreIOT?'))return;
  resetBusy=true;disableConfig();
  try{put('msg',await(await request('/reset-config',{method:'POST'})).text());form.reset();forgetIP();ackSent=false;readyBefore=false;scanOnce=false;knownNetworks=[];renderNetworks();}
  catch(e){put('msg',e.message);}finally{resetBusy=false;}
};
if(lastIP)showIP(lastIP);
setForm(false);
pollData();pollWifi();
</script></body></html>
)IOTDASH";
}

// ========== Handlers ==========
String mainPage() { return String(dashboardPage()); }
void handleRoot() { server.sendHeader("Cache-Control", "no-store"); server.send_P(200, "text/html; charset=utf-8", dashboardPage()); }

// Shared LED control: both HTTP and MQTT use the same state and mutex.
static SemaphoreHandle_t ledMutex = nullptr;

static void applyLedLocked(uint8_t led, bool on)
{
    if (led == 1) {
        digitalWrite(LED1_PIN, on ? HIGH : LOW);
        led1_state = on;
    } else {
        strip.setPixelColor(0, on ? strip.Color(255, 0, 0) : strip.Color(0, 0, 0));
        strip.show();
        led2_state = on;
    }
}

bool getLedStates(bool &led1, bool &led2)
{
    if (!ledMutex || xSemaphoreTake(ledMutex, pdMS_TO_TICKS(20)) != pdTRUE)
        return false;
    led1 = led1_state;
    led2 = led2_state;
    xSemaphoreGive(ledMutex);
    return true;
}

bool setLedState(uint8_t led, bool on)
{
    if (led != 1 && led != 2) return false;
    if (!ledMutex || xSemaphoreTake(ledMutex, pdMS_TO_TICKS(20)) != pdTRUE)
        return false;
    applyLedLocked(led, on);
    xSemaphoreGive(ledMutex);
    Serial.printf("[LED] LED%u %s\n", (unsigned)led, on ? "ON" : "OFF");
    return true;
}

void handleToggle()
{
    int led = server.arg("led").toInt();
    if (led != 1 && led != 2) {
        server.send(400, "application/json", "{\"error\":\"Invalid LED\"}");
        return;
    }
    if (!ledMutex || xSemaphoreTake(ledMutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        server.send(503, "application/json", "{\"error\":\"LED busy\"}");
        return;
    }
    bool on = !(led == 1 ? led1_state : led2_state);
    applyLedLocked(led, on);
    bool a = led1_state, b = led2_state;
    xSemaphoreGive(ledMutex);
    Serial.printf("[LED][WEB] LED%d %s\n", led, on ? "ON" : "OFF");
    server.send(200, "application/json",
        "{\"led1\":\"" + String(a ? "ON" : "OFF") +
        "\",\"led2\":\"" + String(b ? "ON" : "OFF") + "\"}");
}

// LAB4 - Exercise 5: read one shared averaged snapshot.
void handleSensors()
{
    SensorSnapshot s;
    StaticJsonDocument<1024> doc;
    bool requested = getTestMode();
    uint32_t syncId = 0;
    bool available = getDisplaySnapshot(&s, &syncId);
    PublishedSnapshot sent = lastPublished();
    doc["sync_id"] = syncId;
    doc["last_sent_id"] = sent.id;
    if (sent.id) doc["sent_age_ms"] = uint32_t(millis() - sent.sentMs);
    else doc["sent_age_ms"] = nullptr;
    doc["wifi_connected"] = isWifiConnected.load();
    SensorSnapshot live;
    if (getSensorSnapshot(&live)) {
        doc["live_temp"] = live.temperature;
        doc["live_hum"] = live.humidity;
    } else {
        doc["live_temp"] = nullptr;
        doc["live_hum"] = nullptr;
    }
    bool ready = available && s.testMode == requested;
    doc["test_mode"] = requested;
    doc["lcd_available"] = isLcdAvailable();
    doc["dht_available"] = isDhtAvailable();
    doc["dht_error"] = getDhtError();
    doc["test_stage"] = requested ? getActiveTestStage()+1 : 0;
    doc["sensor_ready"] = ready;
    doc["mode_pending"] = available && s.testMode != requested;
    if (ready) {
        doc["temp"] = s.temperature;
        doc["hum"] = s.humidity;
        doc["temp_level"] = s.temp_level;
        doc["hum_level"] = s.hum_level;
    } else {
        doc["temp"] = nullptr;
        doc["hum"] = nullptr;
        doc["temp_level"] = "unknown";
        doc["hum_level"] = "unknown";
    }
    bool a, b;
    if (!getLedStates(a, b)) {
        server.send(503, "application/json", "{\"error\":\"LED busy\"}");
        return;
    }
    doc["led1"] = a ? "ON" : "OFF";
    doc["led2"] = b ? "ON" : "OFF";
    String json;
    serializeJson(doc, json);
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", json);
}

static void handleSensorMode()
{
    String mode = server.arg("mode");
    if (mode != "real" && mode != "test") {
        server.send(400,"application/json","{\"error\":\"Invalid mode\"}");
        return;
    }
    setTestMode(mode == "test");
    Serial.printf("[WEB][MODE] Requested %s\n", mode == "test" ? "TEST" : "REAL");
    server.sendHeader("Cache-Control", "no-store");
    server.send(200,"application/json","{\"accepted\":true}");
}

static void handleTestPlanGet() {
    TestPlan p{}; getTestPlan(p);
    DynamicJsonDocument doc(2048);
    doc["revision"]=p.revision;
    JsonArray arr=doc.createNestedArray("stages");
    for(uint8_t i=0;i<p.count;++i) {
        JsonObject x=arr.createNestedObject();
        x["temperature"]=p.stages[i].temperature;
        x["humidity"]=p.stages[i].humidity;
        x["seconds"]=p.stages[i].seconds;
    }
    String json; serializeJson(doc,json);
    server.sendHeader("Cache-Control","no-store"); server.send(200,"application/json",json);
}
static void handleTestPlanPost() {
    if(!getTestMode()) {server.send(409,"text/plain","Enable TEST first");return;}
    const String body=server.arg("plain");
    if(body.length()>1800) {server.send(413,"text/plain","Plan too large");return;}
    DynamicJsonDocument doc(2048);
    if(deserializeJson(doc,body)) {server.send(400,"text/plain","Invalid JSON");return;}
    JsonArray arr=doc["stages"].as<JsonArray>();
    if(arr.isNull()||arr.size()<1||arr.size()>MAX_TEST_STAGES) {server.send(400,"text/plain","Use 1-12 stages");return;}
    TestPlan p{};
    for(JsonVariant v:arr) {
        if(!v.is<JsonObject>()||!v["temperature"].is<float>()||!v["humidity"].is<float>()||!v["seconds"].is<int>()) {
            server.send(400,"text/plain","Numeric temperature, humidity, integer seconds required");return;
        }
        int sec=v["seconds"].as<int>();
        if(sec<5||sec>120) {server.send(400,"text/plain","Duration 5-120 seconds");return;}
        p.stages[p.count++]={v["temperature"].as<float>(),v["humidity"].as<float>(),(uint16_t)sec};
    }
    if(!setTestPlan(p)) {server.send(400,"text/plain","Temperature -20..80, humidity 0..100, duration 5..120");return;}
    Serial.printf("[WEB][TEST] Applied %u stage(s)\n", (unsigned)p.count);
    for (uint8_t i=0;i<p.count;++i) Serial.printf("[WEB][TEST] Step %u: T=%.2f C H=%.2f %% duration=%us\n", (unsigned)(i+1),p.stages[i].temperature,p.stages[i].humidity,(unsigned)p.stages[i].seconds);
    server.send(200,"application/json","{\"accepted\":true}");
}

static void handleAI()
{
    TinyMLResult ai{};
    StaticJsonDocument<512> doc;
    bool valid = getTinyMLResult(ai);
    doc["valid"] = valid;
    if (valid) {
        const char *labels[] = {"COLD", "NEUTRAL", "HOT"};
        float scores[] = {ai.cold, ai.neutral, ai.hot};
        doc["label"] = labels[ai.predictedClass];
        doc["confidence"] = scores[ai.predictedClass] * 100.0f;
        doc["cold"] = ai.cold * 100.0f;
        doc["neutral"] = ai.neutral * 100.0f;
        doc["hot"] = ai.hot * 100.0f;
        doc["temperature"] = ai.temperature;
        doc["humidity"] = ai.humidity;
        doc["count"] = ai.inferenceCount;
        doc["inference_us"] = ai.inferenceUs;
        doc["stack_free"] = ai.stackFree;
        doc["age_ms"] = (uint32_t)(millis() - ai.updatedMs);
    }
    String json;
    serializeJson(doc, json);
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", json);
}

void handleSettings() { server.sendHeader("Location", "/#settings"); server.send(302, "text/plain", ""); }

static void requestConnection(const DeviceConfig &candidate, bool saved)
{
    pendingConfig = candidate;
    autoConnect = false;
    usingSavedConfig = saved;
    configSaved = saved;
    wifi_ssid = candidate.wifi_ssid;
    wifi_password = candidate.wifi_pass;
    staIp = "";
    wifiError = "";
    wifiState = WifiState::CONNECT_REQUESTED;
}

static void handleConnectSaved()
{
    if (!configIdle() || scanBusy()) {
        server.send(409, "text/plain", "Wi-Fi configuration is busy");
        return;
    }
    DeviceConfig saved;
    if (!getDeviceConfig(saved) || saved.wifi_ssid.isEmpty() || saved.coreiot_token.isEmpty()) {
        server.send(409, "text/plain; charset=utf-8", "Chưa có cấu hình đã lưu hợp lệ.");
        return;
    }
    requestConnection(saved, true);
    // Manual reconnection must still display IP and await browser ACK.
    server.send(202, "text/plain", "Connecting using saved configuration...");
}

void handleConnect()
{
    if (!configIdle() || scanBusy()) {
        server.send(409, "text/plain", "Wi-Fi configuration is busy");
        return;
    }
    if (!server.hasArg("ssid") || server.arg("ssid").isEmpty()) {
        server.send(400, "text/plain", "SSID is required");
        return;
    }
    DeviceConfig candidate;
    candidate.wifi_ssid = server.arg("ssid");
    candidate.wifi_pass = server.arg("pass");
    if (server.arg("useKnown") == "1") {
        int i=profileIndex(candidate.wifi_ssid);
        if(i<0) { server.send(409,"text/plain","Unknown saved network"); return; }
        candidate.wifi_pass=profiles[i].pass;
    }
    candidate.coreiot_server = server.arg("mqttServer");
    candidate.coreiot_server.trim();
    candidate.coreiot_token = server.arg("mqttToken");
    candidate.coreiot_token.trim();
    if(candidate.coreiot_token.isEmpty()) {
        DeviceConfig previous; getDeviceConfig(previous);
        candidate.coreiot_token=previous.coreiot_token;
    }
    String portText = server.arg("mqttPort");
    bool portValid = !portText.isEmpty() && portText.length() <= 5;
    for (unsigned int i = 0; i < portText.length(); ++i) {
        if (portText[i] < '0' || portText[i] > '9') portValid = false;
    }
    long port = portText.toInt();
    if (candidate.wifi_ssid.length() > 32 || candidate.wifi_pass.length() > 64 ||
        candidate.coreiot_server.isEmpty() || candidate.coreiot_server.length() > 253 ||
        candidate.coreiot_token.isEmpty() || candidate.coreiot_token.length() > 256 ||
        !portValid || port < 1 || port > 65535) {
        server.send(400, "text/plain; charset=utf-8", "Cấu hình Wi-Fi hoặc CoreIOT không hợp lệ");
        return;
    }
    candidate.coreiot_port = static_cast<uint16_t>(port);
    requestConnection(candidate, false);
    server.send(202, "text/plain", "Connecting...");
}

void handleWifiStatus()
{
    const char *state = "ready";
    switch (wifiState) {
        case WifiState::CONNECT_REQUESTED:
        case WifiState::CONNECTING: state = "connecting"; break;
        case WifiState::WAIT_ACK: state = "connected"; break;
        case WifiState::SWITCH_PENDING: state = "switching"; break;
        case WifiState::STA_READY: state = isWifiConnected.load() ? "sta" : "reconnecting"; break;
        case WifiState::FAILED: state = "failed"; break;
        default: break;
    }
    DeviceConfig saved;
    bool savedOnFlash = getDeviceConfig(saved);
    StaticJsonDocument<1536> doc;
    doc["state"] = state;
    doc["ip"] = staIp;
    doc["error"] = wifiError;
    doc["saved"] = savedOnFlash;
    doc["cloudKnown"] = !saved.coreiot_token.isEmpty();
    doc["profileCount"] = profileCount;
    doc["historySaved"] = historySaved;
    doc["scanBusy"] = scanBusy();
    // Never send Wi-Fi password or access token to the browser.
    const bool idle = wifiState == WifiState::AP_READY || wifiState == WifiState::FAILED;
    const DeviceConfig &visible = idle ? saved : pendingConfig;
    doc["savedSsid"] = saved.wifi_ssid;
    doc["ssid"] = visible.wifi_ssid;
    doc["mqttServer"] = visible.coreiot_server;
    doc["mqttPort"] = visible.coreiot_port;
    String json;
    serializeJson(doc, json);
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", json);
}

void handleConfirmSTA()
{
    if (wifiState == WifiState::WAIT_ACK) {
        ack_ms = millis();
        wifiState = WifiState::SWITCH_PENDING;
        Serial.println("[WIFI] Browser acknowledged STA IP");
    }
    if (wifiState == WifiState::SWITCH_PENDING || wifiState == WifiState::STA_READY) {
        server.send(200, "text/plain", "ACK received");
    } else {
        server.send(409, "text/plain", "No pending STA connection");
    }
}

static void handleResetConfig()
{
    if (!configIdle() || scanBusy()) {
        server.send(409, "text/plain; charset=utf-8", "Nhấn BOOT để trở về AP trước khi xóa.");
        return;
    }
    if (!initConfigStorage() ||
        (LittleFS.exists(PROFILES_FILE) && !LittleFS.remove(PROFILES_FILE)) ||
        (LittleFS.exists(PROFILES_TEMP) && !LittleFS.remove(PROFILES_TEMP)) ||
        !Delete_info_File()) {
        server.send(500, "text/plain; charset=utf-8", "Không xóa được cấu hình trong Flash.");
        return;
    }
    for(uint8_t i=0;i<profileCount;++i) profiles[i]=WifiProfile{};
    profileCount=0; historySaved=true; cancelScan();
    setDeviceConfig(DeviceConfig{}, false);
    pendingConfig = DeviceConfig{};
    configSaved = false;
    wifiState = WifiState::AP_READY;
    server.send(200, "text/plain; charset=utf-8", "Đã xóa cấu hình. Hãy nhập lại thông tin.");
}

void setupServer()
{
    server.on("/", HTTP_GET, handleRoot);
    server.on("/toggle", HTTP_GET, handleToggle);
    server.on("/sensors", HTTP_GET, handleSensors);
    server.on("/sensor-mode", HTTP_POST, handleSensorMode);
    server.on("/test-plan", HTTP_GET, handleTestPlanGet);
    server.on("/test-plan", HTTP_POST, handleTestPlanPost);
    server.on("/ai", HTTP_GET, handleAI);
    server.on("/settings", HTTP_GET, handleSettings);
    server.on("/connect", HTTP_POST, handleConnect);
    server.on("/connect-saved", HTTP_POST, handleConnectSaved);
    server.on("/wifi-status", HTTP_GET, handleWifiStatus);
    server.on("/wifi-scan", HTTP_POST, handleScanStart);
    server.on("/wifi-scan", HTTP_GET, handleScanStatus);
    server.on("/confirm-sta", HTTP_POST, handleConfirmSTA);
    server.on("/reset-config", HTTP_POST, handleResetConfig);
    server.begin();
}

void startAP()
{
    cancelScan();
    WiFi.setAutoReconnect(false);
    isWifiConnected = false;
    wifiSession.fetch_add(1);
    autoConnect = false;
    usingSavedConfig = false;
    staLossPending = false;
    connecting = false;
    staIp = "";
    wifiError = "";
    wifi_password = "";
    wifiState = WifiState::AP_READY;
    isAPMode = true;
    if (!WiFi.mode(WIFI_AP) || !WiFi.softAP(ssid.c_str(), password.c_str())) {
        Serial.println("[WIFI] AP startup failed");
    }
    Serial.println("[WIFI] Mode: AP");
    Serial.print("[WIFI] AP IP: ");
    Serial.println(WiFi.softAPIP());
}

// Called only by main_server_task (via connectToWiFi or state processing).
static void failWifi(const char *reason)
{
    isWifiConnected = false;
    wifiSession.fetch_add(1);
    autoConnect = false;
    connecting = false;
    staIp = "";
    wifi_password = "";
    wifiError = reason;
    usingSavedConfig = false;
    staLossPending = false;
    // STA_READY may have disabled AP already: ensure AP is actually started.
    if (!WiFi.mode(WIFI_AP) || !WiFi.softAP(ssid.c_str(), password.c_str())) {
        Serial.println("[WIFI] Could not restore AP mode");
    }
    isAPMode = true;
    wifiState = WifiState::FAILED;
    Serial.printf("[WIFI] FAILED: %s\n", reason);
    Serial.println("[WIFI] Mode: AP - retry available");
}

void connectToWiFi()
{
    WiFi.setAutoReconnect(true);
    // Keep AP running while enabling the station interface.
    if (!WiFi.mode(WIFI_AP_STA)) {
        failWifi("Cannot enable AP_STA");
        return;
    }
    isAPMode = true;
    isWifiConnected = false;
    connecting = true;
    wifiState = WifiState::CONNECTING;
    connect_start_ms = millis();
    Serial.println("[WIFI] Mode: AP_STA - connecting");
    if (wifi_password.isEmpty()) {
        WiFi.begin(wifi_ssid.c_str());
    } else {
        WiFi.begin(wifi_ssid.c_str(), wifi_password.c_str());
    }
    // Never print Wi-Fi credentials.
}

void main_server_task(void *pvParameters)
{
    pinMode(BOOT_PIN, INPUT_PULLUP);
    ledMutex = xSemaphoreCreateMutex();
    if (!ledMutex) {
        Serial.println("[LED] Mutex creation failed!");
        vTaskDelete(NULL);
        return;
    }
    // Preserve NeoPixel initialization from Exercise 1.
    strip.begin();
    strip.setBrightness(50);
    strip.clear();
    strip.show();

    WiFi.persistent(false);
    loadProfiles();
    startAP();
    setupServer(); // Register HTTP routes once.
    if (getDeviceConfig(pendingConfig) && !pendingConfig.coreiot_token.isEmpty()) {
        wifi_ssid = pendingConfig.wifi_ssid;
        wifi_password = pendingConfig.wifi_pass;
        autoConnect = true;
        usingSavedConfig = true;
        configSaved = true;
        wifiState = WifiState::CONNECT_REQUESTED;
        Serial.println("[WIFI] Auto-connect using saved configuration");
    }
    bool lastBoot = HIGH;
    bool stableBoot = HIGH;
    unsigned long bootChanged = millis();
    unsigned long lastHandle = millis();
    unsigned long lastTimingLog = millis();

    while (1) {
        unsigned long now = millis();
        unsigned long gap = now - lastHandle;
        lastHandle = now;
        if (gap > 100 && now - lastTimingLog >= 1000) {
            Serial.printf("[WIFI] handleClient gap: %lu ms\n", gap);
            lastTimingLog = now;
        }
        server.handleClient();
        now = millis();

        // Non-blocking BOOT debounce.
        bool reading = digitalRead(BOOT_PIN);
        if (reading != lastBoot) {
            lastBoot = reading;
            bootChanged = now;
        }
        if (reading != stableBoot && now - bootChanged >= BOOT_DEBOUNCE_MS) {
            stableBoot = reading;
            if (stableBoot == LOW) {
                Serial.println("[WIFI] BOOT - return to AP");
                startAP();
            }
        }

        processScan();
        switch (wifiState) {
            case WifiState::CONNECT_REQUESTED:
                connectToWiFi();
                break;

            case WifiState::CONNECTING:
                if (WiFi.status() == WL_CONNECTED &&
                    WiFi.localIP() != IPAddress(0, 0, 0, 0)) {
                    staIp = WiFi.localIP().toString();
                    success_ms = millis();
                    connecting = false;
                    Serial.print("[WIFI] STA IP: ");
                    Serial.println(staIp);
                    if (!usingSavedConfig) {
                        DeviceConfig previous;
                        bool hadPrevious=getDeviceConfig(previous);
                        configSaved = initConfigStorage() && Save_info_File(pendingConfig);
                        if(configSaved) {
                            if(hadPrevious) rememberProfile(previous.wifi_ssid,previous.wifi_pass);
                            rememberProfile(pendingConfig.wifi_ssid,pendingConfig.wifi_pass);
                            historySaved=saveProfiles();
                            if(!historySaved) Serial.println("[WIFI] Profile history save failed; active config saved");
                        }
                        setDeviceConfig(pendingConfig, configSaved);
                        if (!configSaved) Serial.println("[CONFIG] Save failed; using RAM configuration");
                    }
                    // Cloud can start as soon as STA has an IP, independently of browser ACK.
                    isWifiConnected = true;
                    xSemaphoreGive(xBinarySemaphoreInternet);
                    if (autoConnect) {
                        ack_ms = millis();
                        wifiState = WifiState::SWITCH_PENDING;
                        autoConnect = false;
                    } else {
                        wifiState = WifiState::WAIT_ACK;
                        Serial.println("[WIFI] AP remains on; waiting for browser ACK");
                    }
                } else if (now - connect_start_ms >= CONNECT_TIMEOUT_MS) {
                    failWifi("Connection timeout");
                }
                break;

            case WifiState::WAIT_ACK:
                if (WiFi.status() != WL_CONNECTED) {
                    failWifi("STA connection lost");
                } else if (now - success_ms >= ACK_TIMEOUT_MS) {
                    // LAB4: do not leave AP+STA running indefinitely.
                    // Serial remains the fallback if the browser never got the IP.
                    Serial.printf("[WIFI] Browser ACK timeout; switching to STA. IP: %s\n", staIp.c_str());
                    ack_ms = now;
                    wifiState = WifiState::SWITCH_PENDING;
                }
                break;

            case WifiState::SWITCH_PENDING:
                if (WiFi.status() != WL_CONNECTED) {
                    failWifi("STA connection lost");
                } else if (now - ack_ms >= AP_GRACE_MS) {
                    if (!WiFi.mode(WIFI_STA)) {
                        failWifi("Cannot switch to STA");
                        break;
                    }
                    wifiState = WifiState::STA_READY;
                    isAPMode = false;
                    bool connectedNow = WiFi.status() == WL_CONNECTED &&
                                        WiFi.localIP() != IPAddress(0, 0, 0, 0);
                    bool wasConnected = isWifiConnected.exchange(connectedNow);
                    wifi_password = "";
                    Serial.println("[WIFI] AP disabled - Mode: STA");
                    if (connectedNow && !wasConnected) xSemaphoreGive(xBinarySemaphoreInternet);
                }
                break;

            case WifiState::STA_READY: {
                bool connectedNow = WiFi.status() == WL_CONNECTED &&
                                    WiFi.localIP() != IPAddress(0, 0, 0, 0);
                if (connectedNow) {
                    String newIp = WiFi.localIP().toString();
                    if (newIp != staIp || staLossPending) {
                        staIp = newIp;
                        Serial.printf("[WIFI] STA IP: %s\n", staIp.c_str());
                    }
                    staLossPending = false;
                    if (!isWifiConnected.exchange(true)) xSemaphoreGive(xBinarySemaphoreInternet);
                } else {
                    if (isWifiConnected.exchange(false)) wifiSession.fetch_add(1);
                    if (!staLossPending) {
                        staLossPending = true;
                        staLostSince = now;
                        Serial.println("[WIFI] STA lost; waiting for reconnect");
                    } else if (now - staLostSince >= CONNECT_TIMEOUT_MS) {
                        failWifi("STA reconnect timeout");
                    }
                }
                break;
            }
            default:
                break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
