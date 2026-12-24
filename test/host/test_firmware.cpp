// Runs the real firmware sources on a PC against the stubs in stubs/. See run.sh.
#include "Arduino.h"
#include "../../src/variable.cpp"
#include "../../src/protocol.cpp"
#include "../../src/ota_ble.cpp"
#include "../../src/ble.cpp"
#include "../../src/audio.cpp"
#include "../../src/main.cpp"

uint32_t fakeMillis = 1;
FakeEsp ESP;
FakeSerial Serial;
FakeUpdate Update;
std::vector<uint8_t> fakeNvs;
uint32_t wire[400];
int failAllocations = 0;
NimBLEServer fakeServer;
NimBLEAdvertising fakeAdvertising;
bool failAdvertising = false;
bool failNvs = false;
void (*duringNvsWrite)() = nullptr;
esp_ota_img_states_t fakeImageState = ESP_OTA_IMG_PENDING_VERIFY;
int imageConfirmations = 0;
int nvsWrites = 0, showCount = 0, fakeAdc = 0;

static int checks = 0, failures = 0;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static std::string request(std::vector<uint8_t> f) {
    uint16_t crc = calculateModbusCRC16(f.data(), f.size());
    f.push_back(crc >> 8);
    f.push_back(crc & 0xFF);
    f.insert(f.begin(), (uint8_t)f.size());
    pCharNotify->sent.clear();
    pCharWrite->value.assign((const char*)f.data(), f.size());
    pCharWrite->callbacks->onWrite(pCharWrite);
    std::string all;
    for (auto& s : pCharNotify->sent) all += s;
    return all;
}
static int word(const std::string& s, size_t i) {
    return s.size() < i + 2 ? -1 : ((uint8_t)s[i] << 8 | (uint8_t)s[i + 1]);
}
static int writeReg(uint16_t a, uint16_t v) {
    return word(request({1, WRITE_SINGLE_REG, (uint8_t)(a >> 8), (uint8_t)a, (uint8_t)(v >> 8), (uint8_t)v}), 5);
}
static int readReg(uint16_t a) {
    return word(request({1, READ_HOLD_REG, (uint8_t)(a >> 8), (uint8_t)a, 0, 1}), 7);
}
static void runFrames(int n) { while (n--) { fakeMillis += 40; loop(); } }
static int litFrom(int first) { int n = 0; for (int i = first; i < 400; i++) n += wire[i] != 0; return n; }

static void connectClient() {
    ble_gap_conn_desc desc = {1};
    fakeAdvertising.active = false;
    fakeServer.connections = 1;
    fakeServer.callbacks->onConnect(&fakeServer, &desc);
}
static void dropClient() {
    fakeServer.connections = 0;
    fakeServer.callbacks->onDisconnect(&fakeServer);
}

static void testLoadAndMigration() {
    fakeNvs.clear();
    loadConfig();
    CHECK(u16_ledCount == 120 && u16_brightness == 128 && u16_frameInterval == 30);
    CHECK(u16_hold[631] == 0xFFFF && u16_hold[632] == 0);

    // The blob today's firmware writes: 1024 registers, 18 never used
    uint16_t old[HOLD_REG_SIZE] = {0};
    old[1] = 5; old[2] = 77; old[6] = 200; old[17] = 60; old[32] = 0x12;
    fakeNvs.assign((uint8_t*)old, (uint8_t*)old + sizeof(old));
    loadConfig();
    CHECK(u16_ledCount == 120);
    CHECK(u16_selectedMode == 5 && u16_frameInterval == 77 && u16_brightness == 200);
    CHECK(u16_audioBrightMax == 60 && u16_hold[32] == 0x12);

    // The 16-register blob described in the old README
    fakeNvs.assign((uint8_t*)old, (uint8_t*)old + 32);
    loadConfig();
    CHECK(u16_ledCount == 120 && u16_frameInterval == 77 && u16_brightness == 200);
    CHECK(u16_audioBrightMax == 100 && u16_hold[33] == 0xFFFF);

    // Corrupt counts in flash
    for (uint16_t bad : {301, 65535}) {
        old[18] = bad;
        fakeNvs.assign((uint8_t*)old, (uint8_t*)old + sizeof(old));
        loadConfig();
        CHECK(u16_ledCount == 120);
    }
    // Too short to be a config
    fakeNvs.assign(10, 0xAA);
    loadConfig();
    CHECK(u16_ledCount == 120 && u16_brightness == 128 && u16_selectedMode == 0);

    // Every mode number 0.1.1 could save still means the same; brightness 0 stays 0
    const Mode oldModes[14] = {RAINBOW_CYCLE, COMET, WAVES, COLOR_WIPE, FAST_SWEEP, DUAL_COMET, METEOR_RAIN,
                               PULSE_TRAILS, RADAR, SPECTRUM_PHASE, COLOR_MIX_WAVES, STATIC1, STATIC2, CUSTOM_PIXELS};
    old[18] = 200;
    old[6] = 0;
    for (int m = 0; m < 14; m++) {
        CHECK(oldModes[m] == m);
        old[1] = m;
        fakeNvs.assign((uint8_t*)old, (uint8_t*)old + sizeof(old));
        loadConfig();
        CHECK(u16_selectedMode == m && u16_ledCount == 200 && u16_brightness == 0);
    }
    for (uint16_t bad : {(uint16_t)MODE_COUNT, (uint16_t)65535}) {
        old[1] = bad;
        fakeNvs.assign((uint8_t*)old, (uint8_t*)old + sizeof(old));
        loadConfig();
        CHECK(u16_selectedMode == CUSTOM_PIXELS);
    }
}

static void testLedCountOverBle() {
    CHECK(writeReg(18, 300) == 300);
    CHECK(strip.numPixels() == 120);            // the BLE task must not touch the strip
    runFrames(1);
    CHECK(strip.numPixels() == 300 && readReg(18) == 300);

    for (uint16_t bad : {0, 301, 32768, 65535}) CHECK(writeReg(18, bad) == 300);
    request({1, WRITE_MULTI_REG, 0, 17, 0, 2, 4, 0, 90, 0, 0});     // 17 is fine, 18 = 0 is not
    CHECK(u16_audioBrightMax == 90 && u16_ledCount == 300);
    writeReg(18, 1);
    request({1, WRITE_BIT_MASK, 0, 18, 0, 0});
    CHECK(u16_ledCount == 1);
    request({1, TOGGLE_BIT, 0, 18, 0, 0});
    CHECK(u16_ledCount == 1);
    writeReg(18, 300);
    runFrames(1);

    // Shrinking leaves nothing lit past the new end
    writeReg(4, 0xFF); writeReg(1, STATIC1);
    runFrames(3);
    CHECK(litFrom(0) == 300);
    writeReg(18, 60);
    runFrames(3);
    CHECK(litFrom(0) == 60 && litFrom(60) == 0);

    // Saved, and used after a reset
    fakeMillis += 2000; loop();
    memset(u16_hold, 0, sizeof(u16_hold));
    loadConfig();
    CHECK(u16_ledCount == 60 && u16_selectedMode == STATIC1);

    failAllocations = 1;
    writeReg(18, 200);
    runFrames(2);
    CHECK(u16_ledCount == 60 && ledCount == 60 && strip.numPixels() == 60);
}

// AddressSanitizer and UBSan watch these runs.
static void testEveryModeAtEveryCount() {
    for (int m = 0; m < MODE_COUNT; m++) {
        for (int n : {300, 1, 2, 299, 3, 120, 7, 300, 60}) {
            writeReg(1, m);
            writeReg(18, n);
            runFrames(n + 30);
            CHECK(ledCount == n && strip.numPixels() == n);
            CHECK(litFrom(n) == 0);
            CHECK(fx.cometHead < n && fx.wipeIndex < n && fx.dualA < n && fx.dualB < n);
            CHECK(fx.meteorPos < n + 20 && fx.radarAngle < n * 4);
        }
    }
}

static void testCustomModeFromStatic() {
    writeReg(1, STATIC1);
    runFrames(2);
    writeReg(1, CUSTOM_PIXELS);
    runFrames(2);
    CHECK(mode == CUSTOM_PIXELS && u16_activeMode == CUSTOM_PIXELS);
}

static void testReconnect() {
    ble_gap_conn_desc desc = {1};
    fakeServer.callbacks->onMTUChange(247, &desc);
    dropClient();
    CHECK(!bleIsConnected() && fakeAdvertising.active && currentMtu == 23);

    connectClient();
    pCharWrite->value = std::string("\x08\x01\x06", 3);     // link lost in the middle of a frame
    pCharWrite->callbacks->onWrite(pCharWrite);
    failAdvertising = true;
    dropClient();
    CHECK(!fakeAdvertising.active);
    failAdvertising = false;
    runFrames(30);
    CHECK(fakeAdvertising.active);                          // restarted from loop()
    connectClient();
    runFrames(60);
    CHECK(!fakeAdvertising.active);                         // but not while connected
    CHECK(readReg(18) == u16_ledCount);
}

static int level(uint32_t c) { return (c >> 16) + ((c >> 8) & 0xFF) + (c & 0xFF); }
static bool rgbIs(Rgb c, int r, int g, int b) { return c.r == r && c.g == g && c.b == b; }

static void testChristmasColours() {
    CHECK(CHRISTMAS_GOLD == 14 && CHRISTMAS_VINTAGE == 15 && CHRISTMAS_CANDY == 16);

    int goldFlares = 0, whiteFlares = 0, dimmest = 999, dimBulbs = 0, brightBulbs = 0, biggestStep = 0;
    const int frames = 2000;
    for (int i = 0; i < 200; i++) {
        Rgb prevG = xmasGold(i, 0), prevV = xmasVintage(i, 0);
        for (int f = 1; f < frames; f++) {
            Rgb g = xmasGold(i, f), v = xmasVintage(i, f);
            CHECK(g.r >= g.g && g.g >= g.b);            // always a warm tone
            dimmest = std::min<int>(dimmest, g.r);
            if (g.r > 200) (g.b > 60 ? whiteFlares : goldFlares)++;
            int peak = std::max({v.r, v.g, v.b});
            dimBulbs += peak < 60;
            brightBulbs += peak > 150;
            biggestStep = std::max({biggestStep, abs(g.r - prevG.r), abs(v.r - prevV.r), abs(v.b - prevV.b)});
            prevG = g; prevV = v;
        }
    }
    const int samples = 200 * frames;
    CHECK(dimmest >= 20);                               // the base glow never goes out
    CHECK(goldFlares > samples / 200 && whiteFlares > samples / 200);
    CHECK(goldFlares + whiteFlares < samples / 10);     // sparkles are the exception
    CHECK(dimBulbs > samples / 50 && brightBulbs > samples / 2);
    CHECK(biggestStep <= 40);                           // fades, no hard flicker

    // Neighbours twinkle independently
    int together = 0;
    for (int i = 0; i + 1 < 200; i++) together += abs((int)xmasTwinkle(i, 500).pulse - (int)xmasTwinkle(i + 1, 500).pulse) < 8;
    CHECK(together < 60);

    // Vintage: five bulb colours in a fixed order
    for (int f = 0; f < 500; f += 50) {
        Rgb r = xmasVintage(0, f), g = xmasVintage(1, f), b = xmasVintage(2, f);
        CHECK(r.r > r.g && r.r > r.b && g.g > g.r && g.g > g.b && b.b > b.r && b.b > b.g);
    }

    // Candy: exactly four red, four white, and the same picture one LED further four frames later
    for (int i = 0; i < 300; i++) {
        Rgb c = xmasCandy(i, 0);
        // the last LED of a stripe is pure too when the stripes are aligned with the LEDs
        CHECK(i % 8 < 4 ? rgbIs(c, 230, 0, 0) : rgbIs(c, 200, 160, 120));
        Rgb later = xmasCandy(i + 1, 4);
        CHECK(rgbIs(later, c.r, c.g, c.b));
    }
    // The frame counter may wrap without a visible jump
    for (int i = 0; i < 40; i++) {
        Rgb a = xmasCandy(i, 0xFFFFFFFFu), b = xmasCandy(i, 0);
        CHECK(abs(a.g - b.g) <= 41);
        CHECK(abs((int)xmasTwinkle(i, 0xFFFFFFFFu).pulse - (int)xmasTwinkle(i, 0).pulse) <= 24);
    }
}

static void testChristmasOnTheStrip() {
    writeReg(18, 200);
    writeReg(6, 128);
    writeReg(2, 30);
    for (int m : {CHRISTMAS_GOLD, CHRISTMAS_VINTAGE, CHRISTMAS_CANDY}) {
        CHECK(writeReg(1, m) == m);
        runFrames(3);
        CHECK(mode == m && u16_activeMode == m && get_manualMode());
        CHECK(litFrom(0) == 200);
        long full = 0, dim = 0;
        for (int i = 0; i < 200; i++) full += level(wire[i]);
        writeReg(6, 32);                                // brightness applies
        runFrames(1);
        for (int i = 0; i < 200; i++) dim += level(wire[i]);
        CHECK(dim > 0 && dim < full / 2);
        writeReg(6, 128);
        int before = showCount;                         // so does speed
        writeReg(2, 200);
        runFrames(25);
        CHECK(showCount - before >= 3 && showCount - before <= 6);
        writeReg(2, 30);
    }
    // Saved and restored like any other mode
    fakeMillis += 2000; loop();
    loadConfig();
    CHECK(u16_selectedMode == CHRISTMAS_CANDY && u16_ledCount == 200);
    // Unknown modes are refused and change nothing
    CHECK(writeReg(1, MODE_COUNT) == CHRISTMAS_CANDY && writeReg(1, 65535) == CHRISTMAS_CANDY);
    CHECK(word(request({1, READ_INPUT_REG, 0, 0, 0, 8}), 7 + 12) == MODE_COUNT);
    // The poll app 1.1 sends
    CHECK(request({1, READ_INPUT_REG, 0, 0, 0, 6}).size() == 1 + 6 + 12 + 2);
}

static void testAutoCycle() {
    writeReg(1, RADAR);
    writeReg(3, 10);                                    // 1 s per mode
    request({1, WRITE_BIT_MASK, 0, 0, 0, 0});           // manual off
    std::vector<int> seen;
    for (int i = 0; i < 40 * 25; i++) {
        runFrames(1);
        if (seen.empty() || seen.back() != u16_activeMode) seen.push_back(u16_activeMode);
    }
    CHECK(seen.size() > 20);
    for (int m : seen) CHECK(m != STATIC1 && m != STATIC2 && m != CUSTOM_PIXELS);
    for (int m : {0, 10, 14, 15, 16}) CHECK(std::count(seen.begin(), seen.end(), m) >= 1);
    CHECK(!get_manualMode());
    writeReg(3, 100);
}

static void testAudio() {
    CHECK(audioMaskCovers(0xFFFF, 0) && audioMaskCovers(0xFFFF, CHRISTMAS_CANDY));
    CHECK(audioMaskCovers(0, 5));
    CHECK(audioMaskCovers(1 << 5, 5) && !audioMaskCovers(1 << 5, 6));
    CHECK(audioMaskCovers(0x8000, 15) && audioMaskCovers(0x8000, 16) && !audioMaskCovers(0x8000, 14));

    // What the app sends when the switch is turned on
    request({1, WRITE_BIT_MASK, 0, 0, 1, 1});
    writeReg(9, 0xFFFF);
    fakeAdc = 4000;
    for (int m = 0; m < MODE_COUNT; m++) {
        writeReg(1, m);
        runFrames(20);
        CHECK(audioGetSpeedMultiplier(m) > 2.0f);
    }
    writeReg(9, 1 << COMET);
    CHECK(audioGetSpeedMultiplier(COMET) > 2.0f && audioGetSpeedMultiplier(RADAR) == 1.0f);

    // Custom Pixels pulses with the sound; the next mode gets the normal brightness back
    writeReg(9, 0xFFFF);
    writeReg(6, 128);
    writeReg(1, CUSTOM_PIXELS);
    runFrames(20);
    CHECK(strip.getBrightness() == 128);                // loud, but not above the brightness setting
    fakeAdc = 0;
    runFrames(100);
    CHECK(strip.getBrightness() == 25);                 // audioBrightMin, 10 %
    fakeAdc = 4000;
    writeReg(6, 0);
    runFrames(20);
    CHECK(strip.getBrightness() == 0 && litFrom(0) == 0);
    writeReg(6, 255);
    runFrames(20);
    CHECK(strip.getBrightness() > 200);
    writeReg(6, 128);
    writeReg(1, CHRISTMAS_GOLD);
    runFrames(2);
    CHECK(strip.brightness == 129);

    // Gain 0 % means no reaction, not 100 %
    writeReg(10, 0);
    CHECK(audioGetSpeedMultiplier(CHRISTMAS_GOLD) == 1.0f);
    writeReg(10, 1);
    CHECK(audioGetSpeedMultiplier(CHRISTMAS_GOLD) < 1.1f);
    writeReg(10, 100);
    request({1, WRITE_BIT_MASK, 0, 0, 1, 0});
    writeReg(9, 0);
    fakeAdc = 0;
    runFrames(60);
}

static void testUnchangedFramesAreNotResent() {
    writeReg(4, 0x40);
    writeReg(1, STATIC1);
    runFrames(5);
    int before = showCount;
    runFrames(100);                                     // 4 s
    CHECK(showCount - before >= 14 && showCount - before <= 16);    // every 250 ms or so
    before = showCount;
    writeReg(4, 0x60);
    runFrames(1);
    CHECK(showCount == before + 1 && litFrom(0) == u16_ledCount);
}

// The integer waves must look like the floating-point ones they replaced (code of 0.1.1).
// Must run before anything else draws these modes: both versions start at frame 1.
static void testWavesMatchFloatVersion() {
    const int n = 200;
    writeReg(18, n);
    writeReg(6, 255);
    runFrames(1);
    int worst = 0;
    for (int m : {WAVES, SPECTRUM_PHASE, COLOR_MIX_WAVES}) {
        for (int frame = 1; frame <= 600; frame++) {
            u8_wheelPos += 2;
            if (m == WAVES) fxWaves(); else if (m == SPECTRUM_PHASE) fxSpectrumPhase(); else fxColorMixWaves();
            int t = (m == SPECTRUM_PHASE ? 1 : 2) * frame;
            for (int i = 0; i < n; i++) {
                float x = (float)i / n;
                int r, g, b;
                if (m == WAVES) {
                    float mix = sinf(x * 6.283f * 3 + t * 0.020f) * 0.5f + sinf(x * 6.283f * 7 - t * 0.017f) * 0.3f + sinf(x * 6.283f + t * 0.011f) * 0.2f;
                    uint32_t c = Wheel((uint8_t)(int)(u8_wheelPos + (mix + 1.0f) * 128.0f));
                    int boost = (int)((mix + 1.0f) * 35.0f);
                    r = std::min<int>((c >> 16) + boost, 255); g = std::min<int>(((c >> 8) & 255) + boost, 255); b = std::min<int>((c & 255) + boost, 255);
                } else {
                    float k; uint32_t c;
                    if (m == SPECTRUM_PHASE) {
                        c = Wheel(u8_wheelPos + i * 3);
                        k = sinf(t * 0.03f + i * 0.02f) * 0.5f + 0.5f;
                    } else {
                        float mm = (sinf(x * 6.283f * 5 + t * 0.018f) + sinf(x * 6.283f * 2 - t * 0.013f)) * 0.5f;
                        c = Wheel(u8_wheelPos + (uint8_t)((mm + 1.0f) * 120.0f));
                        k = (sinf(t * 0.01f + x * 6.283f) * 0.5f + 0.5f) * 0.6f + 0.4f;
                    }
                    r = (c >> 16) * k; g = ((c >> 8) & 255) * k; b = (c & 255) * k;
                }
                uint32_t now = strip.getPixelColor(i);
                worst = std::max({worst, abs((int)(now >> 16) - r), abs((int)((now >> 8) & 255) - g), abs((int)(now & 255) - b)});
            }
        }
    }
    printf("integer waves: largest difference to float %d of 255\n", worst);
    CHECK(worst <= 8);
    writeReg(6, 128);
    writeReg(18, 120);
    runFrames(1);
}

static void testSaving() {
    fakeMillis += 20000; loop();
    int before = nvsWrites;
    failNvs = true;
    writeReg(6, 77);
    for (int i = 0; i < 100; i++) { fakeMillis += 1000; loop(); }
    CHECK(nvsWrites == before + CONFIG_SAVE_ATTEMPTS);  // retried, but not for ever
    failNvs = false;
    writeReg(6, 78);
    fakeMillis += 1500; loop();
    CHECK(fakeNvs[12] == 78);
    before = nvsWrites;
    for (int i = 0; i < 20; i++) { fakeMillis += 1000; loop(); }
    CHECK(nvsWrites == before);
    CHECK(writeReg(6, 0) == 0);
    runFrames(2);
    CHECK(litFrom(0) == 0);
    fakeMillis += 2000; loop();
    loadConfig();
    CHECK(u16_brightness == 0);                         // still 0 after a reboot
    writeReg(6, 128);
}

static void testLateSaves() {
    fakeMillis += 20000; loop();
    // A change every 0.5 s must not postpone saving for ever
    int before = nvsWrites;
    for (int i = 0; i < 100; i++) { writeReg(6, 100 + i); fakeMillis += 500; loop(); }
    CHECK(nvsWrites - before >= 4 && nvsWrites - before <= 5);
    fakeMillis += 2000; loop();
    CHECK(fakeNvs[12] == 199);
    before = nvsWrites;
    writeReg(6, 100);                                   // a single change still waits only 1 s
    fakeMillis += 500; loop();
    CHECK(nvsWrites == before);
    fakeMillis += 600; loop();
    CHECK(nvsWrites == before + 1);

    // A write in the middle of saving neither spoils the saved settings nor gets lost
    writeReg(6, 101);
    duringNvsWrite = [] { duringNvsWrite = nullptr; writeReg(6, 102); };
    fakeMillis += 1500; loop();
    CHECK(fakeNvs.size() == sizeof(u16_hold) && fakeNvs[12] == 101);
    fakeMillis += 1500; loop();
    CHECK(fakeNvs[12] == 102);
    writeReg(6, 128);
}

static void testTimingLimits() {
    CHECK(writeReg(2, 0) == FRAME_INTERVAL_MIN && writeReg(2, 65535) == FRAME_INTERVAL_MAX);
    CHECK(writeReg(3, 0) == MODE_DURATION_MIN && writeReg(3, 65535) == MODE_DURATION_MAX);
    for (int v = 5; v <= 200; v++) CHECK(writeReg(2, v) == v);      // everything the app can send
    request({1, WRITE_MULTI_REG, 0, 2, 0, 2, 4, 0, 0, 0, 0});
    CHECK(u16_frameInterval == FRAME_INTERVAL_MIN && u16_modeDuration == MODE_DURATION_MIN);
    fakeMillis += 2000; loop();
    CHECK(fakeNvs[4] == FRAME_INTERVAL_MIN);            // a changed value is stored like any other

    // Values older firmware may have saved
    const std::vector<uint8_t> good = fakeNvs;
    const int cases[][4] = {{0, 0, 30, 10}, {65535, 65535, 200, 36000}, {1, 5, 5, 10}, {77, 100, 77, 100}};
    for (auto& c : cases) {
        uint16_t* blob = (uint16_t*)fakeNvs.data();
        blob[2] = c[0]; blob[3] = c[1];
        loadConfig();
        CHECK(u16_frameInterval == c[2] && u16_modeDuration == c[3]);
    }
    fakeNvs = good;
    loadConfig();
    writeReg(2, 30); writeReg(3, 100);
}

static void testRejectedMode() {
    writeReg(1, RADAR);
    request({1, WRITE_BIT_MASK, 0, 0, 0, 0});           // auto-cycle on
    CHECK(word(request({1, WRITE_MULTI_REG, 0, 1, 0, 1, 2, 0, 99}), 5) == 0);
    CHECK(!get_manualMode() && u16_selectedMode == RADAR);
    CHECK(word(request({1, WRITE_MULTI_REG, 0, 1, 0, 2, 4, 0, 99, 0, 40}), 5) == 1);
    CHECK(!get_manualMode() && u16_selectedMode == RADAR && u16_frameInterval == 40);
    CHECK(word(request({1, WRITE_MULTI_REG, 0, 1, 0, 2, 4, 0, COMET, 0, 30}), 5) == 2);
    CHECK(get_manualMode() && u16_selectedMode == COMET);
}

static void testColorWipe() {
    writeReg(6, 128);
    for (int n : {1, 2, 60}) {
        writeReg(18, n);
        writeReg(1, COLOR_WIPE);
        runFrames(2);
        int full = 0, dark = 0;
        for (int i = 0; i < 3 * n; i++) {
            runFrames(1);
            full += litFrom(0) == n;
            dark += litFrom(0) == 0;
        }
        CHECK(full == 3 && dark == 0);
    }
}

static void testNoMemoryForTheStrip() {
    writeReg(1, STATIC1); writeReg(4, 0xFF);
    writeReg(18, 60);
    runFrames(3);
    failAllocations = 2;                                // neither the new nor the old count fits
    writeReg(18, 200);
    runFrames(1);
    CHECK(strip.numPixels() == 0 && u16_ledCount == 60);
    failAllocations = 1;
    runFrames(200);
    CHECK(failAllocations == 0 && strip.numPixels() == 60 && litFrom(0) == 60);
    // Not a busy loop
    failAllocations = 1000;
    writeReg(18, 200);
    runFrames(100);                                     // 4 s
    CHECK(failAllocations >= 1000 - 2 - 5);
    failAllocations = 0;
    runFrames(30);
    CHECK(litFrom(0) == 60);
}

static void testPictureHash() {
    // Two changed bytes, each the last one of a word, used to give the same hash in 0.4 % of cases
    uint32_t words[50] = {0};
    uint8_t* p = (uint8_t*)words;
    const uint32_t blank = pictureHash(p, sizeof(words));
    int same = 0;
    for (int a = 1; a < 256; a++) {
        for (int b = 1; b < 256; b++) {
            p[3] = a; p[7] = b;
            same += pictureHash(p, sizeof(words)) == blank;
            p[7] = 0; p[199] = b;
            same += pictureHash(p, sizeof(words)) == blank;
            p[199] = 0;
        }
    }
    CHECK(same == 0);
}

static void testGoldAtLowBrightness() {
    writeReg(18, 200);
    writeReg(1, CHRISTMAS_GOLD);
    for (int b : {2, 3, 5, 8, 13, 20, 32}) {
        writeReg(6, b);
        runFrames(2);
        int amber = 0;
        const int frames = 300;
        for (int f = 0; f < frames; f++) {
            runFrames(1);
            for (int i = 0; i < 200; i++) amber += (wire[i] >> 16) >= 2 && ((wire[i] >> 8) & 0xFF) >= 1;
        }
        printf("gold at brightness %d: %.1f %% of the LEDs lit in amber\n", b, amber * 100.0 / (200 * frames));
        CHECK(amber == 200 * frames);
    }
    writeReg(6, 1);
    runFrames(2);
    CHECK(litFrom(0) == 200);
    writeReg(6, 0);
    runFrames(2);
    CHECK(litFrom(0) == 0);                             // off stays off
    writeReg(6, 128);
}

static void testProtocolEdges() {
    // The longest read reply that fits the length byte; a longer request gets that much
    for (int qty : {1, 122, 123, 124, 125, 1024}) {
        std::string all = request({1, READ_HOLD_REG, 0, 0, (uint8_t)(qty >> 8), (uint8_t)qty});
        int got = std::min(qty, 123);
        CHECK(word(all, 5) == got && all.size() == (size_t)(1 + 8 + 2 * got) && (uint8_t)all[0] == 8 + 2 * got);
    }
    CHECK(request({1, READ_HOLD_REG, 0, 1, 4, 0}).empty());     // past the end

    // A frame that lost its tail does not swallow the next command
    pCharWrite->value = std::string("\xF0\x01\x81", 3) + std::string(20, 'x');
    pCharWrite->callbacks->onWrite(pCharWrite);
    CHECK(rxCollecting && readReg(18) == u16_ledCount && !rxCollecting);

    // More registers announced than sent: only what arrived is stored and reported
    uint16_t keep = u16_hold[13];
    std::string reply = request({1, WRITE_MULTI_REG, 0, 11, 0, 3, 6, 0, 55, 0, 66});
    CHECK(word(reply, 5) == 2 && u16_hold[11] == 55 && u16_hold[12] == 66 && u16_hold[13] == keep);
    CHECK(request({1, WRITE_MULTI_REG, 0, 11, 0, 3, 6}).empty());
    writeReg(11, 0); writeReg(12, 0);

    // The old debug command can no longer touch the status registers
    CHECK(request({1, 0x31, 0, 5, 0, 2}).empty() && !get_otaUpdating());

    // A frame fragment older than the timeout is dropped when the next frame arrives
    pCharWrite->value = std::string("\x08\x01\x06", 3);
    pCharWrite->callbacks->onWrite(pCharWrite);
    fakeMillis += 3000;
    CHECK(readReg(18) == u16_ledCount);
    // A fresh one is continued
    std::vector<uint8_t> f = {1, READ_HOLD_REG, 0, 18, 0, 1};
    uint16_t crc = calculateModbusCRC16(f.data(), f.size());
    f.push_back(crc >> 8); f.push_back(crc & 0xFF);
    f.insert(f.begin(), 8);
    pCharNotify->sent.clear();
    for (size_t i = 0; i < f.size(); i += 4) {
        pCharWrite->value.assign((const char*)f.data() + i, std::min<size_t>(4, f.size() - i));
        pCharWrite->callbacks->onWrite(pCharWrite);
    }
    CHECK(pCharNotify->sent.size() == 1);
}

static void testOtaRecovers() {
    const std::vector<uint8_t> start = {1, OTA_START, 0, 0, 16, 0, 0, 0};
    CHECK(word(request(start), 5) == 1);
    dropClient();
    CHECK(getOtaState() == OTA_IDLE && !Update.running);
    connectClient();
    CHECK(word(request(start), 5) == 1);
    Update.failWrites = true;
    CHECK(word(request({1, OTA_DATA, 1, 2, 3}), 5) == 0);
    Update.failWrites = false;
    CHECK(word(request(start), 5) == 1);                    // a failed update can be retried
    request({1, OTA_ABORT});
}

// Must run within the first 30 s after setup(): the image is on trial until then.
static void testFirmwareTrial() {
    CHECK(verifyRollbackLater());
    runFrames(10);
    CHECK(imageConfirmations == 0);
    failAdvertising = true;
    fakeServer.connections = 0;
    fakeAdvertising.active = false;                     // running, but unreachable: not good enough
    fakeMillis = FIRMWARE_TRIAL_MS + 100;
    loop();
    CHECK(imageConfirmations == 0);
    failAdvertising = false;
    connectClient();
    runFrames(1);
    CHECK(imageConfirmations == 1 && fakeImageState == ESP_OTA_IMG_VALID);

    // An image from USB (no trial) is left alone
    firmwareConfirmed = false;
    runFrames(2);
    CHECK(imageConfirmations == 1);

    // An update during the trial confirms the running image before the old one is overwritten
    fakeMillis = 100;
    firmwareConfirmed = false;
    fakeImageState = ESP_OTA_IMG_PENDING_VERIFY;
    runFrames(2);
    CHECK(imageConfirmations == 1);
    request({1, OTA_START, 0, 0, 16, 0, 0, 0});
    loop();
    CHECK(imageConfirmations == 2);
    request({1, OTA_ABORT});
    runFrames(2);
}

// The plain 0.1.1 protocol, exactly as app 1.1 sends it.
static void testOta() {
    const std::vector<uint8_t> start = {1, OTA_START, 0, 0, 0, 6, 0, 0};
    request({1, WRITE_BIT_MASK, 0, 0, 1, 1});           // audio on
    writeReg(1, CHRISTMAS_VINTAGE);
    runFrames(3);
    CHECK(litFrom(0) == u16_ledCount);

    // Dark and idle while data arrives
    CHECK(word(request(start), 5) == 1);
    runFrames(1);
    CHECK(litFrom(0) == 0 && get_otaUpdating());
    int before = showCount;
    runFrames(50);
    CHECK(showCount == before);
    // Aborted: everything is back, audio mode included
    request({1, OTA_ABORT});
    runFrames(2);
    CHECK(litFrom(0) == u16_ledCount && !get_otaUpdating() && get_audioEnable());

    // The client gives up silently: the light returns after the stall time
    request(start);
    runFrames(2);
    CHECK(litFrom(0) == 0);
    fakeMillis += OTA_STALL_MS;
    runFrames(2);
    CHECK(litFrom(0) == u16_ledCount && !get_otaUpdating());

    // An image with missing data is refused
    request(start);
    CHECK(request({1, OTA_DATA, 0xE9, 2, 3}).empty());
    CHECK(word(request({1, OTA_END}), 5) == 0 && !Update.activated);
    runFrames(2);
    CHECK(ESP.restarts == 0 && litFrom(0) == u16_ledCount);

    // A complete one is activated, pending settings are saved, then the board restarts
    request(start);
    request({1, OTA_DATA, 0xE9, 2, 3});
    request({1, OTA_DATA, 4, 5, 6});
    writeReg(6, 99);
    CHECK(word(request({1, OTA_END}), 5) == 1 && Update.activated);
    CHECK(request(start).empty() && Update.activated);  // cannot be overwritten any more
    const int confirmed = imageConfirmations;
    fakeImageState = ESP_OTA_IMG_PENDING_VERIFY;
    loop();
    runFrames(5);
    CHECK(ESP.restarts == 0 && litFrom(0) == 0);        // no flash of light before the restart
    fakeMillis += 600;
    loop();
    CHECK(imageConfirmations == confirmed);             // that would skip the new image's trial
    CHECK(ESP.restarts == 1 && fakeNvs[12] == 99);
}

int main() {
    testLoadAndMigration();
    fakeNvs.clear();
    setup();
    CHECK(fakeAdvertising.active);
    connectClient();
    testWavesMatchFloatVersion();
    testFirmwareTrial();
    testLedCountOverBle();
    testEveryModeAtEveryCount();
    testCustomModeFromStatic();
    testReconnect();
    testChristmasColours();
    testChristmasOnTheStrip();
    testAutoCycle();
    testAudio();
    testUnchangedFramesAreNotResent();
    testSaving();
    testLateSaves();
    testTimingLimits();
    testRejectedMode();
    testColorWipe();
    testNoMemoryForTheStrip();
    testPictureHash();
    testGoldAtLowBrightness();
    testProtocolEdges();
    testOtaRecovers();
    testOta();                                              // last: ends in a restart
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
