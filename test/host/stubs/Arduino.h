// Minimal Arduino stand-in for the host tests. Time only moves when a test advances it.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
using std::min;
typedef std::string String;
#define HIGH 1
#define LOW 0
#define OUTPUT 1
#define constrain(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))
extern uint32_t fakeMillis;
inline uint32_t millis() { return fakeMillis; }
inline void delay(uint32_t) {}
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline int digitalRead(int) { return 0; }
extern int fakeAdc;
inline int analogRead(int) { return fakeAdc; }
inline void analogReadResolution(int) {}
inline void randomSeed(uint32_t) {}
inline uint32_t esp_random() { return 4; }
struct FakeEsp { int restarts = 0; void restart() { restarts++; } };
extern FakeEsp ESP;
struct FakeSerial {
    void begin(int) {}
    void println(const char*) {}
    template <typename... A> void printf(const char*, A...) {}
};
extern FakeSerial Serial;
