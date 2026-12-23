#pragma once
#include "text_screen.h"

namespace tft {
static constexpr uint16_t palette[16] = {
    0x0000,0x0015,0x0540,0x0555,0xA800,0xA815,0xAAA0,0xAD55,
    0x52AA,0x52BF,0x57EA,0x57FF,0xFAAA,0xFABF,0xFFEA,0xFFFF
};

inline void rasterText(const TextScreen &screen, uint8_t *dst, int first, int length, int height) {
    const int inset = screen.inset(first / screen.cols);
    for (int y = 0; y < height; ++y) {
        const int line = y - inset;
        for (int i = first; i < first + length; ++i) {
            uint8_t bits = screen.glyph(i, line);
            uint8_t attr = screen.color(i);
            for (int bit = 128; bit >= (256 >> screen.cellWidth()); bit >>= 1) {
                uint16_t color = palette[bits & bit ? attr & 15 : attr >> 4];
                *dst++ = color >> 8;
                *dst++ = color & 255;
            }
        }
    }
}
} // namespace tft
