#include "temp_humi_monitor.h"
#include "sensor_avg.h"
#include "published_snapshot.h"
#include "global.h"
#include <Wire.h>
#include <atomic>
#include <math.h>

static std::atomic<bool> requestedTest{false};
static std::atomic<bool> lcdAvailable{false};
static std::atomic<bool> dhtAvailable{false};
static std::atomic<int> dhtError{-100};
bool isDhtAvailable() { return dhtAvailable.load(); }
int getDhtError() { return dhtError.load(); }
static std::atomic<int> activeStage{-1};
static portMUX_TYPE planMux = portMUX_INITIALIZER_UNLOCKED;
static TestPlan testPlan = {{
    {18, 55, 10},  // COLD
    {25, 55, 10},  // NEUTRAL
    {28, 55, 10},  // Comfort boundary
    {32, 55, 10},  // CAUTION
    {37, 65, 10},  // WARNING + HUMID
    {48, 55, 10},  // TEMP DANGER
    {25, 55, 10},  // RECOVERY
    {25, 90, 10},  // HUM DANGER
    {25, 55, 10},  // RECOVERY
    {28, 20, 10},  // DRY
    {48, 90, 10},  // BOTH DANGER
    {25, 55, 10}   // RECOVERY
}, 12, 1};
bool getTestMode() { return requestedTest.load(); }
void setTestMode(bool enabled) { requestedTest.store(enabled); }
bool isLcdAvailable() { return lcdAvailable.load(); }
int getActiveTestStage() { return activeStage.load(); }
void getTestPlan(TestPlan &out) {
    portENTER_CRITICAL(&planMux);
    out = testPlan;
    portEXIT_CRITICAL(&planMux);
}
bool setTestPlan(const TestPlan &plan) {
    if (!plan.count || plan.count > MAX_TEST_STAGES) return false;
    for (uint8_t i=0;i<plan.count;++i) {
        const auto &s=plan.stages[i];
        if (!isfinite(s.temperature) || s.temperature < -20 || s.temperature > 80 ||
            !isfinite(s.humidity) || s.humidity < 0 || s.humidity > 100 ||
            s.seconds < 5 || s.seconds > 120) return false;
    }
    portENTER_CRITICAL(&planMux);
    uint32_t revision = testPlan.revision + 1;
    testPlan = plan;
    testPlan.revision = revision;
    portEXIT_CRITICAL(&planMux);
    return true;
}

DHT20 dht20;
static constexpr uint8_t LCD_ADDR = 33; // 0x21, per original lab
LiquidCrystal_I2C lcd(LCD_ADDR,16,2);
static bool wireReady=false;
static bool i2cPresent(uint8_t addr) {
    if (!wireReady) return false;
    Wire.beginTransmission(addr);
    return Wire.endTransmission()==0;
}
// Only sensor task accesses Wire and LCD. No LCD calls when it does not ACK.
static void refreshLCD() {
    bool found=i2cPresent(LCD_ADDR);
    if(found && !lcdAvailable.load()) {
        lcd.begin(); lcd.backlight(); lcd.clear();
        found=i2cPresent(LCD_ADDR);
        if(found) Serial.println("[LCD] Connected (0x21)");
    } else if(!found && lcdAvailable.load()) {
        Serial.println("[LCD] Disconnected - dashboard remains active");
    }
    lcdAvailable.store(found);
}
static void lcdLine(uint8_t row,const char *s) {
    if(!lcdAvailable.load()) return;
    // Recheck before writing, so absent LCD is not repeatedly accessed.
    if(!i2cPresent(LCD_ADDR)) { lcdAvailable.store(false); return; }
    char line[17]; snprintf(line,sizeof(line),"%-16.16s",s);
    lcd.setCursor(0,row); lcd.print(line);
}
// The bundled DHT20::read() has an unbounded busy loop. Use its
// asynchronous methods with a deadline instead, and skip absent sensors.
static bool readDHT(float &t,float &h) {
    bool found=i2cPresent(0x38);
    dhtAvailable.store(found);
    if(!found) { dhtError.store(-100); return false; }
    int result=dht20.requestData();
    if(result!=0) { dhtError.store(result); return false; }
    vTaskDelay(pdMS_TO_TICKS(80));
    uint32_t start=millis();
    while(dht20.isMeasuring()) {
        if(getTestMode() || millis()-start>=250) { dhtError.store(-14); return false; }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    result=dht20.readData();
    if(result<0) { dhtError.store(result); return false; }
    result=dht20.convert();
    if(result!=DHT20_OK) { dhtError.store(result); return false; }
    t=dht20.getTemperature(); h=dht20.getHumidity();
    if(!isfinite(t)||!isfinite(h)||h<0||h>100) { dhtError.store(-101); return false; }
    dhtError.store(0); return true;
}

void temp_humi_monitor(void *pvParameters) {
    wireReady=Wire.begin(11,12);
    if(wireReady) Wire.setTimeOut(50);
    refreshLCD();
    if(!lcdAvailable.load()) Serial.println("[LCD] Not found - optional, continuing");
    dhtAvailable.store(i2cPresent(0x38));
    if(dhtAvailable.load()) Serial.println("[DHT20] Detected at 0x38");
    else Serial.println("[DHT20] Not found - REAL waits, TEST remains available");
    bool test=getTestMode(), hadSample=false;
    TestPlan plan{}; getTestPlan(plan);
    resetSensorAverage(test);
    uint8_t stage=0;
    uint32_t stageStart=millis(), lastPrint=millis()-1000, lastLCDProbe=millis();
    int lastStage=-1;
    int lastError=INT32_MIN;
    Serial.printf("[MODE] %s\n",test?"TEST":"REAL");
    while(1) {
        uint32_t started=millis();
        bool next=getTestMode();
        TestPlan updated{}; getTestPlan(updated);
        if(next!=test || (next && updated.revision!=plan.revision)) {
            test=next; plan=updated; stage=0; lastStage=-1;
            stageStart=millis(); hadSample=false; activeStage.store(-1); lastError=INT32_MIN;
            resetSensorAverage(test);
            glob_temperature=glob_humidity=NAN;
            Serial.printf("[MODE] %s - AVG reset, plan revision %lu\n",test?"TEST":"REAL",(unsigned long)plan.revision);
        } else if(!test) plan=updated;
        float t=NAN,h=NAN;
        bool valid=false;
        if(test) {
            if(plan.count>1 && millis()-stageStart>=uint32_t(plan.stages[stage].seconds)*1000U) {
                stage=(stage+1)%plan.count; stageStart=millis();
            }
            activeStage.store(stage);
            t=plan.stages[stage].temperature; h=plan.stages[stage].humidity;
            valid=true;
            if(lastStage!=stage) {
                Serial.printf("[TEST %u/%u] T: %.2f H: %.2f, %us\n",unsigned(stage+1),unsigned(plan.count),t,h,unsigned(plan.stages[stage].seconds));
                lastStage=stage;
            }
        } else {
            activeStage.store(-1);
            valid=readDHT(t,h);
        }
        // Do not publish a sample from the old mode or old test plan.
        TestPlan current{}; getTestPlan(current);
        if(getTestMode()!=test || (test && current.revision!=plan.revision)) {
            vTaskDelay(pdMS_TO_TICKS(10)); continue;
        }
        if(valid) {
            glob_temperature=t; glob_humidity=h;
            addSample(t,h); hadSample=true;
        } else {
            if(hadSample) resetSensorAverage(false);
            hadSample=false; glob_temperature=glob_humidity=NAN;
        }
        if(millis()-lastLCDProbe>=2000) {
            lastLCDProbe=millis(); refreshLCD();
            if(test) dhtAvailable.store(i2cPresent(0x38));
        }
        if(!test || millis()-lastPrint>=1000) {
            lastPrint=millis();
            float ta,ha;
            if(valid && getAverage(&ta,&ha)) {
                if (test) Serial.printf("[TEST %u/%u] ", (unsigned)(stage+1),(unsigned)plan.count);
                else Serial.print("[REAL] ");
                Serial.printf("[RAW] Temp: %.2f C | Hum: %.2f %% || [AVG] Temp: %.2f C | Hum: %.2f %%\n",t,h,ta,ha);
                if (!test && lastError != 0) { Serial.println("[DHT20] Valid sample received"); lastError=0; }
                SensorSnapshot display;
                if (getDisplaySnapshot(&display)) { ta = display.temperature; ha = display.humidity; }
                char line[24];
                snprintf(line,sizeof(line),"%c T:%6.2f C",test?'T':'R',ta); lcdLine(0,line);
                snprintf(line,sizeof(line),"%c H:%6.2f %%",test?'T':'R',ha); lcdLine(1,line);
            } else {
                if (!test) {
                    const int err=dhtError.load();
                    if (err != lastError) {
                        Serial.printf("[DHT20] No valid sample, status=%d (REAL waits; TEST available)\n",err);
                        lastError=err;
                    }
                    lcdLine(0,"REAL: No data"); lcdLine(1,"Check DHT20");
                }
            }
        }
        // Poll mode at <= 100 ms during idle rather than blocking for 2 s.
        uint32_t period=test?250:2000;
        do {
            vTaskDelay(pdMS_TO_TICKS(20));
            if(getTestMode()!=test) break;
            if(test) { TestPlan now{}; getTestPlan(now); if(now.revision!=plan.revision) break; }
        } while(millis()-started<period);
    }
}
