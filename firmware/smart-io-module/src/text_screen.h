#pragma once
#include <stdint.h>
#include <string.h>
#include "font8x8.h"

// One page of CP437 cells. No heap allocation, accessed only by loop().
class TextScreen {
public:
    static constexpr int cols = 40, rows = 30, count = cols * rows;
    struct Cell { uint8_t ch, attr; };
    Cell page[count];
    int x = 0, y = 0;
    uint8_t attr = 7;

    TextScreen() {
        clear();
        // This screen also works with a keyboard-only BIOS.
        label(13, 12, 0x1F, "   SMART IO   ");
        label(11, 14, 0x0B, "8088   40 x 30   PC");
        label(9, 17, 0x07, "Waiting for OS console");
        cursor = false;
    }

    void clear() {
        for (auto &c : page) c = {' ', 7};
        attr = 7;
        x = y = 0;
        cursor = true;
    }

    // One byte in two strobes. High command selects the operation.
    void accept(uint8_t high, uint8_t low) {
        const uint8_t value = ((high & 15) << 4) | (low & 15);
        switch (high & 0xF0) {
        case 0x80: put(value); break;
        case 0xA0: attr = value; break;
        case 0xC0: // literal glyph, for INT 10h/09h. Never scroll.
            page[y*cols+x] = {value, attr};
            if (x + 1 < cols) ++x;
            else if (y + 1 < rows) { x = 0; ++y; }
            break;
        case 0xE0:
            if (value < cols) x = value;
            else if (value < cols + rows) y = value - cols;
            else if (value == 0x46) clear();
            else if (value == 0x47) cursor = false;
            else if (value == 0x48) cursor = true;
            break;
        }
    }

    // Coalesce updates while SPI is busy. Compare rendered cells, including
    // the cursor, rather than queueing an entire frame on every scroll.
    bool nextSpan(uint32_t now, int &first, int &length) {
        caret = cursor && ((now / 500) & 1) == 0 ? y*cols+x : -1;
        for (int n = 0; n < count; ++n) {
            first = scan;
            if (++scan == count) scan = 0;
            if (sent[first] == signature(first)) continue;
            length = 0;
            do {
                const int i = first + length++;
                sent[i] = signature(i);
            } while (length < 4 && (first + length) % cols &&
                     sent[first + length] != signature(first + length));
            scan = (first + length) % count;
            return true;
        }
        return false;
    }

    uint8_t glyph(int i, int line) const {
        return i == caret && line >= 6 ? 255 : font8x8[page[i].ch][line];
    }

private:
    uint32_t sent[count] = {};
    int scan = 0, caret = -1;
    bool cursor = true;

    uint32_t signature(int i) const {
        return page[i].ch | (page[i].attr << 8) | (i == caret ? 0x20000u : 0x10000u);
    }
    void label(int col, int row, uint8_t color, const char *s) {
        while (*s && col < cols) page[row*cols+col++] = {uint8_t(*s++), color};
    }
    void put(uint8_t ch) {
        if (ch == 13) { x = 0; return; }
        if (ch == 8) { if (x) --x; return; }
        if (ch == 7) return;
        if (ch != 10) {
            page[y*cols+x] = {ch, attr};
            if (++x < cols) return;
            x = 0;
        }
        if (++y == rows) {
            memmove(page, page + cols, (count-cols)*sizeof(Cell));
            --y;
            for (int i = count-cols; i < count; ++i) page[i] = {' ', attr};
        }
    }
};
