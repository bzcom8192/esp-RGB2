#include "Arduino.h"
#include "Preferences.h"
#include "Adafruit_NeoPixel.h"
#include "credentials.h"
#include "version.h"
#include "variable.h"
#include "led_config.h"
#include "protocol.h"
#include "ble.h"
#include "ota_auth.h"
#include "audio.h"
#include "main.h"

// #define __DEBUG

// ---------------------------------------------------------------------
// Pin map (ESP32-C3 Super Mini) - see README for rationale
// ---------------------------------------------------------------------
#define LED_DATA_PIN      4
#define STATUS_LED_PIN    8     // onboard blue LED on most Super Mini boards, active-LOW
// GPIO9 is the BOOT button, see ota_auth.h

Preferences prefs;
Adafruit_NeoPixel strip(LED_COUNT_DEFAULT, LED_DATA_PIN, NEO_GRB + NEO_KHZ800);

// Number of LEDs being driven. Only applyLedCount() changes it, always together with the strip
// buffer; the requested value lives in u16_ledCount.
static uint16_t ledCount = LED_COUNT_DEFAULT;

// BLE writes arrive on the NimBLE task, which can interrupt loop() at any point. Only loop() may
// touch `strip`, so the callbacks just leave a request here for applyStripRequests().
static volatile bool brightnessRequested = false;
static volatile bool clearRequested      = false;
static volatile bool blackoutRequested   = false;

// Animation positions that depend on the LED count; reset whenever it changes.
struct FxPositions {
    uint16_t cometHead  = 0;
    uint16_t wipeIndex  = 0;
    int16_t  dualA      = 0;
    int16_t  dualB      = -1;   // -1 = start from the last LED
    uint16_t meteorPos  = 0;
    uint16_t radarAngle = 0;
};
static FxPositions fx;

uint32_t    u32_frame           = 0;
uint32_t    u32_modeChange      = 0;
uint8_t     u8_wheelPos         = 0;
uint32_t    u32_uptime          = 0;
uint32_t    u32_Timer1          = 0;   // 1s uptime counter
uint32_t    u32_Timer2          = 0;   // status LED blink
uint32_t    u32_configTimer     = 0;   // debounced NVS save

bool        configDirty         = false;
#define     CONFIG_SAVE_DEBOUNCE_MS   1000

enum Mode : uint8_t {
    RAINBOW_CYCLE = 0,
    COMET,
    WAVES,
    COLOR_WIPE,
    FAST_SWEEP,
    DUAL_COMET,
    METEOR_RAIN,
    PULSE_TRAILS,
    RADAR,
    SPECTRUM_PHASE,
    COLOR_MIX_WAVES,
    STATIC1,
    STATIC2,
    CUSTOM_PIXELS,
    MODE_COUNT
};
Mode mode = RAINBOW_CYCLE;

void setup() {
    #ifdef __DEBUG
    Serial.begin(115200);
    Serial.println("\n=== ESP32-C3 Booting ===");
    #endif

    pinMode(STATUS_LED_PIN, OUTPUT);
    digitalWrite(STATUS_LED_PIN, HIGH); // off (active-low)

    // 🔥 เพิ่มบรรทัดนี้: ดึงขา Data ลง Ground ชั่วคราวตอนเริ่ม
    pinMode(LED_DATA_PIN, OUTPUT);
    digitalWrite(LED_DATA_PIN, LOW);
    delay(10); // รอให้สัญญาณนิ่ง

    loadConfig();

    if (u16_selectedMode > MODE_COUNT) {
        u16_selectedMode = MODE_COUNT - 1;
    }
    u16_activeMode = u16_selectedMode;

    ledCount = u16_ledCount;
    strip.updateLength(ledCount);
    strip.begin();
    strip.setBrightness(u16_brightness & 0xFF);
    strip.show();

    audioInit();
    bleSetup();

    randomSeed(esp_random());

    u32_modeChange  = millis();
    u32_Timer1      = millis();
    u32_Timer2      = millis();
    u32_uptime      = millis() / 1000;
}

static void applyLedCount(uint16_t count) {
    // Turn everything off at the old length first, or LEDs past a shorter count stay lit.
    strip.clear();
    strip.show();

    strip.updateLength(count);
    if (strip.numPixels() != count) {
        // Out of memory: go back to the count that worked.
        strip.updateLength(ledCount);
        u16_ledCount    = ledCount;
        configDirty     = true;
        u32_configTimer = millis();
        return;
    }
    ledCount = count;
    fx = FxPositions();
}

static void applyStripRequests() {
    if (blackoutRequested) {
        blackoutRequested = false;
        strip.clear();
        strip.show();
        mode = (Mode)MODE_COUNT;
    }
    if (brightnessRequested) {
        brightnessRequested = false;
        strip.setBrightness(u16_brightness & 0xFF);
    }
    if (clearRequested) {
        clearRequested = false;
        strip.clear();
    }
    uint16_t wanted = u16_ledCount;
    if (wanted != ledCount && ledCountValid(wanted)) applyLedCount(wanted);
}

void loop() {
    bleLoop();
    audioUpdate();
    applyStripRequests();
    display();

    if (millis() - u32_Timer1 >= 1000) {
        u32_Timer1 = millis();
        counter();
        // Serial.printf("Time %lu\n", u32_uptime);
    }

    uint32_t blinkInterval = bleIsConnected() ? 1000 : 250;
    if (otaAuthWaitingForButton()) blinkInterval = 60;     // a phone is asking for OTA permission
    if (millis() - u32_Timer2 > blinkInterval) {
        u32_Timer2 = millis();
        digitalWrite(STATUS_LED_PIN, !digitalRead(STATUS_LED_PIN));
    }

    if (configDirty && (millis() - u32_configTimer > CONFIG_SAVE_DEBOUNCE_MS)) {
        configDirty = false;
        saveConfig();
    }
}

// ---------------------------------------------------------------------
// Called from ble.cpp whenever a holding-register write lands.
// ---------------------------------------------------------------------
void onHoldingRegistersWritten(uint16_t start, uint16_t quantity) {
    uint16_t end = start + quantity;

    #ifdef __DEBUG
    Serial.printf("[BLE_WRITE] start=%d, qty=%d, end=%d\n", start, quantity, end);
    #endif

    // brightness register touched -> apply immediately
    if (start <= 6 && 6 < end) {
        brightnessRequested = true;
        #ifdef __DEBUG
        Serial.printf("[BLE_WRITE] Brightness updated: %d\n", u16_brightness & 0xFF);
        #endif
    }

    // selectedMode touched -> บังคับเปลี่ยนโหมดและเปิด Manual Mode ทันที
    if (start <= 1 && 1 < end) {
        #ifdef __DEBUG
        Serial.printf("[BLE_WRITE] selectedMode register touched. Current value: %d\n", u16_selectedMode);
        #endif

        if (u16_selectedMode <= CUSTOM_PIXELS) {
            mode = (Mode)u16_selectedMode;
            u16_activeMode = u16_selectedMode;
            clearRequested = true;

            // บังคับ set bit 0 (manualMode) เป็น 1
            u16_hold[0] |= 0x0001;

            #ifdef __DEBUG
            Serial.printf("[BLE_WRITE] Mode changed to: %d\n", u16_selectedMode);
            #endif
        }
    }

    configDirty     = true;
    u32_configTimer = millis();
}

void display(void) {
    if (get_otaUpdating()) return;

    uint32_t now = millis();

    if (u16_activeMode == STATIC1 || u16_activeMode == STATIC2) {
        mode = (Mode)u16_activeMode;
        u16_hold[0] |= 0x0001; // บังคับ bit 0 (manualMode) เป็น 1
    }
    else if (get_manualMode()) {
        mode = (Mode)u16_selectedMode;
    }
    else {
        if (now - u32_modeChange > (uint32_t)u16_modeDuration * 100) {
            u32_modeChange = now;
            nextMode();
        }
    }

    float speedMult = audioGetSpeedMultiplier((uint8_t)mode);
    if (speedMult < 0.1f) speedMult = 0.1f;
    uint32_t effectiveInterval = (uint32_t)((float)u16_frameInterval / speedMult);
    if (effectiveInterval < 1) effectiveInterval = 1;

    if (now - u32_frame > effectiveInterval) {
        u32_frame = now;
        u8_wheelPos += 2;
        bool flag = true;

        // #ifdef __DEBUG
        // Serial.printf("effectiveInterval: %lu, speedMult: %.2f\n", effectiveInterval,speedMult);
        // #endif

        switch (mode) {
            case RAINBOW_CYCLE:     fxRainbowCycle();               break;
            case COMET:             fxComet();                      break;
            case WAVES:             fxWaves();                      break;
            case COLOR_WIPE:        fxColorWipe();                  break;
            case FAST_SWEEP:        fxFastSweep();                  break;
            case DUAL_COMET:        fxDualComet();                  break;
            case METEOR_RAIN:       fxMeteorRain();                 break;
            case PULSE_TRAILS:      fxPulseTrails();                break;
            case RADAR:             fxRadar();                      break;
            case SPECTRUM_PHASE:    fxSpectrumPhase();              break;
            case COLOR_MIX_WAVES:   fxColorMixWaves();              break;
            case STATIC1:           fxStatic(0);                    break;
            case STATIC2:           fxStatic(1);                    break;
            case CUSTOM_PIXELS:     fxCustomPixels(speedMult);      break;
            default:                flag = false;                   break;
        }
        if (flag) {
            strip.show();
        }
    }
}

static uint32_t Wheel(uint8_t pos) {
    pos = 255 - pos;
    if (pos < 85) {
        return ((uint32_t)(255 - pos * 3) << 16) | (0u << 8) | (uint32_t)(pos * 3);
    } else if (pos < 170) {
        pos -= 85;
        return (0u << 16) | ((uint32_t)(pos * 3) << 8) | (uint32_t)(255 - pos * 3);
    } else {
        pos -= 170;
        return ((uint32_t)(pos * 3) << 16) | ((uint32_t)(255 - pos * 3) << 8) | 0u;
    }
}

void fxRainbowCycle() {
    for (uint16_t i = 0; i < ledCount; i++) {
        uint8_t p = (i * 256 / ledCount + u8_wheelPos) & 0xFF;
        strip.setPixelColor(i, Wheel(p));
    }
}

void fxComet() {
    uint16_t& head = fx.cometHead;
    static uint8_t hue = 0;
    for (uint16_t i = 0; i < ledCount; i++) {
        uint32_t c = strip.getPixelColor(i);
        uint8_t r = ((c >> 16) & 0xFF) * 180 / 255;
        uint8_t g = ((c >> 8) & 0xFF) * 180 / 255;
        uint8_t b = (c & 0xFF) * 180 / 255;
        strip.setPixelColor(i, r, g, b);
    }
    strip.setPixelColor(head, Wheel(hue));
    head = (head + 1) % ledCount;
    if (head == 0) hue += 8;
}

void fxWaves() {
    static uint16_t t = 0; t += 2;
    for (uint16_t i = 0; i < ledCount; i++) {
        float x = (float)i / ledCount;
        float w1 = sinf((x * 6.283f * 3.0f) + t * 0.020f);
        float w2 = sinf((x * 6.283f * 7.0f) - t * 0.017f);
        float w3 = sinf((x * 6.283f * 1.0f) + t * 0.011f);
        float mix = (w1 * 0.5f + w2 * 0.3f + w3 * 0.2f);
        uint8_t hue = (uint8_t)(u8_wheelPos + (mix + 1.0f) * 128.0f);
        uint32_t c = Wheel(hue);
        float crest = (mix + 1.0f) * 0.5f;
        uint8_t boost = (uint8_t)(crest * 70);
        uint8_t r = min<uint16_t>(((c >> 16) & 0xFF) + boost, 255);
        uint8_t g = min<uint16_t>(((c >> 8) & 0xFF) + boost, 255);
        uint8_t b = min<uint16_t>((c & 0xFF) + boost, 255);
        strip.setPixelColor(i, r, g, b);
    }
}

void fxColorWipe() {
    uint16_t& index = fx.wipeIndex;
    static uint8_t phase = 0;
    for (uint16_t i = 0; i <= index && i < ledCount; i++) {
        uint8_t p = (phase + i * 4) & 0xFF;
        strip.setPixelColor(i, Wheel(p));
    }
    if (++index >= ledCount) {
        index = 0;
        phase += 35;
        strip.clear();
    }
}

void fxFastSweep() {
    static uint8_t off = 0; off += 6;
    for (uint16_t i = 0; i < ledCount; i++) {
        strip.setPixelColor(i, Wheel(off + i));
    }
}

void fxDualComet() {
    int16_t& a = fx.dualA;
    int16_t& b = fx.dualB;
    if (b < 0) b = ledCount - 1;
    static uint8_t hue = 0;
    for (uint16_t i = 0; i < ledCount; i++) {
        uint32_t c = strip.getPixelColor(i);
        strip.setPixelColor(i, ((c>>16)&0xFF)*200/255, ((c>>8)&0xFF)*200/255, (c&0xFF)*200/255);
    }
    strip.setPixelColor(a, Wheel(hue));
    strip.setPixelColor(b, Wheel(hue + 128));
    a = (a + 1) % ledCount;
    b = (b - 1 + ledCount) % ledCount;
    if (a == 0) hue += 10;
}

void fxMeteorRain() {
    uint16_t& pos = fx.meteorPos;
    static uint8_t hue = 0;
    for (uint16_t i = 0; i < ledCount; i++) {
        uint32_t c = strip.getPixelColor(i);
        uint8_t r = ((c>>16)&0xFF); r = (r>12)? r-12:0;
        uint8_t g = ((c>>8)&0xFF);  g = (g>12)? g-12:0;
        uint8_t b = (c&0xFF);       b = (b>12)? b-12:0;
        strip.setPixelColor(i, r,g,b);
    }
    for (uint8_t t = 0; t < 10; t++) {
        int16_t idx = (int16_t)pos - t;
        if (idx >= 0) {
            uint8_t fade = 255 - t * 22;
            uint32_t c = Wheel(hue);
            uint8_t r = ((c>>16)&0xFF) * fade / 255;
            uint8_t g = ((c>>8)&0xFF) * fade / 255;
            uint8_t b = (c&0xFF) * fade / 255;
            strip.setPixelColor(idx, r,g,b);
        }
    }
    pos++;
    if (pos >= ledCount + 20) { pos = 0; hue += 25; }
}

void fxPulseTrails() {
    static uint16_t t = 0; t++;
    strip.clear();
    for (uint8_t k = 0; k < 4; k++) {
        uint16_t center = (t * (2 + k) + k * 150) % (ledCount + 200);
        for (int16_t x = -25; x <= 25; x++) {
            int16_t pos = (int16_t)center + x - 100;
            if (pos >= 0 && pos < (int16_t)ledCount) {
                int16_t d = abs(x);
                uint8_t amp = (d < 26) ? (uint8_t)((26 - d) * 10) : 0;
                uint8_t hue = u8_wheelPos + k * 40;
                uint32_t c = Wheel(hue);
                uint8_t r = ((c>>16)&0xFF) * amp / 255;
                uint8_t g = ((c>>8)&0xFF) * amp / 255;
                uint8_t b = (c&0xFF) * amp / 255;
                uint32_t old = strip.getPixelColor(pos);
                r = min<uint16_t>(r + ((old>>16)&0xFF), 255);
                g = min<uint16_t>(g + ((old>>8)&0xFF), 255);
                b = min<uint16_t>(b + (old&0xFF), 255);
                strip.setPixelColor(pos, r,g,b);
            }
        }
    }
}

void fxRadar() {
    uint16_t& angle = fx.radarAngle; angle = (angle + 4) % (ledCount * 4);
    for (uint16_t i = 0; i < ledCount; i++) {
        uint32_t c = strip.getPixelColor(i);
        strip.setPixelColor(i, ((c>>16)&0xFF)*220/255, ((c>>8)&0xFF)*220/255, (c&0xFF)*220/255);
    }
    uint16_t pos = (angle / 4) % ledCount;
    strip.setPixelColor(pos, Wheel(u8_wheelPos + angle / 8));
}

void fxSpectrumPhase() {
    static uint16_t t = 0; t++;
    for (uint16_t i = 0; i < ledCount; i++) {
        uint8_t hue = u8_wheelPos + i * 3;
        float ph = sinf((t * 0.03f) + i * 0.02f) * 0.5f + 0.5f;
        uint32_t c = Wheel(hue);
        uint8_t r = ((c>>16)&0xFF) * ph;
        uint8_t g = ((c>>8)&0xFF) * ph;
        uint8_t b = (c&0xFF) * ph;
        strip.setPixelColor(i, r,g,b);
    }
}

void fxColorMixWaves() {
    static uint16_t t = 0; t += 2;
    for (uint16_t i = 0; i < ledCount; i++) {
        float x = (float)i / ledCount;
        float a = sinf(x * 6.283f * 5.0f + t * 0.018f);
        float b = sinf(x * 6.283f * 2.0f - t * 0.013f);
        float m = (a + b) * 0.5f;
        uint8_t hue = u8_wheelPos + (uint8_t)((m + 1.0f) * 120.0f);
        uint32_t c = Wheel(hue);
        float bright = (sinf(t * 0.01f + x * 6.283f) * 0.5f + 0.5f) * 0.6f + 0.4f;
        uint8_t r = ((c>>16)&0xFF) * bright;
        uint8_t g = ((c>>8)&0xFF) * bright;
        uint8_t bcol = (c&0xFF) * bright;
        strip.setPixelColor(i, r,g,bcol);
    }
}

void fxStatic(uint8_t staticIndex) {
    uint8_t r = 0, g = 0, b = 0;

    if (staticIndex == 0) {
        r = u16_colorHigh & 0xFF;
        g = (u16_colorLow >> 8) & 0xFF;
        b = u16_colorLow & 0xFF;
        // #ifdef __DEBUG
        // Serial.printf("[STATIC1] R=%3d, G=%3d, B=%3d | Reg4=0x%04X, Reg5=0x%04X\n",
        //               r, g, b, u16_colorHigh, u16_colorLow);
        // #endif
    } else {
        r = u16_colorHigh2 & 0xFF;
        g = (u16_colorLow2 >> 8) & 0xFF;
        b = u16_colorLow2 & 0xFF;
        // #ifdef __DEBUG
        // Serial.printf("[STATIC2] R=%3d, G=%3d, B=%3d | Reg7=0x%04X, Reg8=0x%04X\n",
        //               r, g, b, u16_colorHigh2, u16_colorLow2);
        // #endif
    }

    for (uint16_t i = 0; i < strip.numPixels(); i++) {
        strip.setPixelColor(i, strip.Color(r, g, b));
    }
}

void nextMode() {
    uint8_t _mode = u16_activeMode & 0xFF;
    mode = (Mode)((_mode + 1) % MODE_COUNT);
    u16_activeMode = mode;
    strip.clear();
}

// ---------------------------------------------------------------------
// NVS config persistence - raw uint16 register blob, as agreed
// ---------------------------------------------------------------------
void loadConfig() {
    setHoldDefaults(u16_hold, HOLD_REG_SIZE);

    prefs.begin("ledcfg", false);

    // พยายามโหลดข้อมูลทั้งหมด
    size_t got = prefs.getBytes("hold", u16_hold, sizeof(u16_hold));

    #ifdef __DEBUG
    Serial.printf("loadConfig: Got %u bytes out of %u expected.\n", got, sizeof(u16_hold));
    #endif

    prefs.end();

    // blob เก่าที่สั้นกว่า หรือไม่มีจำนวน LED จะได้ค่า Default เฉพาะส่วนที่ขาด
    finishHoldLoad(u16_hold, HOLD_REG_SIZE, got);
}

void saveConfig() {
    prefs.begin("ledcfg", false);
    prefs.putBytes("hold", u16_hold, sizeof(u16_hold));
    prefs.end();
    #ifdef __DEBUG
    Serial.println("Config saved to NVS");
    #endif
}

void counter() {
    u32_uptime += 1;
    u16_uptimeHigh = (u32_uptime >> 16) & 0xFFFF;
    u16_uptimeLow  = u32_uptime & 0xFFFF;
}

// ฟังก์ชันแปลงค่า Float แบบง่ายๆ
float mapFloat(float x, float in_min, float in_max, float out_min, float out_max) {
    return (x - in_min) * (out_max - out_min) / (in_max - in_min) + out_min;
}


void fxCustomPixels(float mult) {
    // 1. วาดสีตาม Register ปกติ (คงเดิม)
    for (uint16_t i = 0; i < ledCount; i++) {
        uint16_t regR  = u16_hold[REG_CUSTOM_PIXELS + (i * 2)];
        uint16_t regGB = u16_hold[REG_CUSTOM_PIXELS + (i * 2) + 1];
        uint8_t r = regR & 0xFF;
        uint8_t g = (regGB >> 8) & 0xFF;
        uint8_t b = regGB & 0xFF;
        strip.setPixelColor(i, strip.Color(r, g, b));
    }

    // 2. จัดการความสว่างจากเสียง
    if (get_audioEnable()) {
        uint8_t minB = map(u16_audioBrightMin, 0, 100, 0, 255);
        uint8_t maxB = map(u16_audioBrightMax, 0, 100, 0, 255);
        if (minB > maxB) { uint8_t t = minB; minB = maxB; maxB = t; }

        float noiseFloor = (float)u16_audioNoiseFloor;
        float currentLevel = (float)u16_audioLevelRaw;

        float ratio = 0.0;
        if (currentLevel > noiseFloor) {
            float range = 3000.0 - noiseFloor;
            if (range < 1.0) range = 1.0;
            ratio = (currentLevel - noiseFloor) / range;
            if (ratio > 1.0) ratio = 1.0;
        }

        // 🔥 แก้ไขตรงนี้: ใช้ Exponential Curve (ยกกำลัง 2 หรือ 3)
        // สูตร: y = x^exp
        // exp = 2.0 จะทำให้กราฟโค้งขึ้นอย่างรวดเร็ว
        // exp = 3.0 จะยิ่งรุนแรงกว่า (เหมาะสำหรับเพลงจังหวะหนักๆ)
        float exponent = 2.5;
        float perceptualRatio = powf(ratio, exponent);

        // Map ไปยังช่วงความสว่าง
        float targetBrightness = minB + (perceptualRatio * (maxB - minB));

        // Smoothing (ปรับให้เร็วขึ้นหน่อยเพราะเรายกกำลังแล้ว ค่าจะกระโดดแรง)
        static float smoothBrightness = minB;
        smoothBrightness = smoothBrightness + (targetBrightness - smoothBrightness) * 0.8;

        strip.setBrightness((uint8_t)constrain(smoothBrightness, minB, maxB));

        // // Debug เพื่อดูความแตกต่าง
        // static uint32_t lastDebugTime = 0;
        // if (millis() - lastDebugTime > 500) {
        //     lastDebugTime = millis();
        //     Serial.printf("[AUDIO_BRIGHT] Ratio: %.2f -> Exp(%.1f): %.2f -> Bright: %d\n",
        //                   ratio, exponent, perceptualRatio, (int)smoothBrightness);
        // }

    } else {
        strip.setBrightness(u16_brightness & 0xFF);
    }
}

// ---------------------------------------------------------------------
// Helper: Stop all activities for safe OTA
// ---------------------------------------------------------------------
void stopAllAnimations(void) {
    #ifdef __DEBUG
    Serial.println("[OTA] Stopping all animations and audio processing...");
    #endif

    // 1. ดับไฟทั้งหมดทันทีเพื่อลดการใช้กระแสและป้องกันสัญญาณรบกวนบนสาย Data
    //    และตั้ง mode เป็น MODE_COUNT (ซึ่งไม่มีใน switch case) - ทำใน loop() เพราะถูกเรียกจาก BLE task
    blackoutRequested = true;

    // 2. ถ้ามีตัวแปรควบคุม Audio ให้ปิดชั่วคราว (ถ้ามี)
    set_audioEnable(false);
}