#include "protocol.h"

uint16_t calculateModbusCRC16(uint8_t* buffer, uint16_t length) {
    uint16_t crc = 0xFFFF;

    for (uint16_t i = 0; i < length; i++) {
        crc ^= buffer[i];

        for (uint8_t j = 0; j < 8; j++) {
            if (crc & 0x0001) {
                crc = (crc >> 1) ^ 0xA001;
            } else {
                crc = crc >> 1;
            }
        }
    }

    return ((crc & 0xFF) << 8) | ((crc >> 8) & 0xFF);
}

uint16_t buildResponseReg(uint8_t id, uint8_t func, uint16_t start, uint16_t quantity,
                           const uint16_t* data, uint8_t* outBuf, uint16_t outBufSize) {
    /* ID (1) + FUNC (1) + START (2) + QUANTITY (2) + DATA (2 * QUANTITY) + CRC (2) */
    uint16_t packetSize = 6 + (2 * quantity) + 2;
    if (packetSize > outBufSize) return 0;

    uint16_t index = 0;
    outBuf[index++] = id;
    outBuf[index++] = func;
    outBuf[index++] = (start >> 8) & 0xFF;
    outBuf[index++] = start & 0xFF;
    outBuf[index++] = (quantity >> 8) & 0xFF;
    outBuf[index++] = quantity & 0xFF;
    for (uint16_t i = 0; i < quantity; i++) {
        outBuf[index++] = (data[i] >> 8) & 0xFF;
        outBuf[index++] = data[i] & 0xFF;
    }
    uint16_t crc = calculateModbusCRC16(outBuf, packetSize - 2);
    outBuf[index++] = (crc >> 8) & 0xFF;
    outBuf[index++] = crc & 0xFF;
    return packetSize;
}

uint16_t buildResponseWriteSingle(uint8_t id, uint8_t func, uint16_t addr, uint16_t data,
                                   uint8_t* outBuf, uint16_t outBufSize) {
    /* ID (1) + FUNC (1) + ADDR (2) + DATA (2) + CRC (2) */
    uint16_t packetSize = 8;
    if (packetSize > outBufSize) return 0;

    uint16_t index = 0;
    outBuf[index++] = id;
    outBuf[index++] = func;
    outBuf[index++] = (addr >> 8) & 0xFF;
    outBuf[index++] = addr & 0xFF;
    outBuf[index++] = (data >> 8) & 0xFF;
    outBuf[index++] = data & 0xFF;
    uint16_t crc = calculateModbusCRC16(outBuf, packetSize - 2);
    outBuf[index++] = (crc >> 8) & 0xFF;
    outBuf[index++] = crc & 0xFF;
    return packetSize;
}

uint16_t buildResponseWriteMulti(uint8_t id, uint8_t func, uint16_t start, uint16_t quantity,
                                  uint8_t* outBuf, uint16_t outBufSize) {
    /* ID (1) + FUNC (1) + START (2) + QUANTITY (2) + CRC (2) - no data echoed */
    uint16_t packetSize = 8;
    if (packetSize > outBufSize) return 0;

    uint16_t index = 0;
    outBuf[index++] = id;
    outBuf[index++] = func;
    outBuf[index++] = (start >> 8) & 0xFF;
    outBuf[index++] = start & 0xFF;
    outBuf[index++] = (quantity >> 8) & 0xFF;
    outBuf[index++] = quantity & 0xFF;
    uint16_t crc = calculateModbusCRC16(outBuf, packetSize - 2);
    outBuf[index++] = (crc >> 8) & 0xFF;
    outBuf[index++] = crc & 0xFF;
    return packetSize;
}

uint16_t buildResponseWriteBit(uint8_t id, uint8_t func, uint16_t addr, uint16_t data,
                                uint8_t* outBuf, uint16_t outBufSize) {
    /* ID (1) + FUNC (1) + ADDR (2) + DATA (2, resulting register value) + CRC (2) */
    uint16_t packetSize = 8;
    if (packetSize > outBufSize) return 0;

    uint16_t index = 0;
    outBuf[index++] = id;
    outBuf[index++] = func;
    outBuf[index++] = (addr >> 8) & 0xFF;
    outBuf[index++] = addr & 0xFF;
    outBuf[index++] = (data >> 8) & 0xFF;
    outBuf[index++] = data & 0xFF;
    uint16_t crc = calculateModbusCRC16(outBuf, packetSize - 2);
    outBuf[index++] = (crc >> 8) & 0xFF;
    outBuf[index++] = crc & 0xFF;
    return packetSize;
}

uint16_t buildResponseBytes(uint8_t id, uint8_t func, const uint8_t* data, uint16_t dataLen,
                            uint8_t* outBuf, uint16_t outBufSize) {
    /* ID (1) + FUNC (1) + DATA (dataLen) + CRC (2) */
    uint16_t packetSize = 4 + dataLen;
    if (packetSize > outBufSize) return 0;

    outBuf[0] = id;
    outBuf[1] = func;
    for (uint16_t i = 0; i < dataLen; i++) outBuf[2 + i] = data[i];
    uint16_t crc = calculateModbusCRC16(outBuf, packetSize - 2);
    outBuf[packetSize - 2] = (crc >> 8) & 0xFF;
    outBuf[packetSize - 1] = crc & 0xFF;
    return packetSize;
}

uint16_t buildHeartbeat(uint8_t id, uint8_t* outBuf, uint16_t outBufSize) {
    /* ID (1) + FUNC (1) + CRC (2) */
    uint16_t packetSize = 4;
    if (packetSize > outBufSize) return 0;

    uint16_t index = 0;
    outBuf[index++] = id;
    outBuf[index++] = HEARTBEAT;
    uint16_t crc = calculateModbusCRC16(outBuf, packetSize - 2);
    outBuf[index++] = (crc >> 8) & 0xFF;
    outBuf[index++] = crc & 0xFF;
    return packetSize;
}
