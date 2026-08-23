#ifndef __MAIN_H__
#define __MAIN_H__

#include <Arduino.h>

void display(void);
void nextMode(void);

void fxRainbowCycle();
void fxComet();
void fxWaves();
void fxColorWipe();
void fxFastSweep();
void fxDualComet();
void fxMeteorRain();
void fxPulseTrails();
void fxRadar();
void fxSpectrumPhase();
void fxColorMixWaves();
void fxStatic(uint8_t staticIndex);
void fxCustomPixels(float mult);

void loadConfig();
void saveConfig();
void counter();
void stopAllAnimations(void);

float mapFloat(float x, float in_min, float in_max, float out_min, float out_max);

#endif // __MAIN_H__
