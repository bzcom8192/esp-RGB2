#include "ota_ble.h"

static OtaState_t _otaState = OTA_IDLE;
static uint32_t _otaTotalSize = 0;

void otaInit() {
    _otaState = OTA_IDLE;
    _otaTotalSize = 0;
    // ตรวจสอบว่ามีการอัปเดตค้างอยู่หรือไม่ ถ้ามีให้ยกเลิก
    if (Update.isRunning()) {
        Update.abort();
    }
}

OtaState_t getOtaState() {
    return _otaState;
}

uint32_t getOtaProgress() {
    return Update.progress();
}

bool otaStart(uint32_t firmwareSize) {
    if (_otaState != OTA_IDLE) return false;

    // ใช้ begin() เพื่อตรวจสอบพื้นที่และเริ่มต้นการเขียน
    // ถ้าพื้นที่ไม่พอ begin() จะ return false
    if (!Update.begin(firmwareSize, U_FLASH)) {
        Serial.println("[OTA] Not enough space or Begin failed!");
        Update.printError(Serial);
        return false;
    }

    _otaState = OTA_RECEIVING;
    _otaTotalSize = firmwareSize;
    Serial.printf("[OTA] Started. Size: %u bytes\n", firmwareSize);
    return true;
}

bool otaWriteChunk(const uint8_t* data, size_t len) {
    if (_otaState != OTA_RECEIVING) return false;

    size_t written = Update.write(const_cast<uint8_t*>(data), len);
    if (written != len) {
        Serial.printf("[OTA] Write mismatch! Written: %u, Expected: %u\n", written, len);
        Update.printError(Serial);
        _otaState = OTA_ERROR;
        Update.abort();
        return false;
    }
    return true;
}

bool otaEnd() {
    if (_otaState != OTA_RECEIVING) return false;
    if (Update.end(true)) {
        Serial.println("[OTA] Success! Firmware verified.");
        _otaState = OTA_IDLE;
        return true;
    } else {
        Serial.println("[OTA] End failed!");
        Update.printError(Serial);
        Update.abort();
        _otaState = OTA_ERROR;
        return false;
    }
}

void otaAbort() {
    // Also clears OTA_ERROR, otherwise a failed update blocks every later one until reboot
    if (_otaState != OTA_IDLE) {
        if (Update.isRunning()) Update.abort();
        _otaState = OTA_IDLE;
        Serial.println("[OTA] Aborted.");
    }
}