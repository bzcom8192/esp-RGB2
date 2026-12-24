#ifndef __OTA_BLE_H__
#define __OTA_BLE_H__

#include <Arduino.h>
#include <Update.h>
#include "ota_crypto.h"

typedef enum {
    OTA_IDLE,
    OTA_RECEIVING,
    OTA_ERROR
} OtaState_t;

void otaInit();
// Call only after the request was authenticated (ota_auth.h). `expectedHash` is the SHA-256 of the
// whole image; otaEnd() refuses anything else, so injected or missing data never boots.
bool otaStart(uint32_t firmwareSize, const uint8_t expectedHash[SHA256_SIZE]);
bool otaWriteChunk(const uint8_t* data, size_t len);
bool otaEnd();
void otaAbort();
OtaState_t getOtaState();
uint32_t getOtaProgress();

#endif