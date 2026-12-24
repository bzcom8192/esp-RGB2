#ifndef __MAIN_H__
#define __MAIN_H__

#include <Arduino.h>

void display(void);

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
void fxCustomPixels();

void loadConfig();
bool saveConfig();     // false if the flash write failed
void counter();

#endif // __MAIN_H__
