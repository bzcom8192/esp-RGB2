// Follows the vendored 1.12.0 library: same buffer layout (3 bytes, GRB) and brightness maths.
// `wire` is what the physical strip shows: show() only reaches the first numPixels() LEDs, the
// rest keep their colour.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#define NEO_GRB 0
#define NEO_KHZ800 0
extern uint32_t wire[400];
extern int failAllocations;
extern int showCount;
struct Adafruit_NeoPixel {
    uint8_t* pixels = nullptr;
    uint16_t count = 0;
    uint8_t brightness = 0;     // value + 1; 0 = no scaling
    Adafruit_NeoPixel(uint16_t n, int, int) { updateLength(n); }
    ~Adafruit_NeoPixel() { free(pixels); }
    void updateLength(uint16_t n) {
        free(pixels);
        pixels = failAllocations > 0 ? (failAllocations--, nullptr) : (uint8_t*)calloc(n, 3);
        count = pixels ? n : 0;
    }
    void begin() {}
    void setBrightness(uint8_t b) {
        uint8_t next = b + 1;
        if (next == brightness) return;
        uint8_t old = brightness - 1;
        uint16_t scale = old == 0 ? 0 : b == 255 ? 65535 / old : (((uint16_t)next << 8) - 1) / old;
        for (int i = 0; i < count * 3; i++) pixels[i] = (pixels[i] * scale) >> 8;
        brightness = next;
    }
    uint8_t getBrightness() const { return brightness - 1; }
    uint8_t* getPixels() const { return pixels; }
    void clear() { if (pixels) memset(pixels, 0, count * 3); }
    void show() {
        showCount++;
        for (int i = 0; i < count; i++) wire[i] = pixels[i * 3 + 1] << 16 | pixels[i * 3] << 8 | pixels[i * 3 + 2];
    }
    uint16_t numPixels() const { return count; }
    uint32_t getPixelColor(uint16_t i) const {
        if (i >= count) return 0;
        const uint8_t* p = &pixels[i * 3];
        if (!brightness) return Color(p[1], p[0], p[2]);
        return ((uint32_t)(p[1] << 8) / brightness) << 16 | ((uint32_t)(p[0] << 8) / brightness) << 8 | (uint32_t)(p[2] << 8) / brightness;
    }
    void setPixelColor(uint16_t i, uint8_t r, uint8_t g, uint8_t b) {
        if (i >= count) return;
        if (brightness) { r = (r * brightness) >> 8; g = (g * brightness) >> 8; b = (b * brightness) >> 8; }
        pixels[i * 3] = g; pixels[i * 3 + 1] = r; pixels[i * 3 + 2] = b;
    }
    void setPixelColor(uint16_t i, uint32_t c) { setPixelColor(i, (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c); }
    static uint32_t Color(uint8_t r, uint8_t g, uint8_t b) { return (uint32_t)r << 16 | (uint32_t)g << 8 | b; }
};
