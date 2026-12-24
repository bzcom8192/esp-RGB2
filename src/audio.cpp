#include "audio.h"
#include "variable.h"
#include <math.h>

// --- tuning that isn't exposed as a register ---
#define AUDIO_SAMPLE_INTERVAL_MS   5        // ~200 Hz envelope sampling
#define AUDIO_GATE_HOLD_MS         300      // keep "sound present" latched this long after envelope drops
#define ADC_MAX_COUNTS             4095.0f  // 12-bit ADC

static uint32_t lastSampleMs = 0;
static uint32_t lastGateActiveMs = 0;
static float envelope = 0.0f;

void audioInit() {
    analogReadResolution(12);
    lastSampleMs = millis();
    lastGateActiveMs = 0;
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
}

float audioGetSpeedMultiplier(uint8_t currentMode) {
    if (!get_audioEnable()) return 1.0f;
    if (!audioMaskCovers(u16_audioModeMask, currentMode)) return 1.0f;
    if (!get_audioGate()) return 1.0f;   // no sound -> back to normal speed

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
