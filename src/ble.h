#ifndef __BLE_H__
#define __BLE_H__

#include <Arduino.h>

void bleSetup();
void bleLoop();               // call every loop(); handles fragment-reassembly timeout

bool bleIsConnected();

// Set by main.cpp after a WRITE_MULTI_REG / WRITE_SINGLE_REG / bit-write touches
// the holding registers, so main.cpp knows to (a) apply side effects like
// strip.setBrightness() and (b) debounce a save to NVS. Declared here so
// ble.cpp can call it directly from the dispatcher without a header cycle.
extern void onHoldingRegistersWritten(uint16_t start, uint16_t quantity);

#endif // __BLE_H__
