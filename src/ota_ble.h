#ifndef __OTA_BLE_H__
#define __OTA_BLE_H__

#include <Arduino.h>
#include <Update.h>

typedef enum {
    OTA_IDLE,
    OTA_RECEIVING,
    OTA_ERROR
} OtaState_t;

void otaInit();
// ตัด MD5 ออกก่อนเพื่อความง่าย หากต้องการค่อยเพิ่มทีหลัง
bool otaStart(uint32_t firmwareSize);
bool otaWriteChunk(const uint8_t* data, size_t len);
bool otaEnd();
void otaAbort();
OtaState_t getOtaState();
uint32_t getOtaProgress();

#endif