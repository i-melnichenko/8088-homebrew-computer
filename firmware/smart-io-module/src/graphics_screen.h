#pragma once
#include <stdint.h>
#include <string.h>
#include "rect_link.h"
#include "text_screen.h"
#include "fps_overlay.h"

// Share one page between CGA mode 4 and indexed mode 13h. The display
// centers the 200 visible lines between two 20-pixel black borders.
class GraphicsScreen {
    static constexpr unsigned vgaSize = 320 * 200;
    uint8_t page[vgaSize] = {};
    uint8_t dac[256*3] = {};
    uint16_t rgb[256] = {};
    uint8_t colors = 0x30, ink = 3;
    unsigned address = 0, x = 0, y = 0;
    uint8_t left[30], right[30];
    unsigned scan = 0;
    uint32_t lastInput = 0, lastPaint = 0;
    enum Phase { Idle, Middle, Low, Data, Extended };
    Phase phase = Idle;
    uint8_t span[256], prefix = 0;
    unsigned used = 0;
    FpsOverlay fps;
    keyboard::Banner notice{};
    ModeBadge mode;

    void redrawBadge(int width) {
        dirty(0, 40 - width);
        dirty(0, 39);
    }

    // Both graphics modes have 20 unused scanlines above and below the game.
    // Keep the badges above the FPS counter and pairing prompts below the game.
    void redrawNotice() {
        if (!active) return; // Mode entry repaints both borders.
        if (notice.badgeWidth) redrawBadge(notice.badgeWidth);
        else {
            dirty(28, 0); dirty(28, 39);
            dirty(29, 0); dirty(29, 39);
        }
    }

    void redrawFps() {
        dirty(FpsOverlay::row, FpsOverlay::col);
        dirty(FpsOverlay::row, FpsOverlay::col + FpsOverlay::width - 1);
    }

    static unsigned offset(unsigned row) {
        return (row & 1) * 8192 + (row / 2) * 80;
    }
    void store(unsigned i, uint8_t v) {
        if (page[i] == v) return;
        page[i] = v;
        unsigned p = i & 8191;
        if (p >= 8000) return;
        fps.changed = true;
        unsigned row = (20 + 2 * (p / 80) + (i >> 13)) / 8;
        unsigned col = (p % 80) / 2;
        dirty(row, col);
    }
    void dirty(unsigned row, unsigned col) {
        if (col < left[row]) left[row] = col;
        if (col + 1 > right[row]) right[row] = col + 1;
    }
    void writeVga(unsigned i, uint8_t v) {
        if (i < vgaSize) {
            if (page[i] == v) return;
            page[i] = v;
            fps.changed = true;
            dirty((20 + i / 320) / 8, (i % 320) / 8);
            return;
        }
        i -= vgaSize;
        v &= 63;
        if (i >= sizeof dac || dac[i] == v) return;
        dac[i] = v;
        fps.changed = true;
        const unsigned k = i / 3;
        const uint8_t *p = dac + k * 3;
        rgb[k] = ((p[0] >> 1) << 11) | (p[1] << 5) | (p[2] >> 1);
        // Keep the scan position through a fade to avoid starving lower bands.
        memset(left, 0, sizeof left);
        memset(right, 40, sizeof right);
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
            for (unsigned bank = 0; bank < 16384; bank += 8192) {
                memmove(page + bank, page + bank + 320, 7680);
                memset(page + bank + 7680, 0, 320);
            }
            --y;
            invalidate();
        }
    }

public:
    bool active = false, vga = false;
    void banner(const keyboard::Banner &b) {
        if (notice.duration) redrawNotice();
        notice = b;
        if (notice.duration) redrawNotice();
    }
    void showMode(const char *name, uint32_t now) {
        mode.show(name, now);
        redrawBadge(mode.width);
    }
    void resetFps() { fps.reset(); }
    void toggleFps() {
        fps.toggle();
        redrawFps();
    }
    bool receiving() const { return phase != Idle; }
    void resetBurst() {
        phase = Idle;
    }

    // Called only for a new stable U4 value. The reply is calculated
    // without advancing the decoder in case U8 cannot be latched yet.
    bool burstReply(uint8_t cmd, uint8_t &reply) const {
        if (!active || !vga || cmd >= 0xF0) return false;
        if (phase == Idle && (cmd >> 4) != 0xB) return false;
        reply = phase == Idle ? 0x7F : phase == Middle ? 0x70 : cmd;
        return true;
    }

    // Stage a complete row fragment before publishing any pixels. The
    // common case is a single command for a color index below C0h.
    void burstLatched(uint8_t cmd, uint32_t now) {
        lastInput = now;
        switch (phase) {
        case Idle:
            address = unsigned(cmd & 15) << 12;
            used = 0;
            phase = Middle;
            return;
        case Middle:
            if (cmd >= 128) break;
            address |= unsigned(cmd) << 5;
            phase = Low;
            return;
        case Low:
            if ((cmd & 0xE0) != 0xC0) break;
            address |= cmd & 31;
            phase = Data;
            return;
        case Extended:
            if ((cmd & 0xF0) != 0xD0) break;
            span[used++] = prefix | (cmd & 15);
            phase = Data;
            return;
        case Data:
            if (cmd == 0xEF) {
                if (address + used <= vgaSize + sizeof dac)
                    for (unsigned i = 0; i < used; ++i) writeVga(address+i, span[i]);
                phase = Idle;
                return;
            }
            if (used == sizeof span) break;
            if (cmd < 0xC0) span[used++] = cmd;
            else if (cmd <= 0xDE) {
                const unsigned copies = cmd - 0xBF;
                if (!used || used + copies > sizeof span) break;
                memset(span + used, span[used-1], copies);
                used += copies;
            } else if (cmd >= 0xE0 && cmd <= 0xE3) {
                prefix = 0xC0 | ((cmd & 3) << 4);
                phase = Extended;
            } else break;
            return;
        }
        resetBurst();
    }

    bool rectReady(uint8_t cmd) const {
        return active && phase == Idle && RectPacket::isStart(cmd);
    }

    void writeRect(const RectPacket &rect, uint32_t now) {
        lastInput = now;
        const uint8_t *source = rect.pixels();
        const unsigned pitch = vga ? RectPacket::vgaPitch : RectPacket::cgaPitch;
        const unsigned cell = pitch / 40; // bytes in eight pixels
        for (unsigned r = 0; r < rect.rows; ++r, source += rect.width) {
            const unsigned start = rect.address + r * pitch, y = start / pitch, x = start % pitch;
            if (y >= 200 || x + rect.width > pitch) { // the palette or two lines
                for (unsigned i = start; i < start + rect.width; ++i) {
                    if (vga) writeVga(i, source[i - start]);
                    else store(offset(i / pitch) + i % pitch, source[i - start]);
                }
                continue;
            }
            uint8_t *dest = page + (vga ? start : offset(y) + x);
            unsigned first = 0, last = rect.width;
            while (first < last && dest[first] == source[first]) ++first;
            if (first == last) continue;
            while (dest[last-1] == source[last-1]) --last;
            memcpy(dest + first, source + first, last - first);
            fps.changed = true;
            const unsigned row = (20 + y) / 8;
            dirty(row, (x + first) / cell);
            dirty(row, (x + last - 1) / cell);
        }
    }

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
        if (op == 0xE0 && (v == 0x4C || v == 0x4E)) {
            resetBurst();
            fps = FpsOverlay{};
            vga = v == 0x4E;
            active = true;
            address = x = y = 0;
            ink = 3;
            colors = 0x30; // the IBM default
            memset(page, 0, vga ? sizeof page : 16384);
            memset(dac, 0, sizeof dac);
            memset(rgb, 0, sizeof rgb);
            invalidate();
        }
        if (!active) return false;
        lastInput = now;
        if (op == 0xE0 && (v == TextScreen::text40 || v == TextScreen::text80)) {
            resetBurst();
            active = false;
            return false;
        }
        if (op == 0xE0 && v == 0x4D) {
            if (fps.poll(now)) redrawFps();
            return true;
        }
        if (vga) {
            if (op == 0x80) address = unsigned(v) << 8;
            else if (op == 0xA0) address = (address & 0xFF00) | v;
            else if (op == 0xC0 && address < vgaSize + sizeof dac) writeVga(address++, v);
            return true;
        }
        if (op == 0xA0) address = (address & 0x3F00) | v;
        else if (op == 0xC0) {
            store(address, v);
            address = (address + 1) & 0x3FFF;
        } else if (op == 0x80) put(v);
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
            fps.changed = true;
            invalidate();
        }
        return true;
    }

    // One bounded SPI transfer per poll, same budget as a text span.
    bool nextSpan(uint32_t now, int &first, int &length, unsigned limit) {
        if (fps.expire(now)) redrawFps();
        if (notice.expire(now)) redrawNotice();
        const int badge = mode.width;
        if (mode.expire(now)) redrawBadge(badge);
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

    uint16_t pixel(unsigned col, unsigned row, const uint16_t *palette) const {
        if (row < 20 || row >= 220) {
            const unsigned x = col / 8, y = row / 8;
            if (notice.duration) {
                const unsigned start = 40 - notice.badgeWidth;
                if (y == 0 && x >= start) {
                    uint8_t ch = notice.message[x-start];
                    return palette[font8x8[ch][row%8] & (128 >> (col%8)) ? 15 : 2];
                }
                if (!notice.badgeWidth && y >= 28) {
                    uint8_t ch = y == 28 ? notice.title[x] : notice.message[x];
                    return palette[font8x8[ch][row%8] & (128 >> (col%8)) ? (y == 28 ? 15 : 14) : 1];
                }
            }
            const unsigned start = 40 - mode.width;
            if (y == 0 && x >= start) {
                const bool ink = font8x8[mode[x-start]][row%8] & (128 >> (col%8));
                return palette[ink ? ModeBadge::attr & 15 : ModeBadge::attr >> 4];
            }
            return fps.pixel(col, row);
        }
        if (vga) return rgb[page[(row - 20) * 320 + col]];
        return palette[color(col, row)];
    }

    uint8_t color(unsigned col, unsigned row) const {
        if (row < 20 || row >= 220) return 0;
        uint8_t packed = page[offset(row - 20) + col / 4];
        unsigned index = (packed >> (6 - 2 * (col & 3))) & 3;
        if (!index) return colors & 15;
        return 2 * index + (colors >> 5) + ((colors & 16) >> 1);
    }
};
