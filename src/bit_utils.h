#ifndef __BIT_UTILS_H
#define __BIT_UTILS_H

#include "stdint.h"
#include "stdbool.h"


#define BIT_GET(val, bit)        (((val) >> (bit)) & 0x01)
#define BIT_SET(val, bit)        ((val) |= (1U << (bit)))
#define BIT_CLEAR(val, bit)      ((val) &= ~(1U << (bit)))
#define BIT_TOGGLE(val, bit)     ((val) ^= (1U << (bit)))

#define DEFINE_BIT_ACCESSOR(name, reg, bit)                   \
    static inline bool get_##name(void) { return BIT_GET((reg), (bit)); }  \
    static inline void set_##name(bool val) {                 \
        if (val) BIT_SET((reg), (bit));                       \
        else     BIT_CLEAR((reg), (bit));                     \
    }                                                         \
    static inline void toggle_##name(void) { BIT_TOGGLE((reg), (bit)); }


#endif // __BIT_UTILS_H
