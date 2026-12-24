#ifndef __OTA_AUTH_H__
#define __OTA_AUTH_H__

// Who may update the firmware: only the one phone whose public key was approved with the BOOT
// button. Every update must carry a signature by that phone over a fresh nonce, the image size
// and the image hash. See "Firmware updates (OTA)" in README.md.
//
// Not thread-safe: ble.cpp calls everything here under its OTA mutex, except otaAuthVerify()
// (works on a copy) and otaAuthWaitingForButton() (reads one flag).

#include <Arduino.h>
#include "ota_crypto.h"

#define BOOT_BUTTON_PIN         9           // onboard BOOT button, active-LOW

#define OTA_AUTH_VERSION        1
#define OTA_KEY_ID_SIZE         8           // first bytes of SHA-256(public key)
#define OTA_NONCE_SIZE          16
#define OTA_CHALLENGE_SIZE      (2 + OTA_NONCE_SIZE)                        // version, trusted, nonce
#define OTA_START_BODY_SIZE     (4 + SHA256_SIZE + P256_SIGNATURE_SIZE)     // size, hash, signature

#define OTA_BUTTON_HOLD_MS      1000
#define OTA_ENROLL_TIMEOUT_MS   60000

// Values in the reply to OTA_ENROLL
#define OTA_ENROLL_REFUSED      0
#define OTA_ENROLL_APPROVED     1
#define OTA_ENROLL_PRESS_BUTTON 2

// A signed update request, with everything needed to check it.
struct OtaStartRequest {
    uint32_t session;
    uint32_t size;
    uint8_t  hash[SHA256_SIZE];
    uint8_t  signature[P256_SIGNATURE_SIZE];
    uint8_t  nonce[OTA_NONCE_SIZE];
    uint8_t  key[P256_PUBLIC_KEY_SIZE];
};

void     otaAuthSetup();
void     otaAuthReset();        // forget everything belonging to the current connection
uint32_t otaAuthSession();      // changes on every reset

void otaAuthChallenge(const uint8_t keyId[OTA_KEY_ID_SIZE], uint8_t out[OTA_CHALLENGE_SIZE]);

// False = refused right away. Otherwise loop() picks the request up with otaAuthTakeStart().
bool otaAuthRequestStart(const uint8_t* body, size_t len);
bool otaAuthTakeStart(OtaStartRequest& out);
bool otaAuthVerify(const OtaStartRequest& request);

// False = refused right away. Otherwise the answer comes from otaAuthPollButton().
bool otaAuthRequestEnroll(const uint8_t* key, size_t len, uint32_t now);
// Returns true once the request is decided, with OTA_ENROLL_APPROVED or _REFUSED in `result`.
bool otaAuthPollButton(bool pressed, uint32_t now, uint8_t& result);
bool otaAuthWaitingForButton();

#endif // __OTA_AUTH_H__
