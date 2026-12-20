#pragma once
#include <stdint.h>
#include "font8x8.h"

// The game adapters poll held keys once per gameplay loop. Multiple
// changed rows between two such polls belong to one visual update.
class FpsOverlay {
    bool enabled = false, measuring = false;
    uint32_t start = 0, lastChange = 0;
    unsigned frames = 0, tenths = 0;
    uint8_t text[8] = {' ', '0', '.', '0', ' ', 'F', 'P', 'S'};

    bool display(unsigned rate) {
        if (rate > 999) rate = 999;
        if (tenths == rate) return false;
        tenths = rate;
        text[0] = rate >= 100 ? '0' + rate / 100 : ' ';
        text[1] = '0' + rate / 10 % 10;
        text[3] = '0' + rate % 10;
        return true;
    }

public:
    static constexpr unsigned row = 1, col = 31, width = 8;
    bool changed = false;

    void reset() {
        measuring = changed = false;
        frames = 0;
        display(0);
    }
    void toggle() {
        enabled = !enabled;
        reset();
    }
    bool poll(uint32_t now) {
        if (!enabled) return false;
        if (!measuring) {
            measuring = true;
            start = lastChange = now;
            changed = false;
            return false;
        }
        if (changed) {
            ++frames;
            lastChange = now;
            changed = false;
        }
        const uint32_t elapsed = now - start;
        if (elapsed < 1000) return false;
        const unsigned rate = (frames * 10000u + elapsed / 2) / elapsed;
        start = now;
        frames = 0;
        return display(rate);
    }
    bool expire(uint32_t now) {
        if (!measuring || now - lastChange < 3000) return false;
        const bool redraw = tenths != 0;
        reset();
        return redraw;
    }
    uint16_t pixel(unsigned x, unsigned y) const {
        if (!enabled || y / 8 != row || x / 8 < col || x / 8 >= col + width) return 0;
        const auto glyph = font8x8[text[x / 8 - col]];
        return glyph[y % 8] & (128 >> (x % 8)) ? 0x07E0 : 0;
    }
};
