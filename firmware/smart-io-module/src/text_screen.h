#pragma once
#include <stdint.h>
#include <string.h>
#include "font8x8.h"
#include "font4x8.h"
#include "keyboard.h"
#include "mode_badge.h"

// One page of CP437 cells. No heap allocation, accessed only by loop().
class TextScreen {
public:
    static constexpr int rows = 25, maxCells = 80 * rows;
    static constexpr uint8_t text40 = 0x46, text80 = 0x54;
    static constexpr uint8_t resume40 = 0x55, resume80 = 0x56;
    static constexpr uint8_t hold = 0x57, present = 0x58;
    static constexpr uint8_t corner = 0x5A, scrollUp = 0xC0, scrollDown = 0xE0;
    int cols = 40;
    struct Cell { uint8_t ch, attr; };
    Cell page[maxCells];
    int x = 0, y = 0;
    uint8_t attr = 7;

    struct SavedPage {
        Cell cells[maxCells];
        int x, y, cols;
        uint8_t attr;
        bool cursor;
    };

    void save(SavedPage &s) const {
        memcpy(s.cells, page, sizeof page);
        s.x = x; s.y = y; s.attr = attr; s.cursor = cursor;
        s.cols = cols;
    }

    void restore(const SavedPage &s) {
        memcpy(page, s.cells, sizeof page);
        x = s.x; y = s.y; attr = s.attr; cursor = s.cursor;
        holding = false;
        setColumns(s.cols);
        invalidate();
    }

    TextScreen() {
        clear();
        // This screen also works with a keyboard-only BIOS.
        label(13, 9, 0x1F, "   SMART IO   ");
        label(11, 11, 0x0B, "8088   40 x 25   PC");
        label(9, 14, 0x07, "Waiting for OS console");
        cursor = false;
    }

    int cellWidth() const { return cols == 80 ? 4 : 8; }

    // Draw transient messages on the outgoing frame. BIOS and debugger
    // writes to the covered rows remain visible when the message expires.
    void banner(const keyboard::Banner &b) {
        notice = b;
        changed = true;
    }

    void showMode(const char *name, uint32_t now) {
        mode.show(name, now);
        changed = true;
    }

    void label(int col, int row, uint8_t color, const char *s) {
        if (row < 0 || row >= rows || col < 0 || col >= cols) return;
        changed = true;
        while (*s && col < cols) page[row*cols+col++] = {uint8_t(*s++), color};
    }

    void clear(bool wide = false) {
        setColumns(wide ? 80 : 40);
        holding = false;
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
            // The row range and control bytes are identical in both modes.
            if (value < 40) x = value;
            else if (value < 40 + rows) y = value - 40;
            else if (value >= 0x80 && value < 0xA8 && cols == 80) x = 40 + value - 0x80;
            else if (value == text40 || value == text80) {
                const bool staged = holding && value == text40;
                clear(value == text80);
                holding = staged;
            } else if (value == resume40 || value == resume80) {
                holding = false;
                if ((value == resume80) != (cols == 80)) clear(value == resume80);
            } else if (value == 0x47) cursor = false;
            else if (value == 0x48) cursor = true;
            else if (value == 0x4B) {
                // Fill in place without changing the cursor, grid or frame hold.
                for (int i = 0; i < count; ++i) page[i] = {' ', attr};
            }
            else if (value == hold) holding = true;
            else if (value == present) holding = false;
            else if (value == corner) { cornerX = x; cornerY = y; }
            else if (value >= scrollUp) scrollWindow(value & 31, value >= scrollDown);
            break;
        }
    }

    // Finish one coherent page before sampling the next scroll. The
    // producer can keep writing to page while SPI sends the snapshot.
    bool nextSpan(uint32_t now, int &first, int &length, int limit = 40) {
        if (notice.expire(now)) changed = true;
        if (mode.expire(now)) changed = true;
        if (scan == count) {
            // Finish any SPI snapshot already in flight, then keep it on
            // the panel through the clear and all eight-cell BIOS bursts.
            if (holding) return false;
            int nextCaret = cursor && ((now / 500) & 1) == 0 ? y*cols+x : -1;
            if (notice.duration && (!notice.badgeWidth || (y == 0 && x >= cols - notice.badgeWidth)))
                nextCaret = -1;
            if (y == 0 && x >= cols - mode.width) nextCaret = -1;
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
            for (int i = 0; i < mode.width; ++i)
                frame[cols-mode.width+i] = {mode[i], ModeBadge::attr};
            if (notice.duration && notice.badgeWidth) {
                // On cursorless screens keep existing text at the top visible.
                int first = cols - notice.badgeWidth;
                if (!cursor) {
                    for (int i = first; i < cols; ++i) {
                        if (page[i].ch == ' ') continue;
                        first += (rows - 2)*cols;
                        break;
                    }
                }
                for (int i = 0; i < notice.badgeWidth; ++i)
                    frame[first+i] = {uint8_t(notice.message[i]), 0x2F};
            } else if (notice.duration) {
                Cell *dest = frame + 22*cols + (cols-40)/2;
                for (int i = 0; i < 40; ++i) {
                    dest[i] = {uint8_t(notice.title[i]), 0x1F};
                    dest[cols+i] = {uint8_t(notice.message[i]), 0x1E};
                }
            }
            scan = 0;
        }
        while (scan < count && sent[scan] == signature(scan)) ++scan;
        if (scan == count) return false;
        first = scan;
        int end = scan + cols - scan % cols;
        // limit is measured in 8x8 tiles. Keep the SPI budget for all layouts.
        if (limit > 40) limit = 40;
        limit = limit * 64 / (height(first / cols) * cellWidth());
        if (limit < 1) limit = 1;
        if (end > first + limit) end = first + limit;
        // Split at four unchanged cells. Include shorter gaps to limit U2 switching.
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
    // Both text modes distribute the 240 scanlines over the same 25 rows.
    static constexpr int top(int row) { return row * 240 / rows; }
    static constexpr int height(int row) { return top(row+1) - top(row); }
    static constexpr int inset(int row) { return (height(row) - 8) / 2; }

    uint8_t glyph(int i, int line) const {
        const uint8_t ch = frame[i].ch;
        if (line < 0 || line >= 8) {
            // Extend CP437 rules and block fills across the extra scanlines.
            if (ch < 0xB0 || ch > 0xDF) return 0;
            line = line < 0 ? 0 : 7;
        } else if (i == caret && line >= 6) return 255;
        return cols == 80 ? narrowGlyph(ch, line) : font8x8[ch][line];
    }

private:
    int count = 40 * rows;
    bool holding = false;

    // A stride change discards any partly transmitted snapshot.
    void setColumns(int width) {
        if (cols == width) return;
        cols = width;
        count = cols * rows;
        invalidate();
    }

    static constexpr uint32_t quietMs = 24, maxWaitMs = 110;
    uint32_t lastInput = 0, scrollStart = 0;
    bool scrolling = false;
    int cornerX = 0, cornerY = 0;
    uint32_t sent[maxCells] = {};
    Cell frame[maxCells];
    keyboard::Banner notice{};
    ModeBadge mode;
    int scan = count, caret = -1;
    uint32_t lastPaint = 0;
    bool painted = false, changed = true;
    bool cursor = true;

    uint32_t signature(int i) const {
        return frame[i].ch | (frame[i].attr << 8) | (i == caret ? 0x20000u : 0x10000u);
    }
    // Scroll the cells between the marked corner and the cursor, both included.
    // New rows take the current attribute. Zero lines clear the window.
    void scrollWindow(int lines, bool down) {
        const int width = x - cornerX + 1, height = y - cornerY + 1;
        if (width <= 0 || height <= 0) return;
        if (!lines || lines > height) lines = height;
        if (lines < height) startScroll();
        for (int i = 0; i < height; ++i) {
            const int row = down ? y - i : cornerY + i;
            Cell *dest = page + row*cols + cornerX;
            if (i < height - lines)
                memcpy(dest, dest + (down ? -lines : lines) * cols, width * sizeof(Cell));
            else
                for (int j = 0; j < width; ++j) dest[j] = {' ', attr};
        }
    }

    void startScroll() {
        if (!scrolling) scrollStart = lastInput;
        scrolling = true;
    }

    // Teletype keeps the attribute of each cell. A row scrolled in takes that
    // of the cell under the cursor, as on the IBM PC.
    void put(uint8_t ch) {
        if (ch == 13) { x = 0; return; }
        if (ch == 8) { if (x) --x; return; }
        if (ch == 7) return;
        if (ch != 10) {
            page[y*cols+x].ch = ch;
            if (++x < cols) return;
            x = 0;
        }
        if (++y == rows) {
            startScroll();
            const uint8_t fill = page[count-cols+x].attr;
            memmove(page, page + cols, (count-cols)*sizeof(Cell));
            --y;
            for (int i = count-cols; i < count; ++i) page[i] = {' ', fill};
        }
    }
};
