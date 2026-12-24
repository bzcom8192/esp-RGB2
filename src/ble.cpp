#include "ble.h"
#include <NimBLEDevice.h>
#include <string.h>
#include "credentials.h"
#include "variable.h"
#include "protocol.h"
#include "ota_ble.h"

// Force debug logs for BLE transport
// #define __DEBUG
// #define __DEBUG_FRAME

// ---------------------------------------------------------------------
// Wire framing for BLE writes/notifies
// ---------------------------------------------------------------------
static NimBLEServer*         pServer       = nullptr;
static NimBLECharacteristic* pCharWrite    = nullptr;
static NimBLECharacteristic* pCharNotify   = nullptr;
static volatile bool connected   = false;       // read by loop()
static uint16_t currentMtu       = 23;      // ATT default until negotiated otherwise
static uint32_t idleSinceMs      = 0;       // since when we are neither connected nor advertising
#define ADV_RESTART_DELAY_MS      1000

// Restart asked for by a client. loop() carries it out, after saving pending settings.
static volatile bool     restartPending = false;
static volatile uint32_t restartAtMs    = 0;

static void requestRestart(uint32_t delayMs) {
    restartAtMs    = millis() + delayMs;    // leaves time for the reply to go out
    restartPending = true;
}

// --- inbound (write) reassembly state, BLE task only ---
static uint8_t  rxBuf[PROTOCOL_MAX_FRAME];
static uint16_t rxExpectedLen    = 0;
static uint16_t rxCollectedLen   = 0;
static bool     rxCollecting     = false;
static uint32_t rxLastActivityMs = 0;
#define RX_REASSEMBLY_TIMEOUT_MS  2000

static void handleFrame(const uint8_t* frame, uint16_t len);

static bool crcOk(const uint8_t* frame, uint16_t len) {
    uint16_t received = ((uint16_t)frame[len - 2] << 8) | frame[len - 1];
    return calculateModbusCRC16((uint8_t*)frame, len - 2) == received;
}

// A write that is a whole valid frame by itself, length prefix included
static bool isCompleteFrame(const uint8_t* data, uint16_t len) {
    return len >= 5 && data[0] == len - 1 && data[1] == DEVICE_ID && crcOk(data + 1, len - 1);
}

// ---------------------------------------------------------------------
// Outbound chunked notify
// ---------------------------------------------------------------------
static void notifyFrame(const uint8_t* frame, uint16_t len) {
    if (!pCharNotify || !connected) return;
    if (len == 0 || len > 255) return;

    uint16_t maxPayload = (currentMtu >= 23) ? (currentMtu - 3) : 20;
    uint8_t chunk[244];     // payload of the MTU we offer (247)
    if (maxPayload > sizeof(chunk)) maxPayload = sizeof(chunk);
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
        otaAbort();         // a half-finished update must not block the next one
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

        // The rest of a frame that never came must not be glued to the next one
        uint32_t nowMs = millis();
        if (rxCollecting && nowMs - rxLastActivityMs > RX_REASSEMBLY_TIMEOUT_MS) rxCollecting = false;
        rxLastActivityMs = nowMs;
        // Part of the previous frame got lost: do not let it swallow this one
        if (rxCollecting && isCompleteFrame(data, len)) rxCollecting = false;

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
// False if the value was rejected; that changes nothing.
static bool storeHold(uint16_t addr, uint16_t value) {
    if (!acceptHoldWrite(addr, value)) return false;
    u16_hold[addr] = value;
    onHoldingRegistersWritten(addr, 1);
    return true;
}

static void handleFrame(const uint8_t* frame, uint16_t len) {
    if (len < 4) return;
    if (restartPending) return;     // e.g. a new update must not overwrite the one just activated

    uint8_t id   = frame[0];
    uint8_t func = frame[1];

    if (id != DEVICE_ID) {
        #ifdef __DEBUG_FRAME
        Serial.printf("[BLE] RX: Mismatched DEVICE_ID (got %u, expect %u)\n", id, DEVICE_ID);
        #endif
        return;
    }

    if (!crcOk(frame, len)) {
        #ifdef __DEBUG_FRAME
        Serial.println("[BLE] RX: CRC mismatch!");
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
            if (qty > PROTOCOL_MAX_READ_REGS) qty = PROTOCOL_MAX_READ_REGS;     // the reply says how many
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
            storeHold(addr, data);
            // Echo what is stored, so a rejected value is visible to the client
            outLen = buildResponseWriteSingle(id, func, addr, u16_hold[addr], outBuf, sizeof(outBuf));
            break;
        }
        case WRITE_MULTI_REG: {
            // Frame: [ID][FUNC][START(2)][QTY(2)][BYTECOUNT(1)][DATA(2*QTY)][CRC(2)]
            if (len < 9) return;
            uint16_t start = ((uint16_t)frame[2] << 8) | frame[3];
            uint16_t qty   = ((uint16_t)frame[4] << 8) | frame[5];
            if ((uint32_t)start + qty > HOLD_REG_SIZE) return;

            // Store and report only the values that are really in the frame
            uint16_t present = (len - 9) / 2;
            if (qty > present) qty = present;
            if (qty == 0) return;
            uint16_t stored = 0;
            for (uint16_t i = 0; i < qty; i++) {
                uint16_t value = ((uint16_t)frame[7 + i * 2] << 8) | frame[8 + i * 2];
                stored += storeHold(start + i, value);
            }
            outLen = buildResponseWriteMulti(id, func, start, stored, outBuf, sizeof(outBuf));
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
            storeHold(addr, value);
            outLen = buildResponseWriteBit(id, func, addr, u16_hold[addr], outBuf, sizeof(outBuf));
            break;
        }
        case TOGGLE_BIT: {
            if (len < 7) return;
            uint16_t addr   = ((uint16_t)frame[2] << 8) | frame[3];
            uint8_t  bitPos = frame[4];
            if (addr >= HOLD_REG_SIZE || bitPos > 15) return;
            storeHold(addr, u16_hold[addr] ^ (1 << bitPos));
            outLen = buildResponseWriteBit(id, func, addr, u16_hold[addr], outBuf, sizeof(outBuf));
            break;
        }
        case PING: {
            if (len < 6) return;
            uint16_t data = ((uint16_t)frame[2] << 8) | frame[3];
            if (data == 0xFFFF) {
                outLen = buildResponseWriteSingle(id, func, 0, 0xFFFF, outBuf, sizeof(outBuf));
            }
            break;
        }
        case RESTART: {
            if (len >= 5 && frame[2] == 0xFF) {
                notifyFrame(frame, len);
                requestRestart(100);
            }
            return;
        }

        case OTA_START: {
            // Frame: [ID(1)][FUNC(1)][SIZE(4)][CRC(2)] = 8 bytes
            if (len < 8) return;
            uint32_t size = ((uint32_t)frame[2] << 24) | ((uint32_t)frame[3] << 16) |
                            ((uint32_t)frame[4] << 8)  | frame[5];

            if (getOtaState() != OTA_IDLE) {
                otaAbort();
            }
            bool success = otaStart(size);
            outLen = buildResponseWriteSingle(id, func, 0, success ? 1 : 0, outBuf, sizeof(outBuf));
            break;
        }
        case OTA_DATA: {
            if (getOtaState() != OTA_RECEIVING) return;
            // Frame: [ID(1)][FUNC(1)][DATA(N)][CRC(2)]
            if (len < 4) return;
            uint16_t dataLen = len - 4;
            bool success = otaWriteChunk(&frame[2], dataLen);
            if (!success) {
                // Write failed -> abort and notify
                otaAbort();
                outLen = buildResponseWriteSingle(id, func, 0, 0, outBuf, sizeof(outBuf));
            }
            // No ACK on success — fire-and-forget for speed
            break;
        }
        case OTA_END: {
            if (getOtaState() != OTA_RECEIVING) return;
            bool success = otaEnd();
            outLen = buildResponseWriteSingle(id, func, 0, success ? 1 : 0, outBuf, sizeof(outBuf));
            if (success) requestRestart(500);   // before the reply, so loop() never sees a gap
            break;
        }
        case OTA_ABORT: {
            otaAbort();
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

// ---------------------------------------------------------------------
void bleSetup() {
    #ifdef __DEBUG
    Serial.println("[BLE] Initializing NimBLE...");
    #endif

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
    // Safety net: startAdvertising() in onDisconnect can fail, which would leave the device
    // unreachable until the next reset.
    if (bleIsUp()) {
        idleSinceMs = millis();
    } else if (millis() - idleSinceMs > ADV_RESTART_DELAY_MS) {
        idleSinceMs = millis();
        NimBLEDevice::startAdvertising();
    }
}

bool bleIsConnected() {
    return connected;
}

bool bleIsUp() {
    return pServer->getConnectedCount() > 0 || NimBLEDevice::getAdvertising()->isAdvertising();
}

bool bleRestartPending() {
    return restartPending;
}

bool bleRestartDue() {
    return restartPending && (int32_t)(millis() - restartAtMs) >= 0;
}
