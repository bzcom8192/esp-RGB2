// Runs the real firmware sources on a PC against the stubs in stubs/. See run.sh.
#include "Arduino.h"
#include "../../src/variable.cpp"
#include "../../src/protocol.cpp"
#include "../../src/ota_ble.cpp"
#include "../../src/ble.cpp"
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
void audioInit() {}
void audioUpdate() {}
float audioGetSpeedMultiplier(uint8_t) { return 1.0f; }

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

int main() {
    testLoadAndMigration();
    fakeNvs.clear();
    setup();
    CHECK(fakeAdvertising.active);
    connectClient();
    testLedCountOverBle();
    testEveryModeAtEveryCount();
    testCustomModeFromStatic();
    testReconnect();
    testOtaRecovers();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
