#ifndef __PROTOCOL_H__
#define __PROTOCOL_H__

#include <Arduino.h>

// Max frame we ever need to build/parse: header(6) + HOLD_REG_SIZE*2 + crc(2), rounded up.
#define PROTOCOL_MAX_FRAME       256

uint16_t calculateModbusCRC16(uint8_t* buffer, uint16_t length);

// ---- Frame builders -------------------------------------------------
// All functions write into outBuf (caller-owned, >= PROTOCOL_MAX_FRAME)
// and return the frame length in bytes, or 0 if outBufSize was too small.
// These do NOT perform any I/O; ble.cpp hands the result to the notify
// characteristic (chunking it if needed).

uint16_t buildResponseReg(uint8_t id, uint8_t func, uint16_t start, uint16_t quantity,
                           const uint16_t* data, uint8_t* outBuf, uint16_t outBufSize);

uint16_t buildResponseWriteSingle(uint8_t id, uint8_t func, uint16_t addr, uint16_t data,
                                   uint8_t* outBuf, uint16_t outBufSize);

uint16_t buildResponseWriteMulti(uint8_t id, uint8_t func, uint16_t start, uint16_t quantity,
                                  uint8_t* outBuf, uint16_t outBufSize);

uint16_t buildResponseWriteBit(uint8_t id, uint8_t func, uint16_t addr, uint16_t data,
                                uint8_t* outBuf, uint16_t outBufSize);

// ID + FUNC + `data` as it is + CRC
uint16_t buildResponseBytes(uint8_t id, uint8_t func, const uint8_t* data, uint16_t dataLen,
                            uint8_t* outBuf, uint16_t outBufSize);

uint16_t buildHeartbeat(uint8_t id, uint8_t* outBuf, uint16_t outBufSize);


// ---- Function codes ---------------------------------------------------
#define                 READ_COILS                          0x01
#define                 READ_DIS_INPUT                      0x02
#define                 READ_HOLD_REG                        0x03
#define                 READ_INPUT_REG                       0x04
#define                 WRITE_SINGLE_COIL                    0x05
#define                 WRITE_SINGLE_REG                     0x06
#define                 WRITE_MULTI_COIL                     0x0F
#define                 WRITE_MULTI_REG                      0x10
#define                 WRITE_SINGLE_INP                     0x31        // Custom: write single input register
#define                 WRITE_MULTI_INP                      0x32        // Custom: write multiple input registers
#define                 WRITE_BIT_MASK                       0x33        // Custom: set/clear one bit in a register
#define                 TOGGLE_BIT                            0x34        // Custom: toggle one bit in a register
#define                 HEARTBEAT                             0xFD        // Custom: heartbeat
#define                 PING                                  0xFE        // Custom: ping
#define                 RESTART                               0xFF        // Custom: restart
#define                 OTA_START                           0x80        // เริ่มต้น (ขนาดไฟล์ + SHA-256 + ลายเซ็น)
#define                 OTA_DATA                            0x81        // ส่งข้อมูล Chunk
#define                 OTA_END                             0x82        // จบกระบวนการและตรวจสอบ
#define                 OTA_ABORT                           0x83        // ยกเลิกกลางคัน
#define                 OTA_CHALLENGE                       0x84        // ขอ nonce และถามว่าเครื่องนี้ได้รับอนุญาตหรือยัง
#define                 OTA_ENROLL                          0x85        // ขออนุญาต (ต้องกดปุ่ม BOOT บนบอร์ดยืนยัน)

#endif // __PROTOCOL_H__
