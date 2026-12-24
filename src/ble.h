#ifndef __BLE_H__
#define __BLE_H__

#include <Arduino.h>

void bleSetup();
void bleLoop();               // call every loop(); keeps the device advertising

bool bleIsConnected();
bool bleIsUp();               // connected or advertising, i.e. a client can reach the device
bool bleRestartPending();     // a client asked for a restart
bool bleRestartDue();         // ... and its reply has had time to go out

// Set by main.cpp after a WRITE_MULTI_REG / WRITE_SINGLE_REG / bit-write touches
// the holding registers, so main.cpp knows to (a) apply side effects like
// strip.setBrightness() and (b) debounce a save to NVS. Runs on the BLE task.
extern void onHoldingRegistersWritten(uint16_t start, uint16_t quantity);

#endif // __BLE_H__
