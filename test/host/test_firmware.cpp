// Runs the real firmware sources on a PC against the stubs in stubs/. See run.sh.
#include "Arduino.h"
#include "../../src/variable.cpp"
#include "../../src/protocol.cpp"
#include "ota_crypto_openssl.cpp"
#include "../../src/ota_ble.cpp"
#include "../../src/ota_auth.cpp"
#include "../../src/ble.cpp"
#include "../../src/main.cpp"

uint32_t fakeMillis = 1;
FakeEsp ESP;
FakeSerial Serial;
FakeUpdate Update;
std::vector<uint8_t> fakeNvs;
std::map<std::string, std::vector<uint8_t>> fakeKeyNvs;
bool failNvsWrites = false;
bool bootPressed = false;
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

// --- OTA authentication. A `Phone` is the app; everything goes through the real BLE handler. ---

static const Bytes IMAGE = [] {
    Bytes image(1000);
    for (size_t i = 0; i < image.size(); i++) image[i] = (uint8_t)(i * 7);
    return image;
}();

static Bytes operator+(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
static Bytes fromHex(const std::string& hex) {
    Bytes out;
    for (size_t i = 0; i < hex.size(); i += 2) out.push_back((uint8_t)std::stoi(hex.substr(i, 2), nullptr, 16));
    return out;
}
static Bytes sha(const Bytes& data) { Bytes h(32); sha256(data.data(), data.size(), h.data()); return h; }
static Bytes be32(uint32_t v) { return {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; }

// What loop() sends by itself
static std::string afterLoop() {
    pCharNotify->sent.clear();
    loop();
    std::string all;
    for (auto& s : pCharNotify->sent) all += s;
    return all;
}
static bool challenge(const Phone& phone, Bytes& nonceOut) {
    Bytes id = sha(phone.publicKey());
    id.resize(OTA_KEY_ID_SIZE);
    std::string r = request(Bytes{1, OTA_CHALLENGE} + id);
    CHECK(r.size() == 23 && r[3] == OTA_AUTH_VERSION);
    nonceOut.assign(r.begin() + 5, r.begin() + 21);
    return r[4] == 1;
}
static Bytes signedMessage(const Bytes& nonce, uint32_t size, const Bytes& hash) {
    const std::string prefix = "LEDSTRIP-OTA-1";
    return Bytes(prefix.begin(), prefix.end()) + nonce + be32(size) + hash;
}
static Bytes startFrame(const Phone& phone, const Bytes& nonce, uint32_t size, const Bytes& hash) {
    return Bytes{1, OTA_START} + be32(size) + hash + phone.sign(signedMessage(nonce, size, hash));
}
// The value of the reply, whether it comes at once or from loop()
static int sendStart(const Bytes& frame) {
    std::string r = request(frame);
    if (r.empty()) r = afterLoop();
    CHECK(r.size() == 9 && (uint8_t)r[2] == OTA_START);
    return word(r, 5);
}
static int startAs(const Phone& phone) {
    Bytes nonce;
    challenge(phone, nonce);
    return sendStart(startFrame(phone, nonce, IMAGE.size(), sha(IMAGE)));
}
static void sendImage(const Bytes& image) {
    for (size_t i = 0; i < image.size(); i += 236) {
        CHECK(request(Bytes{1, OTA_DATA} + Bytes(image.begin() + i, image.begin() + std::min(i + 236, image.size()))).empty());
    }
}
static int sendEnd() { return word(request({1, OTA_END}), 5); }
static int askApproval(const Phone& phone) { return word(request(Bytes{1, OTA_ENROLL} + phone.publicKey()), 5); }
// Runs loop() for `ms`; returns the enrolment answer, or -1 if there was none
static int runFor(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 20) {
        fakeMillis += 20;
        std::string r = afterLoop();
        if (!r.empty()) return (uint8_t)r[2] == OTA_ENROLL ? word(r, 5) : -2;
    }
    return -1;
}
static int approve(const Phone& phone) {
    CHECK(askApproval(phone) == OTA_ENROLL_PRESS_BUTTON);
    bootPressed = false;
    CHECK(runFor(100) == -1);
    bootPressed = true;
    int answer = runFor(1500);
    bootPressed = false;
    return answer;
}

static void testStrangerCannotUpdate(const Phone& stranger) {
    int begins = Update.begins;
    set_audioEnable(true);
    runFrames(2);

    // The unsigned frames: old app (size + 2 padding bytes) and the shortest one
    CHECK(sendStart({1, OTA_START, 0, 0, 3, 232, 0, 0}) == 0);
    CHECK(sendStart({1, OTA_START, 0, 0, 3, 232}) == 0);
    CHECK(request({1, OTA_DATA, 0xE9, 2, 3}).empty());
    CHECK(request({1, OTA_END}).empty());

    // The full protocol with a key nobody approved, with and without a challenge
    CHECK(startAs(stranger) == 0);
    CHECK(sendStart(startFrame(stranger, Bytes(16), IMAGE.size(), sha(IMAGE))) == 0);
    sendImage(IMAGE);
    CHECK(request({1, OTA_END}).empty());

    CHECK(Update.begins == begins && !Update.bootable && ESP.restarts == 0);
    CHECK(getOtaState() == OTA_IDLE);
    CHECK(get_audioEnable() && mode != MODE_COUNT);     // a refused update disturbs nothing
    set_audioEnable(false);
}

static void testApprovalNeedsTheButton(const Phone& phone) {
    Bytes nonce;
    CHECK(!challenge(phone, nonce));

    // Nobody presses: refused when the time is up, and a later press does nothing
    CHECK(askApproval(phone) == OTA_ENROLL_PRESS_BUTTON);
    CHECK(otaAuthWaitingForButton());
    CHECK(runFor(OTA_ENROLL_TIMEOUT_MS - 40) == -1);
    CHECK(runFor(100) == OTA_ENROLL_REFUSED);
    CHECK(!otaAuthWaitingForButton());
    bootPressed = true;
    CHECK(runFor(3000) == -1);

    // Already down when the request arrives (stuck button)
    CHECK(askApproval(phone) == OTA_ENROLL_PRESS_BUTTON);
    CHECK(runFor(5000) == -1);
    // Short presses do not add up
    for (int i = 0; i < 5; i++) {
        bootPressed = false; CHECK(runFor(100) == -1);
        bootPressed = true;  CHECK(runFor(800) == -1);
    }
    // Leaving or cancelling withdraws the request
    bootPressed = false;
    dropClient();
    connectClient();
    CHECK(!otaAuthWaitingForButton());
    askApproval(phone);
    request({1, OTA_ABORT});
    CHECK(runFor(100) == -1);
    bootPressed = true;
    CHECK(runFor(3000) == -1);
    bootPressed = false;

    // Malformed keys
    CHECK(word(request({1, OTA_ENROLL, 4, 1, 2}), 5) == OTA_ENROLL_REFUSED);
    CHECK(word(request(Bytes{1, OTA_ENROLL} + Bytes(65, 3)), 5) == OTA_ENROLL_REFUSED);
    CHECK(word(request(Bytes{1, OTA_ENROLL} + Bytes(65, 4)), 5) == OTA_ENROLL_PRESS_BUTTON);
    CHECK(runFor(100) == -1);
    bootPressed = true;
    CHECK(runFor(1500) == OTA_ENROLL_REFUSED);          // not a point on the curve
    bootPressed = false;

    // A failed flash write must not look like success
    failNvsWrites = true;
    CHECK(approve(phone) == OTA_ENROLL_REFUSED);
    failNvsWrites = false;
    CHECK(!challenge(phone, nonce) && startAs(phone) == 0);

    CHECK(approve(phone) == OTA_ENROLL_APPROVED);
    CHECK(challenge(phone, nonce));
}

static void testApprovedPhone(const Phone& phone, const Phone& stranger) {
    Bytes nonce;
    const Bytes hash = sha(IMAGE);
    CHECK(startAs(stranger) == 0);

    // Every signed field matters
    challenge(phone, nonce);
    Bytes frame = startFrame(phone, nonce, IMAGE.size(), hash);
    CHECK(frame.size() == 2 + OTA_START_BODY_SIZE);
    for (size_t at : {5, 6, 37, 38, 101}) {             // size, hash, signature
        challenge(phone, nonce);
        Bytes bad = startFrame(phone, nonce, IMAGE.size(), hash);
        bad[at] ^= 1;
        CHECK(sendStart(bad) == 0);
    }
    // Replay: with a used nonce, after a newer challenge, and after a reconnect
    challenge(phone, nonce);
    frame = startFrame(phone, nonce, IMAGE.size(), hash);
    CHECK(sendStart(frame) == 1);
    request({1, OTA_ABORT});
    CHECK(sendStart(frame) == 0);
    Bytes newer;
    challenge(phone, newer);
    CHECK(newer != nonce && sendStart(frame) == 0);
    challenge(phone, nonce);
    frame = startFrame(phone, nonce, IMAGE.size(), hash);
    dropClient();
    connectClient();
    CHECK(sendStart(frame) == 0);
    CHECK(getOtaState() == OTA_IDLE && !Update.bootable);

    // The link drops while the signature waits for loop(): no update may open for the next client
    challenge(phone, nonce);
    CHECK(request(startFrame(phone, nonce, IMAGE.size(), hash)).empty());
    dropClient();
    connectClient();
    CHECK(afterLoop().empty() && getOtaState() == OTA_IDLE);

    // Changed, short and long images never become bootable
    Bytes changed = IMAGE;
    changed[500] ^= 1;
    for (const Bytes& image : {changed, Bytes(IMAGE.begin(), IMAGE.end() - 1), IMAGE + Bytes{0}}) {
        CHECK(startAs(phone) == 1);
        sendImage(image);
        CHECK(sendEnd() == 0);
        CHECK(!Update.bootable && !Update.running && ESP.restarts == 0);
    }

    // And the real thing, right after a failure
    CHECK(startAs(phone) == 1);
    sendImage(IMAGE);
    CHECK(sendEnd() == 1);
    CHECK(Update.bootable && Update.image == IMAGE && ESP.restarts == 1);
}

static void testLostPhoneRecovery(const Phone& oldPhone, const Phone& newPhone) {
    Bytes nonce;
    otaAuthSetup();                                     // reboot: the approval is kept
    CHECK(challenge(oldPhone, nonce));
    CHECK(!challenge(newPhone, nonce));

    CHECK(approve(newPhone) == OTA_ENROLL_APPROVED);    // only needs the button, not the old phone
    CHECK(!challenge(oldPhone, nonce) && startAs(oldPhone) == 0);
    CHECK(startAs(newPhone) == 1);
    request({1, OTA_ABORT});

    fakeKeyNvs["otaauth"].assign(P256_PUBLIC_KEY_SIZE, 4);      // damaged flash: no phone trusted...
    otaAuthSetup();
    CHECK(startAs(newPhone) == 0);
    CHECK(approve(newPhone) == OTA_ENROLL_APPROVED);            // ...and still recoverable
}

// The same values are in the app's OtaAuthTest.kt, so both sides agree on the signed bytes.
static void testSharedVector() {
    const Bytes key = fromHex("04d2fdca9c78968ba8d220e1b62d07c89891fe0b65a3a5b7201399e364fa5deea"
                              "513bd2162426436487036d1b8ce43b3846b2459e505dd57898fa5d30c86b20d77");
    const Bytes signature = fromHex("37f6c4b6fa68d7d044a67d864d792bb02822e4ad50701430e898edf88350d1af"
                              "990945ef23383c66f179def1eed8f9e996c20575c4ef0488e07f0b91f78f4dd6");
    OtaStartRequest r = {};
    for (int i = 0; i < OTA_NONCE_SIZE; i++) r.nonce[i] = (uint8_t)i;
    r.size = 1000;
    memcpy(r.hash, sha(IMAGE).data(), SHA256_SIZE);
    memcpy(r.key, key.data(), key.size());
    memcpy(r.signature, signature.data(), signature.size());
    CHECK(otaAuthVerify(r));
    r.size++;
    CHECK(!otaAuthVerify(r));
}

static void testOtaRecovers(const Phone& phone) {
    CHECK(startAs(phone) == 1);
    dropClient();
    CHECK(getOtaState() == OTA_IDLE && !Update.running);
    connectClient();
    CHECK(startAs(phone) == 1);
    Update.failWrites = true;
    CHECK(word(request({1, OTA_DATA, 1, 2, 3}), 5) == 0);
    Update.failWrites = false;
    CHECK(startAs(phone) == 1);                             // a failed update can be retried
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
    Phone owner, stranger, newPhone;
    testStrangerCannotUpdate(stranger);
    testApprovalNeedsTheButton(owner);
    testApprovedPhone(owner, stranger);
    testOtaRecovers(owner);
    testLostPhoneRecovery(owner, newPhone);
    testSharedVector();
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
