#ifndef __VARIABLE_H__
#define __VARIABLE_H__

#include "bit_utils.h"
#include "led_config.h"
#include "Arduino.h"

#define HOLD_REG_SIZE       1024
#define INPUT_REG_SIZE      8

extern uint16_t u16_hold[HOLD_REG_SIZE];
extern uint16_t u16_input[INPUT_REG_SIZE];


// ------------------------------------------------------------------
// Holding registers (config, writable via BLE, persisted to NVS)
// ------------------------------------------------------------------
#define         u16_hold_bits0           u16_hold[0]     // system/mode flags (see bit accessors below)
#define         u16_selectedMode         u16_hold[1]     // animation mode, see enum Mode (led_config.h)
#define         u16_frameInterval        u16_hold[2]     // base animation speed (ms)
#define         u16_modeDuration         u16_hold[3]     // auto-cycle duration (x100ms)
#define         u16_colorHigh            u16_hold[4]     // static color 1: R in low byte
#define         u16_colorLow             u16_hold[5]     // static color 1: G (high byte) / B (low byte)
#define         u16_brightness           u16_hold[6]     // strip brightness 0-255
#define         u16_colorHigh2           u16_hold[7]     // static color 2: R in low byte
#define         u16_colorLow2            u16_hold[8]     // static color 2: G (high byte) / B (low byte)
#define         u16_audioModeMask        u16_hold[9]     // bit N = mode N is audio-reactive, see audioMaskCovers()
#define         u16_audioGain            u16_hold[10]    // envelope sensitivity multiplier
#define         u16_audioNoiseFloor      u16_hold[11]    // ADC counts below this are treated as silence
#define         u16_audioAttackMs        u16_hold[12]    // envelope attack time constant (ms)
#define         u16_audioDecayMs         u16_hold[13]    // envelope decay time constant (ms)
#define         u16_speedMultMin         u16_hold[14]    // % of base speed, floor (e.g. 100 = never slower)
#define         u16_speedMultMax         u16_hold[15]    // % of base speed, ceiling (e.g. 400 = up to 4x)
#define         u16_audioBrightMin       u16_hold[16]    // Min Brightness % (0-100) when silent
#define         u16_audioBrightMax       u16_hold[17]    // Max Brightness % (0-100) when loud
#define         u16_ledCount             u16_hold[REG_LED_COUNT]  // number of LEDs, LED_COUNT_MIN..MAX (led_config.h)
// #define                               u16_hold[32]    // start of custom pixel high0
// #define                               u16_hold[33]    // start of custom pixel low0
// #define                               u16_hold[630]   // custom pixel high299 (last one used, LED_COUNT_MAX)
// #define                               u16_hold[631]   // custom pixel low299


// ------------------------------------------------------------------
// Input registers (read-only status, readable via BLE). Written by loop() only, except
// bleConnStatus: a read-modify-write from two tasks could lose a flag.
// ------------------------------------------------------------------
#define         u16_activeMode           u16_input[0]    // mode actually running now (may differ from selectedMode if auto-cycling)
#define         u16_uptimeLow            u16_input[1]
#define         u16_uptimeHigh           u16_input[2]
#define         u16_bleConnStatus        u16_input[3]    // 0 = no client, 1 = connected
#define         u16_audioLevelRaw        u16_input[4]    // current smoothed envelope value (debug/tuning)
#define         u16_input_bits0          u16_input[5]    // status flags (see bit accessors below)
#define         u16_modeCount            u16_input[6]    // number of modes this firmware has; 0 = 0.1.1 or older (14 modes)


// ------------------------------------------------------------------
// Bit accessors
// ------------------------------------------------------------------
DEFINE_BIT_ACCESSOR(manualMode,   u16_hold_bits0,  0)     // 1 = selectedMode is forced, 0 = auto-cycle
DEFINE_BIT_ACCESSOR(audioEnable,  u16_hold_bits0,  1)     // 1 = audio-reactive speed feature enabled globally

DEFINE_BIT_ACCESSOR(audioGate,    u16_input_bits0, 0)     // 1 = software gate detects sound (envelope > noise floor)
DEFINE_BIT_ACCESSOR(otaUpdating,  u16_input_bits0, 1)     // 1 = firmware update running, animations paused

#endif // __VARIABLE_H__
