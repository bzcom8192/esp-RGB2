#include "ble.h"
#include <NimBLEDevice.h>
#include <string.h>
#include <mutex>
#include "credentials.h"
#include "variable.h"
#include "protocol.h"
#include "ota_ble.h"
#include "ota_auth.h"
#include "main.h"

// Force debug logs for BLE transport
// #define __DEBUG
// #define __DEBUG_FRAME
// #define __DEBUG_WRITE

// ---------------------------------------------------------------------
// Wire framing for BLE writes/notifies
// ---------------------------------------------------------------------
static NimBLEServer*         pServer       = nullptr;
static NimBLECharacteristic* pCharWrite    = nullptr;
static NimBLECharacteristic* pCharNotify   = nullptr;
static bool     connected        = false;
static uint16_t currentMtu       = 23;      // ATT default until negotiated otherwise
static uint32_t idleSinceMs      = 0;       // since when we are neither connected nor advertising
#define ADV_RESTART_DELAY_MS      1000

// --- inbound (write) reassembly state ---
static uint8_t  rxBuf[PROTOCOL_MAX_FRAME];
static uint16_t rxExpectedLen    = 0;
static uint16_t rxCollectedLen   = 0;
static bool     rxCollecting     = false;
static uint32_t rxLastActivityMs = 0;
#define RX_REASSEMBLY_TIMEOUT_MS  2000

static void handleFrame(const uint8_t* frame, uint16_t len);

// Guards ota_ble and ota_auth: BLE callbacks run on the NimBLE task, serviceOta() in loop().
static std::mutex otaMutex;

// ---------------------------------------------------------------------
// Outbound chunked notify
// ---------------------------------------------------------------------
static void notifyFrame(const uint8_t* frame, uint16_t len) {
    if (!pCharNotify || !connected) return;
    if (len == 0 || len > 255) return;

    uint16_t maxPayload = (currentMtu > 3) ? (currentMtu - 3) : 20;
    if (maxPayload < 2) maxPayload = 2;

    uint8_t chunk[247];
    uint16_t sent = 0;
    uint16_t firstChunkPayload = min((uint16_t)(len), (uint16_t)(maxPayload - 1));

    chunk[0] = (uint8_t)len;
    memcpy(&chunk[1], frame, firstChunkPayload);
    pCharNotify->setValue(chunk, firstChunkPayload + 1);
    pCharNotify->notify();
    sent = firstChunkPayload;

    while (sent < len) {
        uint16_t thisChunk = min((uint16_t)(len - sent), maxPayload);
        memcpy(chunk, frame + sent, thisChunk);
        pCharNotify->setValue(chunk, thisChunk);
        pCharNotify->notify();
        sent += thisChunk;
        delay(5); // small gap so BLE stack can drain the notify queue between chunks
    }
}

// ---------------------------------------------------------------------
// Server / characteristic callbacks
// ---------------------------------------------------------------------
class ServerCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer* srv, ble_gap_conn_desc* desc) override {
        connected = true;
        currentMtu = 23;    // the new client has not negotiated yet
        u16_bleConnStatus = 1;
        rxCollecting = false;
        {
            std::lock_guard<std::mutex> lock(otaMutex);
            otaAuthReset();
        }
        #ifdef __DEBUG
        Serial.println("[BLE] Client connected!");
        #endif
        srv->updateConnParams(desc->conn_handle, 12, 24, 0, 200);
    }

    void onDisconnect(NimBLEServer* srv) override {
        connected = false;
        currentMtu = 23;
        u16_bleConnStatus = 0;
        rxCollecting = false;
        {
            std::lock_guard<std::mutex> lock(otaMutex);
            otaAbort();         // a half-finished update must not block the next one
            otaAuthReset();
        }
        #ifdef __DEBUG
        Serial.println("[BLE] Client disconnected. Restarting advertising...");
        #endif
        NimBLEDevice::startAdvertising();
    }

    void onMTUChange(uint16_t mtu, ble_gap_conn_desc* desc) override {
        currentMtu = mtu;
        #ifdef __DEBUG
        Serial.printf("[BLE] MTU negotiated to: %u bytes\n", mtu);
        #endif
    }
};

class WriteCallbacks : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* pChar) override {
        std::string val = pChar->getValue();
        const uint8_t* data = (const uint8_t*)val.data();
        uint16_t len = (uint16_t)val.length();
        if (len == 0) return;

        // Serial.printf("[BLE_RX] [%lu] Got %d bytes | [0]=0x%02X, [1]=0x%02X\n", millis(), len, data[0], len>1 ? data[1] : 0);

        #ifdef __DEBUG_FRAME
        Serial.printf("[BLE] RX: Received %u bytes\n", len);
        Serial.printf("Data: ");
        for (uint8_t i = 0; i < len; i++) {
            Serial.printf("%02X", data[i]);
        }
        Serial.printf("\n");
        #endif

        rxLastActivityMs = millis();

        if (!rxCollecting) {
            uint16_t totalLen = data[0];
            if (totalLen == 0 || totalLen > PROTOCOL_MAX_FRAME) {
                #ifdef __DEBUG_FRAME
                Serial.println("[BLE] RX: Invalid totalLen, dropping.");
                #endif
                return;
            }
            uint16_t payloadLen = len - 1;
            if (payloadLen > totalLen) payloadLen = totalLen;

            memcpy(rxBuf, &data[1], payloadLen);

            if (payloadLen >= totalLen) {
                #ifdef __DEBUG_FRAME
                Serial.println("[BLE] RX: Frame complete (single chunk). Dispatching...");
                #endif
                handleFrame(rxBuf, totalLen);
            } else {
                rxExpectedLen  = totalLen;
                rxCollectedLen = payloadLen;
                rxCollecting   = true;
                #ifdef __DEBUG_FRAME
                Serial.printf("[BLE] RX: Fragment 1 received. Waiting for %u more bytes...\n", totalLen - payloadLen);
                #endif
            }
        } else {
            uint16_t remaining = rxExpectedLen - rxCollectedLen;
            uint16_t take = (len < remaining) ? len : remaining;
            memcpy(rxBuf + rxCollectedLen, data, take);
            rxCollectedLen += take;

            if (rxCollectedLen >= rxExpectedLen) {
                #ifdef __DEBUG_FRAME
                Serial.println("[BLE] RX: Frame reassembled. Dispatching...");
                #endif
                handleFrame(rxBuf, rxExpectedLen);
                rxCollecting = false;
            } else {
                #ifdef __DEBUG_FRAME
                Serial.printf("[BLE] RX: Fragment received. Waiting for %u more bytes...\n", rxExpectedLen - rxCollectedLen);
                #endif
            }
        }
    }
};

// ---------------------------------------------------------------------
// Protocol dispatch
// ---------------------------------------------------------------------
static void handleFrame(const uint8_t* frame, uint16_t len) {
    if (len < 4) return;

    uint8_t id   = frame[0];
    uint8_t func = frame[1];

    if (id != DEVICE_ID) {
        #ifdef __DEBUG_FRAME
        Serial.printf("[BLE] RX: Mismatched DEVICE_ID (got %u, expect %u)\n", id, DEVICE_ID);
        #endif
        return;
    }

    uint16_t crcCalculated = calculateModbusCRC16((uint8_t*)frame, len - 2);
    uint16_t crcReceived   = ((uint16_t)frame[len - 2] << 8) | frame[len - 1];

    if (crcCalculated != crcReceived) {
        #ifdef __DEBUG_FRAME
        Serial.printf("[BLE] RX: CRC mismatch! Calc: 0x%04X, Recv: 0x%04X\n", crcCalculated, crcReceived);
        #endif
        return;
    }

    // #ifdef __DEBUG
    // Serial.printf("[BLE] RX: Valid frame. Func: 0x%02X\n", func);
    // #endif

    uint8_t outBuf[PROTOCOL_MAX_FRAME];
    uint16_t outLen = 0;

    switch (func) {
        case READ_HOLD_REG: {
            if (len < 8) return;
            uint16_t start = ((uint16_t)frame[2] << 8) | frame[3];
            uint16_t qty   = ((uint16_t)frame[4] << 8) | frame[5];
            if ((uint32_t)start + qty > HOLD_REG_SIZE) return;
            outLen = buildResponseReg(id, func, start, qty, &u16_hold[start], outBuf, sizeof(outBuf));
            break;
        }
        case READ_INPUT_REG: {
            if (len < 8) return;
            uint16_t start = ((uint16_t)frame[2] << 8) | frame[3];
            uint16_t qty   = ((uint16_t)frame[4] << 8) | frame[5];
            if ((uint32_t)start + qty > INPUT_REG_SIZE) return;
            outLen = buildResponseReg(id, func, start, qty, &u16_input[start], outBuf, sizeof(outBuf));
            break;
        }
        case WRITE_SINGLE_REG: {
            if (len < 8) return;
            uint16_t addr = ((uint16_t)frame[2] << 8) | frame[3];
            uint16_t data = ((uint16_t)frame[4] << 8) | frame[5];
            if (addr >= HOLD_REG_SIZE) return;
            u16_hold[addr] = acceptHoldWrite(addr, data, u16_hold[addr]);
            onHoldingRegistersWritten(addr, 1);
            // Echo what is stored, so a rejected value is visible to the client
            outLen = buildResponseWriteSingle(id, func, addr, u16_hold[addr], outBuf, sizeof(outBuf));
            break;
        }
                case WRITE_MULTI_REG: {
            if (len < 8) {
                #ifdef __DEBUG_WRITE
                Serial.printf("[BLE] WRITE_MULTI dropped: len < 8 (len=%d)\n", len);
                #endif
                return;
            }

            uint16_t start = ((uint16_t)frame[2] << 8) | frame[3];
            uint16_t qty   = ((uint16_t)frame[4] << 8) | frame[5];

            // 🔥 เพิ่มบรรทัดนี้: อ่าน Byte Count (แต่ไม่จำเป็นต้องใช้ถ้าเราเชื่อ Qty)
            // uint8_t byteCount = frame[6];

            #ifdef __DEBUG_WRITE
            Serial.printf("[BLE] WRITE_MULTI received: start=%d, qty=%d, len=%d\n", start, qty, len);
            #endif

            if ((uint32_t)start + qty > HOLD_REG_SIZE) {
                #ifdef __DEBUG_WRITE
                Serial.printf("[BLE] WRITE_MULTI dropped: start+qty (%d) > HOLD_REG_SIZE (%d)\n",
                              start + qty, HOLD_REG_SIZE);
                #endif
                return;
            }

            // 🔥 แก้ไขตรงนี้: เปลี่ยนจาก index = 6 เป็น index = 7 เพื่อข้าม Byte Count
            uint16_t index = 7;
            uint16_t writtenCount = 0;

            for (uint16_t i = 0; i < qty; i++) {
                // ตรวจสอบว่าข้อมูลยังอยู่ในเฟรมไหม (หักลบ Header 1 + CRC 2 ออก)
                if (index + 1 >= len - 2) {
                    #ifdef __DEBUG_WRITE
                    Serial.printf("[BLE] WRITE_MULTI break early at i=%d\n", i);
                    #endif
                    break;
                }

                uint16_t value = ((uint16_t)frame[index] << 8) | frame[index + 1];
                u16_hold[start + i] = acceptHoldWrite(start + i, value, u16_hold[start + i]);

                index += 2;
                writtenCount++;
            }

            #ifdef __DEBUG_WRITE
            Serial.printf("[BLE] Calling onHoldingRegistersWritten(%d, %d) - Written: %d\n", start, qty, writtenCount);
            #endif

            onHoldingRegistersWritten(start, qty);
            outLen = buildResponseWriteMulti(id, func, start, qty, outBuf, sizeof(outBuf));
            break;
        }
        case WRITE_BIT_MASK: {
            if (len < 8) return;
            uint16_t addr   = ((uint16_t)frame[2] << 8) | frame[3];
            uint8_t  bitPos = frame[4];
            uint8_t  bitVal = frame[5];
            if (addr >= HOLD_REG_SIZE || bitPos > 15) return;
            uint16_t value = u16_hold[addr];
            if (bitVal) value |= (1 << bitPos);
            else        value &= ~(1 << bitPos);
            u16_hold[addr] = acceptHoldWrite(addr, value, u16_hold[addr]);
            onHoldingRegistersWritten(addr, 1);
            outLen = buildResponseWriteBit(id, func, addr, u16_hold[addr], outBuf, sizeof(outBuf));
            break;
        }
        case TOGGLE_BIT: {
            if (len < 7) return;
            uint16_t addr   = ((uint16_t)frame[2] << 8) | frame[3];
            uint8_t  bitPos = frame[4];
            if (addr >= HOLD_REG_SIZE || bitPos > 15) return;
            u16_hold[addr] = acceptHoldWrite(addr, u16_hold[addr] ^ (1 << bitPos), u16_hold[addr]);
            onHoldingRegistersWritten(addr, 1);
            outLen = buildResponseWriteBit(id, func, addr, u16_hold[addr], outBuf, sizeof(outBuf));
            break;
        }
        case WRITE_SINGLE_INP: {
            if (len < 8) return;
            uint16_t addr = ((uint16_t)frame[2] << 8) | frame[3];
            uint16_t data = ((uint16_t)frame[4] << 8) | frame[5];
            if (addr >= INPUT_REG_SIZE) return;
            u16_input[addr] = data;
            outLen = buildResponseWriteSingle(id, func, addr, data, outBuf, sizeof(outBuf));
            break;
        }
        case PING: {
            uint16_t data = ((uint16_t)frame[2] << 8) | frame[3];
            if (data == 0xFFFF) {
                outLen = buildResponseWriteSingle(id, func, 0, 0xFFFF, outBuf, sizeof(outBuf));
            }
            break;
        }
        case RESTART: {
            if (len >= 3 && frame[2] == 0xFF) {
                notifyFrame(frame, len);
                delay(100);
                ESP.restart();
            }
            return;
        }

        case OTA_CHALLENGE: {
            // Frame: [ID(1)][FUNC(1)][KEY_ID(8)][CRC(2)]
            if (len != 4 + OTA_KEY_ID_SIZE) return;
            uint8_t challenge[OTA_CHALLENGE_SIZE];
            {
                std::lock_guard<std::mutex> lock(otaMutex);
                otaAuthChallenge(&frame[2], challenge);
            }
            outLen = buildResponseBytes(id, func, challenge, sizeof(challenge), outBuf, sizeof(outBuf));
            break;
        }
        case OTA_ENROLL: {
            // Frame: [ID(1)][FUNC(1)][PUBLIC_KEY(65)][CRC(2)]. The final answer comes from serviceOta().
            std::lock_guard<std::mutex> lock(otaMutex);
            bool waiting = otaAuthRequestEnroll(&frame[2], len - 4, millis());
            outLen = buildResponseWriteSingle(id, func, 0, waiting ? OTA_ENROLL_PRESS_BUTTON : OTA_ENROLL_REFUSED,
                                              outBuf, sizeof(outBuf));
            break;
        }
        case OTA_START: {
            // Frame: [ID(1)][FUNC(1)][SIZE(4)][SHA256(32)][SIGNATURE(64)][CRC(2)]
            // The unsigned frame of older apps is refused here, before anything is touched.
            std::lock_guard<std::mutex> lock(otaMutex);
            if (otaAuthRequestStart(&frame[2], len - 4)) return;    // answered by serviceOta()
            outLen = buildResponseWriteSingle(id, func, 0, 0, outBuf, sizeof(outBuf));
            break;
        }
        case OTA_DATA: {
            // Frame: [ID(1)][FUNC(1)][DATA(N)][CRC(2)]
            std::lock_guard<std::mutex> lock(otaMutex);
            if (getOtaState() != OTA_RECEIVING) return;
            if (!otaWriteChunk(&frame[2], len - 4)) {
                // Write failed -> abort and notify
                otaAbort();
                outLen = buildResponseWriteSingle(id, func, 0, 0, outBuf, sizeof(outBuf));
            }
            // No ACK on success — fire-and-forget for speed
            break;
        }
        case OTA_END: {
            bool success;
            {
                std::lock_guard<std::mutex> lock(otaMutex);
                if (getOtaState() != OTA_RECEIVING) return;
                success = otaEnd();
            }
            outLen = buildResponseWriteSingle(id, func, 0, success ? 1 : 0, outBuf, sizeof(outBuf));
            notifyFrame(outBuf, outLen);
            if (success) {
                delay(500);
                ESP.restart();
            }
            return;
        }
        case OTA_ABORT: {
            std::lock_guard<std::mutex> lock(otaMutex);
            otaAbort();
            otaAuthReset();
            outLen = buildResponseWriteSingle(id, func, 0, 1, outBuf, sizeof(outBuf));
            break;
        }

        default:
            #ifdef __DEBUG
            // Serial.printf("[BLE] RX: Unknown function code 0x%02X\n", func);
            #endif
            return;
    }

    if (outLen > 0) {
        #ifdef __DEBUG
        // Serial.printf("[BLE] TX: Sending response (%u bytes)\n", outLen);
        #endif
        notifyFrame(outBuf, outLen);
    }
}

static void notifyOtaResult(uint8_t func, uint16_t value) {
    uint8_t outBuf[8];
    notifyFrame(outBuf, buildResponseWriteSingle(DEVICE_ID, func, 0, value, outBuf, sizeof(outBuf)));
}

// The slow parts of the OTA check. Runs in loop(): verifying a signature needs more time and stack
// than a BLE callback should use.
static void serviceOta() {
    bool decided;
    uint8_t result = OTA_ENROLL_REFUSED;
    bool pressed = digitalRead(BOOT_BUTTON_PIN) == LOW;
    {
        std::lock_guard<std::mutex> lock(otaMutex);
        decided = otaAuthPollButton(pressed, millis(), result);
    }
    if (decided) notifyOtaResult(OTA_ENROLL, result);

    static OtaStartRequest request;
    {
        std::lock_guard<std::mutex> lock(otaMutex);
        if (!otaAuthTakeStart(request)) return;
    }
    bool ok = otaAuthVerify(request);
    {
        std::lock_guard<std::mutex> lock(otaMutex);
        if (request.session != otaAuthSession()) return;    // client left or cancelled meanwhile
        if (ok) {
            otaAbort();
            ok = otaStart(request.size, request.hash);
            if (ok) stopAllAnimations();
        }
    }
    notifyOtaResult(OTA_START, ok ? 1 : 0);
}

// ---------------------------------------------------------------------
void bleSetup() {
    #ifdef __DEBUG
    Serial.println("[BLE] Initializing NimBLE...");
    #endif

    otaAuthSetup();
    NimBLEDevice::init(BLE_DEVICE_NAME);

    // เปิดใช้งานการจับคู่ (Pairing/Bonding) แบบ Just Works (ไม่ต้องใส่ PIN)
    NimBLEDevice::setSecurityAuth(false, true, true); // mitm=false, bond=true, sc=true
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
    NimBLEDevice::setMTU(247); // preferred/max MTU we'll offer to negotiate up to

    pServer = NimBLEDevice::createServer();
    pServer->setCallbacks(new ServerCallbacks());

    NimBLEService* pService = pServer->createService(BLE_SERVICE_UUID);

    pCharWrite = pService->createCharacteristic(
        BLE_CHAR_WRITE_UUID,
        NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR
    );
    pCharWrite->setCallbacks(new WriteCallbacks());

    pCharNotify = pService->createCharacteristic(
        BLE_CHAR_NOTIFY_UUID,
        NIMBLE_PROPERTY::NOTIFY
    );

    pService->start();

    NimBLEAdvertising* pAdvertising = NimBLEDevice::getAdvertising();
    pAdvertising->addServiceUUID(BLE_SERVICE_UUID);
    pAdvertising->setScanResponse(true);
    pAdvertising->setMinInterval(0x20); // 20ms
    pAdvertising->setMaxInterval(0x40); // 40ms
    NimBLEDevice::startAdvertising();

    #ifdef __DEBUG
    Serial.printf("[BLE] Advertising started: %s\n", BLE_DEVICE_NAME);
    #endif
}

void bleLoop() {
    serviceOta();

    if (rxCollecting && (millis() - rxLastActivityMs > RX_REASSEMBLY_TIMEOUT_MS)) {
        #ifdef __DEBUG
        Serial.println("[BLE] RX: Fragment timeout. Dropping partial frame.");
        #endif
        rxCollecting = false;
    }

    // Safety net: startAdvertising() in onDisconnect can fail, which would leave the device
    // unreachable until the next reset.
    if (pServer->getConnectedCount() > 0 || NimBLEDevice::getAdvertising()->isAdvertising()) {
        idleSinceMs = millis();
    } else if (millis() - idleSinceMs > ADV_RESTART_DELAY_MS) {
        idleSinceMs = millis();
        NimBLEDevice::startAdvertising();
    }
}

bool bleIsConnected() {
    return connected;
}
