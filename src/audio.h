#ifndef __AUDIO_H__
#define __AUDIO_H__
#include <Arduino.h>

// Pin map (ESP32-C3 Super Mini)
#define PIN_AUDIO_ENVELOPE_ADC   0     // ADC1_CH0 - analog envelope from amp/expansion board

void audioInit();
void audioUpdate();
float audioGetSpeedMultiplier(uint8_t currentMode);

#endif // __AUDIO_H__
