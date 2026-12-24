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
#define INPUT_PULLUP 5
#define constrain(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))
extern uint32_t fakeMillis;
inline uint32_t millis() { return fakeMillis; }
inline void delay(uint32_t) {}
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
extern bool bootPressed;     // the BOOT button on GPIO9, active-LOW
inline int digitalRead(int pin) { return pin == 9 && !bootPressed; }
inline void randomSeed(uint32_t) {}
inline uint32_t esp_random() { return 4; }
inline void esp_fill_random(void* out, size_t len) {     // different every time, like the real one
    static uint8_t next = 0;
    for (size_t i = 0; i < len; i++) ((uint8_t*)out)[i] = ++next;
}
inline long map(long x, long a, long b, long c, long d) { return (x - a) * (d - c) / (b - a) + c; }
struct FakeEsp { int restarts = 0; void restart() { restarts++; } };
extern FakeEsp ESP;
struct FakeSerial {
    void begin(int) {}
    void println(const char*) {}
    template <typename... A> void printf(const char*, A...) {}
};
extern FakeSerial Serial;
