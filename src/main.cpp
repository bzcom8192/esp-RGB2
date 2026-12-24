#include "Arduino.h"
#include "Preferences.h"
#include "Adafruit_NeoPixel.h"
#include "credentials.h"
#include "version.h"
#include "variable.h"
#include "led_config.h"
#include "fx_math.h"
#include "christmas.h"
#include "protocol.h"
#include "ble.h"
#include "ota_ble.h"
#include "audio.h"
#include "main.h"
#include <esp_ota_ops.h>

// #define __DEBUG

// ---------------------------------------------------------------------
// Pin map (ESP32-C3 Super Mini) - see README for rationale
// ---------------------------------------------------------------------
#define LED_DATA_PIN      4
#define STATUS_LED_PIN    8     // onboard blue LED on most Super Mini boards, active-LOW

Preferences prefs;
Adafruit_NeoPixel strip(LED_COUNT_DEFAULT, LED_DATA_PIN, NEO_GRB + NEO_KHZ800);

static void fxChristmas(Rgb (*colorOf)(uint16_t led, uint32_t frame), bool keepLit = false);

// Number of LEDs being driven. Only applyLedCount() changes it, always together with the strip
// buffer; the requested value lives in u16_ledCount.
static uint16_t ledCount = LED_COUNT_DEFAULT;

// BLE writes arrive on the NimBLE task, which can interrupt loop() at any point. The callbacks only
// write u16_hold and leave a request here; the strip, the running mode and u16_input belong to
// loop(). In return loop() never does a read-modify-write on u16_hold.
static volatile bool brightnessRequested = false;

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
static volatile uint32_t u32_configTimer = 0;   // debounced NVS save

static volatile bool configDirty = false;
static volatile uint32_t u32_dirtySince = 0;    // the oldest change that is not saved yet
static uint8_t configSaveFailures = 0;
#define     CONFIG_SAVE_DEBOUNCE_MS   1000
#define     CONFIG_MAX_UNSAVED_MS     10000     // save by then even if changes keep coming
#define     CONFIG_RETRY_MS           10000
#define     CONFIG_SAVE_ATTEMPTS      5

Mode mode = RAINBOW_CYCLE;      // the running one; mirrored in u16_activeMode for clients

// The strip keeps its picture, so an unchanged frame is only sent once per interval, in case a
// glitch on the data line or a power dip damaged it.
#define     SHOW_REFRESH_MS           250
static uint32_t shownHash  = 0;
static uint32_t shownMs    = 0;
static bool     shownValid = false;

static uint8_t brightnessSetting() {
    return min<uint16_t>(u16_brightness, 255);
}

static void applyBrightness() {
    strip.setBrightness(brightnessSetting());
}

// Runs on both tasks.
static void markConfigDirty() {
    uint32_t now = millis();
    if (!configDirty) u32_dirtySince = now;
    u32_configTimer = now;
    configDirty     = true;
}

// After a firmware update the bootloader starts the new image on trial: if the board resets before
// the image is confirmed, the previous firmware comes back. The Arduino core would confirm it even
// before setup(); this makes it leave that to confirmFirmware().
extern "C" bool verifyRollbackLater() { return true; }

#define     FIRMWARE_TRIAL_MS         30000
static bool firmwareConfirmed = false;

// Must not run once a new update has been activated: the call below would confirm that one.
static void confirmFirmware() {
    if (firmwareConfirmed) return;
    firmwareConfirmed = true;
    esp_ota_img_states_t state;
    // An image flashed over USB is not on trial and needs nothing.
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
    }
}

static void switchMode(Mode next) {
    mode = next;
    u16_activeMode = next;
    applyBrightness();      // Custom Pixels may have left an audio-dependent level behind
    strip.clear();
}

// Sends the frame unless the strip already shows exactly this.
static void showIfChanged(uint32_t now) {
    uint32_t hash = pictureHash(strip.getPixels(), strip.numPixels() * 3u);    // from malloc(), so aligned
    if (shownValid && hash == shownHash && now - shownMs < SHOW_REFRESH_MS) return;
    shownHash  = hash;
    shownMs    = now;
    shownValid = true;
    strip.show();
}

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

    // A saved static colour stays put instead of auto-cycling away
    if (u16_selectedMode == STATIC1 || u16_selectedMode == STATIC2) set_manualMode(true);
    mode = (Mode)u16_selectedMode;
    u16_activeMode = mode;
    u16_modeCount  = MODE_COUNT;

    ledCount = u16_ledCount;
    strip.updateLength(ledCount);
    strip.begin();
    applyBrightness();
    strip.show();

    audioInit();
    bleSetup();

    randomSeed(esp_random());

    u32_modeChange  = millis();
    u32_Timer1      = millis();
    u32_Timer2      = millis();
    u32_uptime      = millis() / 1000;
}

#define     STRIP_RETRY_MS            1000

static void applyLedCount(uint16_t count) {
    // Turn everything off at the old length first, or LEDs past a shorter count stay lit.
    strip.clear();
    strip.show();
    shownValid = false;

    strip.updateLength(count);
    if (strip.numPixels() != count) {
        // Out of memory: go back to the count that worked.
        strip.updateLength(ledCount);
        u16_ledCount = ledCount;
        markConfigDirty();
        return;
    }
    ledCount = count;
    fx = FxPositions();
}

static void applyStripRequests() {
    if (brightnessRequested) {
        brightnessRequested = false;
        applyBrightness();
    }
    uint16_t wanted = u16_ledCount;
    if (wanted != ledCount && ledCountValid(wanted)) {
        applyLedCount(wanted);
    } else if (strip.numPixels() != ledCount) {
        // There was not even memory for the old count: without a buffer the strip stays dark.
        static uint32_t lastTry = 0;
        if (millis() - lastTry < STRIP_RETRY_MS) return;
        lastTry = millis();
        strip.updateLength(ledCount);
        shownValid = false;
    }
}

// Animations stop during a firmware update: they compete with flash writes and the BLE task. They
// also stay off between the end of an update and the restart.
static bool pausedForOta() {
    bool busy = otaBusy() || bleRestartPending();
    if (busy != get_otaUpdating()) {
        set_otaUpdating(busy);
        if (busy) {
            strip.clear();
            strip.show();
            shownValid = false;
        }
    }
    return busy;
}

static void saveConfigIfDue() {
    if (!configDirty) return;
    uint32_t changed = u32_configTimer;     // before millis(): the BLE task may move them meanwhile
    uint32_t oldest  = u32_dirtySince;
    uint32_t wait = configSaveFailures ? CONFIG_RETRY_MS : CONFIG_SAVE_DEBOUNCE_MS;
    uint32_t now = millis();
    if (now - changed <= wait && now - oldest <= CONFIG_MAX_UNSAVED_MS) return;

    configDirty = false;                    // before saving, so a write during the save counts
    if (saveConfig()) {
        configSaveFailures = 0;
    } else if (++configSaveFailures < CONFIG_SAVE_ATTEMPTS) {
        configDirty = false;                // restarts the waiting time
        markConfigDirty();
    } else {
        configSaveFailures = 0;             // give up until the next change
    }
}

void loop() {
    if (bleRestartDue()) {
        confirmFirmware();                  // or a restart soon after an update would undo it
        if (configDirty) saveConfig();      // a setting changed within the last second
        ESP.restart();
    }
    bleLoop();
    // The next update overwrites the previous firmware, so there is nothing to go back to then.
    if (otaBusy() || (millis() >= FIRMWARE_TRIAL_MS && bleIsUp())) confirmFirmware();
    if (!pausedForOta()) {
        audioUpdate();
        applyStripRequests();
        display();
    }

    if (millis() - u32_Timer1 >= 1000) {
        u32_Timer1 = millis();
        counter();
        // Serial.printf("Time %lu\n", u32_uptime);
    }

    uint32_t blinkInterval = bleIsConnected() ? 1000 : 250;
    if (millis() - u32_Timer2 > blinkInterval) {
        u32_Timer2 = millis();
        digitalWrite(STATUS_LED_PIN, !digitalRead(STATUS_LED_PIN));
    }

    saveConfigIfDue();
}

// ---------------------------------------------------------------------
// Called from ble.cpp (BLE task) whenever a holding-register write lands.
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

    // เลือกโหมดแล้วบังคับเปิด Manual Mode (bit 0) ทันที ส่วนการเปลี่ยนโหมดจริงทำใน display()
    if (start <= REG_SELECTED_MODE && REG_SELECTED_MODE < end) {
        set_manualMode(true);
    }

    markConfigDirty();
}

void display(void) {
    uint32_t now = millis();

    if (get_manualMode()) {
        Mode selected = (Mode)u16_selectedMode;     // always < MODE_COUNT, see acceptHoldWrite()
        if (selected != mode) {
            switchMode(selected);
            u32_modeChange = now;
        }
    }
    else if (now - u32_modeChange > (uint32_t)u16_modeDuration * 100) {
        u32_modeChange = now;
        switchMode(nextAnimation(mode));
    }

    float speedMult = audioGetSpeedMultiplier((uint8_t)mode);
    if (speedMult < 0.1f) speedMult = 0.1f;
    uint32_t effectiveInterval = (uint32_t)((float)u16_frameInterval / speedMult);
    if (effectiveInterval < 1) effectiveInterval = 1;

    if (now - u32_frame > effectiveInterval) {
        u32_frame = now;
        u8_wheelPos += 2;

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
            case CUSTOM_PIXELS:     fxCustomPixels();               break;
            case CHRISTMAS_GOLD:    fxChristmas(xmasGold, true);    break;
            case CHRISTMAS_VINTAGE: fxChristmas(xmasVintage);       break;
            case CHRISTMAS_CANDY:   fxChristmas(xmasCandy);         break;
            case MODE_COUNT:                                        return;
        }
        showIfChanged(now);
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
    static uint32_t t1 = 0, t2 = 0, t3 = 0;
    t1 += radians32(0.040); t2 += radians32(0.034); t3 += radians32(0.022);
    const uint32_t turn = 0xFFFFFFFFu / ledCount;       // one full wave over the whole strip
    uint32_t a1 = t1, a2 = 0u - t2, a3 = t3;
    for (uint16_t i = 0; i < ledCount; i++) {
        // 0.5, 0.3 and 0.2 of the three waves, shifted to 0..65535
        uint32_t mix = ((sin32(a1) * 128 + sin32(a2) * 77 + sin32(a3) * 51) >> 8) + 32768;
        uint32_t c = Wheel(u8_wheelPos + (mix >> 8));
        uint8_t boost = (mix * 70) >> 16;
        uint8_t r = min<uint16_t>(((c >> 16) & 0xFF) + boost, 255);
        uint8_t g = min<uint16_t>(((c >> 8) & 0xFF) + boost, 255);
        uint8_t b = min<uint16_t>((c & 0xFF) + boost, 255);
        strip.setPixelColor(i, r, g, b);
        a1 += turn * 3; a2 += turn * 7; a3 += turn;
    }
}

void fxColorWipe() {
    uint16_t& index = fx.wipeIndex;
    static uint8_t phase = 0;
    if (index == 0) strip.clear();      // here, so that the completely filled strip is shown too
    for (uint16_t i = 0; i <= index && i < ledCount; i++) {
        uint8_t p = (phase + i * 4) & 0xFF;
        strip.setPixelColor(i, Wheel(p));
    }
    if (++index >= ledCount) {
        index = 0;
        phase += 35;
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
    static uint32_t t = 0;
    t += radians32(0.03);
    uint32_t angle = t;
    for (uint16_t i = 0; i < ledCount; i++) {
        uint32_t c = Wheel(u8_wheelPos + i * 3);
        uint32_t ph = sin32(angle) + 32768;     // 0..65535
        uint8_t r = (((c >> 16) & 0xFF) * ph) >> 16;
        uint8_t g = (((c >> 8) & 0xFF) * ph) >> 16;
        uint8_t b = ((c & 0xFF) * ph) >> 16;
        strip.setPixelColor(i, r, g, b);
        angle += radians32(0.02);
    }
}

void fxColorMixWaves() {
    static uint32_t t1 = 0, t2 = 0, t3 = 0;
    t1 += radians32(0.036); t2 += radians32(0.026); t3 += radians32(0.020);
    const uint32_t turn = 0xFFFFFFFFu / ledCount;
    uint32_t a1 = t1, a2 = 0u - t2, a3 = t3;
    for (uint16_t i = 0; i < ledCount; i++) {
        uint32_t m = ((sin32(a1) + sin32(a2)) >> 1) + 32768;        // 0..65535
        uint32_t c = Wheel(u8_wheelPos + ((m * 240) >> 16));
        uint32_t bright = 26214 + (((sin32(a3) + 32768) * 39321u) >> 16);   // 0.4..1.0
        uint8_t r = (((c >> 16) & 0xFF) * bright) >> 16;
        uint8_t g = (((c >> 8) & 0xFF) * bright) >> 16;
        uint8_t b = ((c & 0xFF) * bright) >> 16;
        strip.setPixelColor(i, r, g, b);
        a1 += turn * 5; a2 += turn * 2; a3 += turn;
    }
}

// The three modes differ only in the colour function, see christmas.h
static void fxChristmas(Rgb (*colorOf)(uint16_t led, uint32_t frame), bool keepLit) {
    static uint32_t frame = 0;
    frame++;
    const uint32_t scale = strip.getBrightness() + 1u;
    for (uint16_t i = 0; i < ledCount; i++) {
        Rgb c = colorOf(i, frame);
        if (keepLit) c = xmasKeepLit(c, scale);
        strip.setPixelColor(i, c.r, c.g, c.b);
    }
}

void fxStatic(uint8_t staticIndex) {
    uint8_t r = 0, g = 0, b = 0;

    if (staticIndex == 0) {
        r = u16_colorHigh & 0xFF;
        g = (u16_colorLow >> 8) & 0xFF;
        b = u16_colorLow & 0xFF;
    } else {
        r = u16_colorHigh2 & 0xFF;
        g = (u16_colorLow2 >> 8) & 0xFF;
        b = u16_colorLow2 & 0xFF;
    }

    for (uint16_t i = 0; i < strip.numPixels(); i++) {
        strip.setPixelColor(i, strip.Color(r, g, b));
    }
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

bool saveConfig() {
    // NVS reads the data twice, for the checksum and for writing. A BLE write in between would make
    // the saved settings unreadable, so it gets a copy that nothing else touches.
    static uint16_t snapshot[HOLD_REG_SIZE];
    memcpy(snapshot, u16_hold, sizeof(snapshot));

    bool ok = prefs.begin("ledcfg", false);
    if (ok) {
        ok = prefs.putBytes("hold", snapshot, sizeof(snapshot)) == sizeof(snapshot);
        prefs.end();
    }
    #ifdef __DEBUG
    Serial.println(ok ? "Config saved to NVS" : "Config save FAILED");
    #endif
    return ok;
}

void counter() {
    u32_uptime += 1;
    u16_uptimeHigh = (u32_uptime >> 16) & 0xFFFF;
    u16_uptimeLow  = u32_uptime & 0xFFFF;
}

void fxCustomPixels() {
    // 1. จัดการความสว่างจากเสียง (ก่อนวาด เพื่อไม่ให้สีถูกย่อขยายซ้ำจนเพี้ยน)
    if (get_audioEnable() && audioMaskCovers(u16_audioModeMask, CUSTOM_PIXELS)) {
        uint8_t minB = min<uint16_t>(u16_audioBrightMin, 100) * 255 / 100;
        uint8_t maxB = min<uint16_t>(u16_audioBrightMax, 100) * 255 / 100;
        if (minB > maxB) { uint8_t t = minB; minB = maxB; maxB = t; }
        // The brightness setting is the upper limit, also for the power supply's sake
        minB = min(minB, brightnessSetting());
        maxB = min(maxB, brightnessSetting());

        float noiseFloor = (float)u16_audioNoiseFloor;
        float currentLevel = (float)u16_audioLevelRaw;

        float ratio = 0.0f;
        if (currentLevel > noiseFloor) {
            float range = 3000.0f - noiseFloor;
            if (range < 1.0f) range = 1.0f;
            ratio = (currentLevel - noiseFloor) / range;
            if (ratio > 1.0f) ratio = 1.0f;
        }

        // Exponential Curve: ratio^2.5 ทำให้ความสว่างพุ่งขึ้นเฉพาะตอนเสียงดัง
        float perceptualRatio = ratio * ratio * sqrtf(ratio);

        // Map ไปยังช่วงความสว่าง
        float targetBrightness = minB + (perceptualRatio * (maxB - minB));

        // Smoothing (ปรับให้เร็วขึ้นหน่อยเพราะเรายกกำลังแล้ว ค่าจะกระโดดแรง)
        static float smoothBrightness = 0.0f;
        smoothBrightness += (targetBrightness - smoothBrightness) * 0.8f;

        strip.setBrightness((uint8_t)constrain(smoothBrightness, minB, maxB));
    } else {
        applyBrightness();
    }

    // 2. วาดสีตาม Register
    for (uint16_t i = 0; i < ledCount; i++) {
        uint16_t regR  = u16_hold[REG_CUSTOM_PIXELS + (i * 2)];
        uint16_t regGB = u16_hold[REG_CUSTOM_PIXELS + (i * 2) + 1];
        strip.setPixelColor(i, regR & 0xFF, regGB >> 8, regGB & 0xFF);
    }
}
