#ifndef __LED_CONFIG_H__
#define __LED_CONFIG_H__

// Holding-register rules that do not depend on Arduino, so they can be tested on a PC
// (see test/host/).

#include <stddef.h>
#include <stdint.h>

// Keep in sync with LedCount in the Android app (LedProtocol.kt).
#define LED_COUNT_MIN       1
#define LED_COUNT_MAX       300
#define LED_COUNT_DEFAULT   120     // the fixed count used before the register existed

#define REG_LED_COUNT       18
#define REG_CUSTOM_PIXELS   32      // two registers per pixel

// Smallest saved blob worth loading: the original 16-register map.
#define HOLD_BLOB_MIN_BYTES 32

static inline bool ledCountValid(uint16_t count) {
    return count >= LED_COUNT_MIN && count <= LED_COUNT_MAX;
}

// Value to store when a client writes `value` to register `addr`. An LED count outside the
// range is rejected by keeping the current one.
static inline uint16_t acceptHoldWrite(uint16_t addr, uint16_t value, uint16_t current) {
    if (addr == REG_LED_COUNT && !ledCountValid(value)) return current;
    return value;
}

static inline void setHoldDefaults(uint16_t* hold, size_t count) {
    for (size_t i = 0; i < count; i++) hold[i] = 0;
    hold[2]  = 30;      // frameInterval
    hold[3]  = 100;     // modeDuration
    hold[6]  = 128;     // brightness
    hold[10] = 100;     // audioGain
    hold[14] = 100;     // speedMultMin
    hold[15] = 300;     // speedMultMax
    hold[16] = 10;      // audioBrightMin
    hold[17] = 100;     // audioBrightMax
    hold[REG_LED_COUNT] = LED_COUNT_DEFAULT;
    // Custom pixels start out white
    for (size_t i = 0; i < LED_COUNT_MAX; i++) {
        hold[REG_CUSTOM_PIXELS + i * 2]     = 0x00FF;
        hold[REG_CUSTOM_PIXELS + i * 2 + 1] = 0xFFFF;
    }
}

// Call after setHoldDefaults() and after reading `loadedBytes` of a saved blob over it.
// A shorter blob from older firmware keeps the defaults for the registers it does not have.
static inline void finishHoldLoad(uint16_t* hold, size_t count, size_t loadedBytes) {
    if (loadedBytes < HOLD_BLOB_MIN_BYTES) setHoldDefaults(hold, count);
    if (hold[2] == 0) hold[2] = 30;
    if (hold[6] == 0) hold[6] = 128;
    // Older firmware saved 0 here because the register was unused.
    if (!ledCountValid(hold[REG_LED_COUNT])) hold[REG_LED_COUNT] = LED_COUNT_DEFAULT;
}

#endif // __LED_CONFIG_H__
