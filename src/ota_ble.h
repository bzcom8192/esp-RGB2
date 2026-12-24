#ifndef __OTA_BLE_H__
#define __OTA_BLE_H__

#include <Arduino.h>
#include <Update.h>

typedef enum {
    OTA_IDLE,
    OTA_RECEIVING,
    OTA_ERROR
} OtaState_t;

// Without data for this long the animations resume, so an update the client gave up on does not
// leave the strip dark. The update itself stays open and can still continue.
#define OTA_STALL_MS    15000

// Everything except otaBusy() must be called from the BLE task.
bool otaStart(uint32_t firmwareSize);
bool otaWriteChunk(const uint8_t* data, size_t len);
bool otaEnd();
void otaAbort();
OtaState_t getOtaState();

bool otaBusy();     // an update is receiving data right now; safe from loop()

#endif // __OTA_BLE_H__
