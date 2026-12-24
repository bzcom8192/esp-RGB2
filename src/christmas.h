#ifndef __CHRISTMAS_H__
#define __CHRISTMAS_H__

// Colours of the three Christmas modes for one LED at one point in time. They depend only on the
// LED index and a frame counter: no per-LED memory, and no assumption about how the strip is laid
// out. No Arduino dependency: tested on a PC (test/host/).

#include <stdint.h>

struct Rgb { uint8_t r, g, b; };

static inline uint32_t xmasHash(uint32_t x) {
    x = (x ^ (x >> 16)) * 0x45D9F3Bu;
    x = (x ^ (x >> 16)) * 0x45D9F3Bu;
    return x ^ (x >> 16);
}

// amount 0..256: 0 = from, 256 = to
static inline Rgb xmasBlend(Rgb from, Rgb to, uint32_t amount) {
    uint32_t keep = 256 - amount;
    return { (uint8_t)((from.r * keep + to.r * amount) >> 8),
             (uint8_t)((from.g * keep + to.g * amount) >> 8),
             (uint8_t)((from.b * keep + to.b * amount) >> 8) };
}

// Every LED runs through its own endless series of cycles, 59 to 190 frames long (about 2 to 6 s
// at the default speed), so neighbours never stay in step.
struct Twinkle {
    uint32_t seed;      // fixed per LED
    uint32_t dice;      // new for every cycle of that LED
    uint32_t pulse;     // 0..256: quick rise in the first quarter, slow fall in the rest
};
static inline Twinkle xmasTwinkle(uint16_t led, uint32_t frame) {
    Twinkle t;
    t.seed = xmasHash(led + 1u);
    uint32_t rate = 345 + (t.seed & 0x2FF);         // 1/65536 cycle per frame
    uint32_t pos  = frame * rate + (t.seed ^ (t.seed << 13));
    t.dice = xmasHash(t.seed + (pos >> 16));
    uint32_t p = pos & 0xFFFF;
    uint32_t ramp = p < 0x4000 ? p >> 6 : (0xFFFF - p) / 192;       // 0..255
    t.pulse = (ramp * ramp + 255) >> 8;
    if (t.pulse >= 254) t.pulse = 256;
    return t;
}

// Dim amber glow; in 3 of 8 cycles an LED flares up in gold or warm white.
static inline Rgb xmasGold(uint16_t led, uint32_t frame) {
    const Rgb off = {0, 0, 0}, amber = {255, 110, 12}, gold = {255, 140, 20}, white = {255, 200, 120};
    Twinkle t = xmasTwinkle(led, frame);
    Rgb base = xmasBlend(off, amber, 28 + (t.seed >> 28));
    if ((t.dice & 7) >= 3) return base;
    return xmasBlend(base, (t.dice & 8) ? white : gold, t.pulse);
}

// At very low brightness the strip's 8-bit scaling, (colour * scale) >> 8, would cut the glow to pure
// red and then to nothing. Raises a colour just enough to come out as at least (2,1,0).
// scale = brightness setting + 1. A setting of 0 stays dark; 1 can only reach (1,1,0).
static inline Rgb xmasKeepLit(Rgb c, uint32_t scale) {
    uint32_t r = (2 * 256 + scale - 1) / scale, g = (256 + scale - 1) / scale;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (c.r < r) c.r = r;
    if (c.g < g) c.g = g;
    return c;
}

// Red, green, blue, amber and warm white bulbs in turn. In half of its cycles a bulb dims to about
// 10 %, otherwise it only flickers a little.
static inline Rgb xmasVintage(uint16_t led, uint32_t frame) {
    static const Rgb bulbs[5] = {{255, 24, 4}, {16, 180, 20}, {10, 40, 255}, {255, 120, 8}, {255, 180, 100}};
    const Rgb off = {0, 0, 0};
    Twinkle t = xmasTwinkle(led, frame);
    uint32_t depth = (t.dice & 1) ? 230 : 40;
    return xmasBlend(bulbs[led % 5], off, (t.pulse * depth) >> 8);
}

#define CANDY_STRIPE_LEDS 4
#define CANDY_STEP        64    // 1/256 LED per frame: one LED every 4 frames

// Four red, four white, moving away from the controller. LEDs on an edge are blended, so the
// stripes glide instead of jumping.
static inline Rgb xmasCandy(uint16_t led, uint32_t frame) {
    const Rgb red = {230, 0, 0}, white = {200, 160, 120};
    const uint32_t half = CANDY_STRIPE_LEDS * 256u;
    // The period is a power of two, so wrapping of `frame` is seamless.
    uint32_t pos = (led * 256u - frame * CANDY_STEP) & (2 * half - 1);
    uint32_t in = pos & (half - 1);                                 // position inside its stripe
    uint32_t next = in > half - 256 ? in - (half - 256) : 0;        // share of the following stripe
    return pos < half ? xmasBlend(red, white, next) : xmasBlend(white, red, next);
}

#endif // __CHRISTMAS_H__
