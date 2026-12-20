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

    struct SavedPage {
        Cell cells[count];
        int x, y;
        uint8_t attr;
        bool cursor, ui;
    };

    void save(SavedPage &s) const {
        memcpy(s.cells, page, sizeof page);
        s.x = x; s.y = y; s.attr = attr; s.cursor = cursor;
        s.ui = ui;
    }

    void restore(const SavedPage &s) {
        memcpy(page, s.cells, sizeof page);
        x = s.x; y = s.y; attr = s.attr; cursor = s.cursor;
        ui = s.ui;
        scrolling = false;
        changed = true;
    }

    TextScreen() {
        clear();
        // This screen also works with a keyboard-only BIOS.
        label(13, 12, 0x1F, "   SMART IO   ");
        label(11, 14, 0x0B, "8088   40 x 30   PC");
        label(9, 17, 0x07, "Waiting for OS console");
        cursor = false;
    }

    void clear() {
        ui = false;
        scrolling = false;
        changed = true;
        for (auto &c : page) c = {' ', 7};
        attr = 7;
        x = y = 0;
        cursor = true;
    }

    // One byte in two strobes. High command selects the operation.
    void accept(uint8_t high, uint8_t low, uint32_t now) {
        lastInput = now;
        changed = true;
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
            else if (value == 0x4B) ui = true;
            break;
        }
    }

    // Finish one coherent page before sampling the next scroll. The
    // producer can keep writing to page while SPI sends the snapshot.
    bool nextSpan(uint32_t now, int &first, int &length, int limit = cols) {
        if (scan == count) {
            const int nextCaret = cursor && ((now / 500) & 1) == 0 ? y*cols+x : -1;
            if (!changed && nextCaret == caret) return false;
            if (painted && now - lastPaint < 12) return false;
            // A wrap or LF at the bottom moves the whole page. Collect
            // the following text before sending it. Bound the wait even
            // when the application never stops writing.
            if (scrolling && now - lastInput < quietMs && now - scrollStart < maxWaitMs)
                return false;
            scrolling = false;
            painted = true;
            lastPaint = now;
            changed = false;
            caret = nextCaret;
            memcpy(frame, page, sizeof frame);
            layout();
            scan = 0;
        }
        while (scan < count && sent[scan] == signature(scan)) ++scan;
        if (scan == count) return false;
        first = scan;
        int end = scan + cols - scan % cols;
        // Keep the original byte budget per mailbox poll, even on tall bands.
        if (height(first / cols) == 12 && limit > 1) limit = limit * 8 / 12;
        if (end > first + limit) end = first + limit;
        // Four unchanged cells cost 512 bytes on SPI. Split there,
        // but include short gaps to avoid excessive U2 switching.
        int stop = first + 1;
        for (int i = first + 1; i < end; ++i) {
            if (sent[i] != signature(i)) stop = i + 1;
            else if (i - stop + 1 >= 4) break;
        }
        length = stop - first;
        while (scan < stop) {
            sent[scan] = signature(scan);
            ++scan;
        }
        return true;
    }

    bool painting() const { return scan < count; }
    void invalidate() {
        scrolling = false;
        memset(sent, 0, sizeof sent);
        scan = count;
        changed = true;
    }

    uint8_t color(int i) const { return frame[i].attr; }
    int top(int row) const { return offsets[row]; }
    int height(int row) const { return top(row+1) - top(row); }

    uint8_t glyph(int i, int line) const {
        // Continue the CP437 vertical rule through the band padding.
        if (line < 0 || line >= 8)
            return frame[i].ch == 0xB3 ? font8x8[0xB3][0] : 0;
        return i == caret && line >= 6 ? 255 : font8x8[frame[i].ch][line];
    }

private:
    bool ui = false;
    uint8_t offsets[rows+1] = {};

    // Freeze geometry with the frame. The monitor reserves the space
    // above its footer for empty cells and the continuous column rule.
    void layout() {
        int y = 0;
        for (int r = 0; r < rows; ++r) {
            int bottom = y + 8;
            if (ui) {
                const auto ink = frame[r*cols].attr;
                if (r == 0 || ink == 0x30 || ink == 0x1F) bottom += 4;
                if (bottom > 228) bottom = 228;
                if (r == rows-1) bottom = 240;
            }
            if (top(r) != y || top(r+1) != bottom)
                memset(sent + r*cols, 0, cols * sizeof *sent);
            offsets[r] = y;
            y = bottom;
        }
        offsets[rows] = y;
    }

    static constexpr uint32_t quietMs = 24, maxWaitMs = 110;
    uint32_t lastInput = 0, scrollStart = 0;
    bool scrolling = false;
    uint32_t sent[count] = {};
    Cell frame[count];
    int scan = count, caret = -1;
    uint32_t lastPaint = 0;
    bool painted = false, changed = true;
    bool cursor = true;

    uint32_t signature(int i) const {
        return frame[i].ch | (frame[i].attr << 8) | (i == caret ? 0x20000u : 0x10000u);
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
            if (!scrolling) scrollStart = lastInput;
            scrolling = true;
            memmove(page, page + cols, (count-cols)*sizeof(Cell));
            --y;
            for (int i = count-cols; i < count; ++i) page[i] = {' ', attr};
        }
    }
};
