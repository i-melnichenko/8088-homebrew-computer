#pragma once
#include <stdint.h>
#include <string.h>
#include "font8x8.h"

// Mode 4 layout, including both unused 192-byte bank tails. The TFT
// centers the 200 visible lines between two 20-pixel black borders.
class CgaScreen {
    uint8_t page[16384] = {};
    uint8_t colors = 0x20, ink = 3;
    unsigned address = 0, x = 0, y = 0;
    uint8_t left[30], right[30];
    unsigned scan = 0;
    uint32_t lastInput = 0, lastPaint = 0;

    static unsigned offset(unsigned row) {
        return (row & 1) * 8192 + (row / 2) * 80;
    }
    void store(unsigned i, uint8_t v) {
        if (page[i] == v) return;
        page[i] = v;
        unsigned p = i & 8191;
        if (p >= 8000) return;
        unsigned row = (20 + 2 * (p / 80) + (i >> 13)) / 8;
        unsigned col = (p % 80) / 2;
        if (col < left[row]) left[row] = col;
        if (col + 1 > right[row]) right[row] = col + 1;
    }
    void put(uint8_t ch) {
        if (ch == 13) x = 0;
        else if (ch == 8) { if (x) --x; }
        else if (ch == 7) return;
        else if (ch == 10) ++y;
        else {
            for (unsigned line = 0; line < 8; ++line) {
                unsigned i = offset(y * 8 + line) + x * 2;
                uint16_t bits = 0;
                for (int mask = 128; mask; mask >>= 1)
                    bits = (bits << 2) | ((font8x8[ch][line] & mask) ? ink : 0);
                store(i, bits >> 8);
                store(i+1, bits);
            }
            if (++x == 40) { x = 0; ++y; }
        }
        if (y == 25) {
            for (unsigned bank = 0; bank < sizeof page; bank += 8192) {
                memmove(page + bank, page + bank + 320, 7680);
                memset(page + bank + 7680, 0, 320);
            }
            --y;
            invalidate();
        }
    }

public:
    bool active = false;
    void invalidate() {
        memset(left, 0, sizeof left);
        memset(right, 40, sizeof right);
        scan = 0;
    }

    // Only the second strobe commits. In mode 4 the attribute and literal
    // tags carry the low address and auto-incrementing packed data.
    bool accept(uint8_t high, uint8_t low, uint32_t now) {
        const uint8_t op = high & 0xF0;
        const uint8_t v = (high << 4) | (low & 15);
        if (op == 0xE0 && v == 0x4C) {
            active = true;
            address = x = y = 0;
            ink = 3;
            colors = 0x20;
            memset(page, 0, sizeof page);
            invalidate();
        }
        if (!active) return false;
        lastInput = now;
        if (op == 0xA0) address = (address & 0x3F00) | v;
        else if (op == 0xC0) {
            store(address, v);
            address = (address + 1) & 0x3FFF;
        } else if (op == 0x80) put(v);
        else if (v == 0x46) { active = false; return false; }
        else if (v < 40) x = v;
        else if (v < 65) y = v - 40;
        else if ((v & 0xFC) == 0x50) ink = v & 3;
        else if ((v & 0xE0) == 0x60) {
            unsigned shift = 6 - 2 * ((v >> 2) & 3);
            uint8_t bits = (v & 3) << shift;
            uint8_t old = page[address];
            store(address, v & 16 ? old ^ bits : (old & ~(3 << shift)) | bits);
        } else if ((v & 0xC0) == 0x80) address = (v & 63) << 8;
        else if ((v & 0xC0) == 0xC0 && colors != (v & 63)) {
            colors = v & 63;
            invalidate();
        }
        return true;
    }

    // One bounded SPI transfer per poll, same budget as a text span.
    bool nextSpan(uint32_t now, int &first, int &length, unsigned limit) {
        if (now - lastInput < 2 && now - lastPaint < 24) return false;
        for (unsigned n = 0; n < 30; ++n) {
            unsigned r = scan;
            scan = (scan + 1) % 30;
            if (left[r] >= right[r]) continue;
            first = r * 40 + left[r];
            unsigned count = right[r] - left[r];
            length = count < limit ? count : limit;
            left[r] += length;
            if (left[r] == right[r]) { left[r] = 40; right[r] = 0; }
            lastPaint = now;
            return true;
        }
        return false;
    }

    uint8_t color(unsigned col, unsigned row) const {
        if (row < 20 || row >= 220) return 0;
        uint8_t packed = page[offset(row - 20) + col / 4];
        unsigned index = (packed >> (6 - 2 * (col & 3))) & 3;
        if (!index) return colors & 15;
        return 2 * index + (colors >> 5) + ((colors & 16) >> 1);
    }
};
