// Follows updateLength()/setPixelColor() of the vendored 1.12.0 library. `wire` is what the
// physical strip shows: show() only reaches the first numPixels() LEDs, the rest keep their colour.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#define NEO_GRB 0
#define NEO_KHZ800 0
extern uint32_t wire[400];
extern int failAllocations;
struct Adafruit_NeoPixel {
    uint32_t* pixels = nullptr;
    uint16_t count = 0;
    Adafruit_NeoPixel(uint16_t n, int, int) { updateLength(n); }
    ~Adafruit_NeoPixel() { free(pixels); }
    void updateLength(uint16_t n) {
        free(pixels);
        pixels = failAllocations > 0 ? (failAllocations--, nullptr) : (uint32_t*)calloc(n, 4);
        count = pixels ? n : 0;
    }
    void begin() {}
    void setBrightness(uint8_t) {}
    void clear() { if (pixels) memset(pixels, 0, count * 4); }
    void show() { for (int i = 0; i < count; i++) wire[i] = pixels[i]; }
    uint16_t numPixels() const { return count; }
    uint32_t getPixelColor(uint16_t i) const { return i < count ? pixels[i] : 0; }
    void setPixelColor(uint16_t i, uint32_t c) { if (i < count) pixels[i] = c; }
    void setPixelColor(uint16_t i, uint8_t r, uint8_t g, uint8_t b) { setPixelColor(i, Color(r, g, b)); }
    static uint32_t Color(uint8_t r, uint8_t g, uint8_t b) { return (uint32_t)r << 16 | (uint32_t)g << 8 | b; }
};
