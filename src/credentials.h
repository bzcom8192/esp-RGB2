#ifndef __CREDENTIAL_H__
#define __CREDENTIAL_H__

#include "Arduino.h"

#ifndef DEVICE_ID
#define DEVICE_ID               1
#endif

// BLE identity
#define BLE_DEVICE_NAME          "LED-Strip-01"

// Custom 128-bit UUIDs (randomly generated, keep consistent with the mobile app)
#define BLE_SERVICE_UUID         "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
#define BLE_CHAR_WRITE_UUID      "6e400002-b5a3-f393-e0a9-e50e24dcca9e"   // App -> device (write / write-no-response)
#define BLE_CHAR_NOTIFY_UUID     "6e400003-b5a3-f393-e0a9-e50e24dcca9e"   // Device -> app (notify)

#endif // __CREDENTIAL_H__
