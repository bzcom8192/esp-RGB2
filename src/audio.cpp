#include "audio.h"
#include "variable.h"
#include <math.h>

#define __DEBUG

// --- tuning that isn't exposed as a register ---
#define AUDIO_SAMPLE_INTERVAL_MS   5        // ~200 Hz envelope sampling
#define AUDIO_GATE_HOLD_MS         300      // keep "sound present" latched this long after envelope drops
#define ADC_MAX_COUNTS             4095.0f  // 12-bit ADC

static uint32_t lastSampleMs = 0;
static uint32_t lastGateActiveMs = 0;
static float envelope = 0.0f;

// 🔥 ตัวแปรสำหรับควบคุมการพิมพ์ Debug ไม่ให้ถี่เกินไป
static uint32_t lastAudioDebugMs = 0;

void audioInit() {
    analogReadResolution(12);
    lastSampleMs = millis();
    lastGateActiveMs = 0;
    lastAudioDebugMs = 0;
    envelope = 0.0f;
}

void audioUpdate() {
    uint32_t now = millis();
    if (now - lastSampleMs < AUDIO_SAMPLE_INTERVAL_MS) {
        return;
    }

    float dtMs = (float)(now - lastSampleMs);
    lastSampleMs = now;

    // 1. Raw sample
    int raw = analogRead(PIN_AUDIO_ENVELOPE_ADC);

    // 2. One-pole smoothing with independent attack/decay time constants
    uint16_t attackMs = u16_audioAttackMs ? u16_audioAttackMs : 1;
    uint16_t decayMs  = u16_audioDecayMs  ? u16_audioDecayMs  : 1;
    float tau = (raw > envelope) ? attackMs : decayMs;
    float alpha = 1.0f - expf(-dtMs / tau);
    envelope += alpha * ((float)raw - envelope);

    u16_audioLevelRaw = (uint16_t)envelope;

    // 3. SOFTWARE GATE: Check if envelope is significantly above noise floor
    float noiseFloor = (float)u16_audioNoiseFloor;
    if (envelope > (noiseFloor + 50.0f)) {
        lastGateActiveMs = now;
    }

    bool gateActive = (now - lastGateActiveMs) < AUDIO_GATE_HOLD_MS;
    set_audioGate(gateActive);

    // 🔥 DEBUG: พิมพ์ค่าออกมาเฉพาะตอน Gate เปิด (มีเสียง) และพิมพ์ไม่เกิน 1 ครั้งต่อวินาที
    // #ifdef __DEBUG
    // if (gateActive && get_audioEnable() && (now - lastAudioDebugMs > 1000)) {
    //     lastAudioDebugMs = now;

    //     float level = envelope - noiseFloor;
    //     if (level < 0.0f) level = 0.0f;

    //     float range = ADC_MAX_COUNTS - noiseFloor;
    //     if (range < 1.0f) range = 1.0f;

    //     float ratio = level / range;
    //     float gain = (u16_audioGain > 0) ? (u16_audioGain / 100.0f) : 1.0f;
    //     ratio *= gain;
    //     if (ratio > 1.0f) ratio = 1.0f;

    //     float minPct = u16_speedMultMin > 0 ? u16_speedMultMin : 100;
    //     float maxPct = u16_speedMultMax > 0 ? u16_speedMultMax : 100;
    //     if (maxPct < minPct) maxPct = minPct;

    //     float pct = minPct + ratio * (maxPct - minPct);
    //     float finalSpeed = pct / 100.0f;

    //     Serial.printf("[AUDIO_DEBUG] Env: %5.1f | NF: %4.0f | Level: %5.1f | Ratio: %.2f | Gain: %.2fx | Speed: %.2fx (Min:%.0f%%, Max:%.0f%%)\n",
    //                   envelope, noiseFloor, level, ratio, gain, finalSpeed, minPct, maxPct);
    // }
    // #endif
}

float audioGetSpeedMultiplier(uint8_t currentMode) {
    if (!get_audioEnable()) {
        // #ifdef __DEBUG
        // Serial.printf("get_audioEnable: %u\n", get_audioEnable());
        // #endif
        return 1.0f;
    }
    // if (!isAudioReactiveForMode(currentMode)) {
    //     // #ifdef __DEBUG
    //     // Serial.printf("isAudioReactiveForMode: %u\n", isAudioReactiveForMode(currentMode));
    //     // #endif
    //     return 1.0f;
    // }
    if (!get_audioGate()) {
        // #ifdef __DEBUG
        // Serial.printf("get_audioGate: %u\n", get_audioGate());
        // #endif
        return 1.0f;   // no sound -> back to normal speed
    }

    // การคำนวณเดียวกันกับใน Debug ด้านบน เพื่อให้แน่ใจว่าค่าตรงกัน
    float noiseFloor = (float)u16_audioNoiseFloor;
    float level = envelope - noiseFloor;
    if (level < 0.0f) level = 0.0f;

    float range = ADC_MAX_COUNTS - noiseFloor;
    if (range < 1.0f) range = 1.0f;

    float ratio = level / range;
    float gain = (u16_audioGain > 0) ? (u16_audioGain / 100.0f) : 1.0f;
    ratio *= gain;
    if (ratio > 1.0f) ratio = 1.0f;
    if (ratio < 0.0f) ratio = 0.0f;

    float minPct = u16_speedMultMin > 0 ? u16_speedMultMin : 100;
    float maxPct = u16_speedMultMax > 0 ? u16_speedMultMax : 100;
    if (maxPct < minPct) maxPct = minPct;

    float pct = minPct + ratio * (maxPct - minPct);
    return pct / 100.0f;
}