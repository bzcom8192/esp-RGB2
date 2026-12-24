#include "ota_ble.h"
#include <string.h>

static OtaState_t _otaState = OTA_IDLE;
static uint32_t _otaTotalSize = 0;
static uint32_t _otaReceived = 0;
static uint8_t  _otaExpectedHash[SHA256_SIZE];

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

bool otaStart(uint32_t firmwareSize, const uint8_t expectedHash[SHA256_SIZE]) {
    if (_otaState != OTA_IDLE) return false;

    // ใช้ begin() เพื่อตรวจสอบพื้นที่และเริ่มต้นการเขียน
    // ถ้าพื้นที่ไม่พอ begin() จะ return false
    if (!Update.begin(firmwareSize, U_FLASH)) {
        Serial.println("[OTA] Not enough space or Begin failed!");
        Update.printError(Serial);
        return false;
    }
    if (!sha256StreamBegin()) {
        Update.abort();
        return false;
    }

    _otaState = OTA_RECEIVING;
    _otaTotalSize = firmwareSize;
    _otaReceived = 0;
    memcpy(_otaExpectedHash, expectedHash, SHA256_SIZE);
    Serial.printf("[OTA] Started. Size: %u bytes\n", firmwareSize);
    return true;
}

bool otaWriteChunk(const uint8_t* data, size_t len) {
    if (_otaState != OTA_RECEIVING) return false;

    size_t written = Update.write(const_cast<uint8_t*>(data), len);
    if (written != len || !sha256StreamUpdate(data, len)) {
        Serial.printf("[OTA] Write mismatch! Written: %u, Expected: %u\n", written, len);
        Update.printError(Serial);
        _otaState = OTA_ERROR;
        Update.abort();
        return false;
    }
    _otaReceived += len;
    return true;
}

bool otaEnd() {
    if (_otaState != OTA_RECEIVING) return false;
    // Checked before Update.end(), which is what makes the new image bootable
    uint8_t hash[SHA256_SIZE];
    if (!sha256StreamFinish(hash) || _otaReceived != _otaTotalSize ||
        memcmp(hash, _otaExpectedHash, SHA256_SIZE) != 0) {
        Serial.println("[OTA] Image does not match the signed hash!");
        Update.abort();
        _otaState = OTA_ERROR;
        return false;
    }
    if (Update.end(false)) {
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