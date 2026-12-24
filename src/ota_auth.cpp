#include "ota_auth.h"
#include <Preferences.h>
#include <string.h>

// Ties a signature to this protocol, so it cannot be mistaken for one made for something else.
static const char SIGN_PREFIX[] = "LEDSTRIP-OTA-1";
#define SIGN_PREFIX_SIZE (sizeof(SIGN_PREFIX) - 1)

static uint32_t session = 0;

static uint8_t  trustedKey[P256_PUBLIC_KEY_SIZE];
static uint8_t  trustedKeyId[OTA_KEY_ID_SIZE];
static bool     hasTrustedKey = false;

static uint8_t  nonce[OTA_NONCE_SIZE];
static bool     nonceValid = false;         // good for one update request

static OtaStartRequest startRequest;
static bool     startPending = false;

static uint8_t  candidateKey[P256_PUBLIC_KEY_SIZE];
static volatile bool enrollPending = false;
static uint32_t enrollSinceMs = 0;
static bool     buttonReleased = false;     // seen released since the request
static bool     buttonDown = false;
static uint32_t buttonDownMs = 0;

static bool trustKey(const uint8_t* key) {
    uint8_t digest[SHA256_SIZE];
    if (!p256PublicKeyValid(key) || !sha256(key, P256_PUBLIC_KEY_SIZE, digest)) return false;
    memcpy(trustedKey, key, sizeof(trustedKey));
    memcpy(trustedKeyId, digest, sizeof(trustedKeyId));
    hasTrustedKey = true;
    return true;
}

void otaAuthSetup() {
    pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
    otaAuthReset();
    hasTrustedKey = false;

    uint8_t key[P256_PUBLIC_KEY_SIZE];
    Preferences store;
    store.begin("otaauth", false);
    size_t got = store.getBytes("pubkey", key, sizeof(key));
    store.end();
    if (got == sizeof(key)) trustKey(key);
}

void otaAuthReset() {
    session++;
    nonceValid    = false;
    startPending  = false;
    enrollPending = false;
}

uint32_t otaAuthSession() {
    return session;
}

void otaAuthChallenge(const uint8_t keyId[OTA_KEY_ID_SIZE], uint8_t out[OTA_CHALLENGE_SIZE]) {
    esp_fill_random(nonce, sizeof(nonce));
    nonceValid = true;
    out[0] = OTA_AUTH_VERSION;
    out[1] = hasTrustedKey && memcmp(keyId, trustedKeyId, OTA_KEY_ID_SIZE) == 0;
    memcpy(&out[2], nonce, sizeof(nonce));
}

bool otaAuthRequestStart(const uint8_t* body, size_t len) {
    bool allowed = hasTrustedKey && nonceValid && !startPending && len == OTA_START_BODY_SIZE;
    nonceValid = false;
    if (!allowed) return false;

    startRequest.session = session;
    startRequest.size = ((uint32_t)body[0] << 24) | ((uint32_t)body[1] << 16) |
                        ((uint32_t)body[2] << 8)  | body[3];
    memcpy(startRequest.hash, body + 4, SHA256_SIZE);
    memcpy(startRequest.signature, body + 4 + SHA256_SIZE, P256_SIGNATURE_SIZE);
    memcpy(startRequest.nonce, nonce, sizeof(nonce));
    memcpy(startRequest.key, trustedKey, sizeof(trustedKey));
    startPending = true;
    return true;
}

bool otaAuthTakeStart(OtaStartRequest& out) {
    if (!startPending) return false;
    startPending = false;
    out = startRequest;
    return true;
}

bool otaAuthVerify(const OtaStartRequest& request) {
    uint8_t message[SIGN_PREFIX_SIZE + OTA_NONCE_SIZE + 4 + SHA256_SIZE];
    uint8_t* p = message;
    memcpy(p, SIGN_PREFIX, SIGN_PREFIX_SIZE);      p += SIGN_PREFIX_SIZE;
    memcpy(p, request.nonce, OTA_NONCE_SIZE);      p += OTA_NONCE_SIZE;
    for (int shift = 24; shift >= 0; shift -= 8) *p++ = (uint8_t)(request.size >> shift);
    memcpy(p, request.hash, SHA256_SIZE);
    return p256Verify(request.key, message, sizeof(message), request.signature);
}

bool otaAuthRequestEnroll(const uint8_t* key, size_t len, uint32_t now) {
    if (len != P256_PUBLIC_KEY_SIZE || key[0] != 0x04) return false;
    memcpy(candidateKey, key, sizeof(candidateKey));
    enrollSinceMs  = now;
    buttonReleased = false;
    buttonDown     = false;
    enrollPending  = true;
    return true;
}

bool otaAuthPollButton(bool pressed, uint32_t now, uint8_t& result) {
    if (!enrollPending) return false;
    if (now - enrollSinceMs >= OTA_ENROLL_TIMEOUT_MS) {
        enrollPending = false;
        result = OTA_ENROLL_REFUSED;
        return true;
    }
    if (!pressed) {
        buttonReleased = true;
        buttonDown     = false;
        return false;
    }
    // A button that was already down (stuck, or held for another reason) approves nothing.
    if (!buttonReleased) return false;
    if (!buttonDown) {
        buttonDown   = true;
        buttonDownMs = now;
    }
    if (now - buttonDownMs < OTA_BUTTON_HOLD_MS) return false;

    enrollPending = false;
    result = OTA_ENROLL_REFUSED;
    if (!p256PublicKeyValid(candidateKey)) return true;
    // The new phone replaces the old one. Saved first, so RAM and flash cannot disagree.
    Preferences store;
    store.begin("otaauth", false);
    bool saved = store.putBytes("pubkey", candidateKey, sizeof(candidateKey)) == sizeof(candidateKey);
    store.end();
    if (saved && trustKey(candidateKey)) result = OTA_ENROLL_APPROVED;
    return true;
}

bool otaAuthWaitingForButton() {
    return enrollPending;
}
