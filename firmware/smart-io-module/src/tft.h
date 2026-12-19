#pragma once
#include "tft_spi.h"
#include "graphics_screen.h"

namespace tft {
inline void writeByte(uint8_t value) {
    for (unsigned mask = 128; mask; mask >>= 1) {
        gpio_set_level(mosi, (value & mask) != 0);
        gpio_set_level(clockPin, 1);
        delayMicroseconds(1);
        gpio_set_level(clockPin, 0);
    }
}

inline void command(uint8_t value) {
    control(sd | rst);
    delayMicroseconds(1);
    writeByte(value);
    control(sd | rst | dc);
    delayMicroseconds(1);
}

inline void word16(uint16_t value) {
    writeByte(value >> 8);
    writeByte(value & 255);
}

static TextScreen screen;
static GraphicsScreen graphics;

inline void closeGraphics() {
    graphics.resetBurst();
    if (graphics.active) {
        graphics.active = false;
        screen.invalidate();
    }
}

inline void accept(uint8_t high, uint8_t low, uint32_t now) {
    const bool wasActive = graphics.active;
    if (graphics.accept(high, low, now)) return;
    if (wasActive) screen.invalidate();
    screen.accept(high, low, now);
}
static constexpr uint16_t palette[16] = {
    0x0000,0x0015,0x0540,0x0555,0xA800,0xA815,0xAAA0,0xAD55,
    0x52AA,0x52BF,0x57EA,0x57FF,0xFAAA,0xFABF,0xFFEA,0xFFFF
};

static RowSPI spi;
alignas(4) static uint8_t pixels[RowSPI::rowBytes];

inline void raster(int first, int length, int height) {
    auto dst = pixels;
    for (int y = 0; y < height; ++y) {
        const int line = height == 12 ? y - 2 : y;
        for (int i = first; i < first + length; ++i) {
            uint8_t bits = screen.glyph(i, line);
            uint8_t attr = screen.color(i);
            for (int bit = 128; bit; bit >>= 1) {
                uint16_t color = palette[bits & bit ? attr & 15 : attr >> 4];
                *dst++ = color >> 8;
                *dst++ = color & 255;
            }
        }
    }
}

inline bool transfer(uint8_t op, const uint8_t *data, unsigned len) {
    control(sd | rst);
    if (!spi.send(&op, 1)) return false;
    control(sd | rst | dc);
    return spi.send(data, len);
}

inline void draw(int first, int length, bool bitmap = false) {
    const unsigned col = (first % TextScreen::cols) * 8;
    const unsigned row = bitmap ? (first / 40) * 8 : screen.top(first / TextScreen::cols);
    const unsigned height = bitmap ? 8 : screen.height(first / TextScreen::cols);
    if (!height) return;
    const unsigned right = col + length*8 - 1;
    const unsigned bytes = length * 16 * height;
    if (bitmap) {
        auto dst = pixels;
        for (unsigned y = row; y < row + height; ++y)
            for (unsigned x = col; x <= right; ++x) {
                uint16_t color = graphics.pixel(x, y, palette);
                *dst++ = color >> 8;
                *dst++ = color & 255;
            }
    } else raster(first, length, height);
    begin();
    if (spi.available) {
        const uint8_t columns[] = {uint8_t(col >> 8), uint8_t(col), uint8_t(right >> 8), uint8_t(right)};
        const uint8_t rows[] = {0, uint8_t(row), 0, uint8_t(row+height-1)};
        spi.attach();
        bool ok = transfer(0x2A, columns, 4) && transfer(0x2B, rows, 4) &&
                  transfer(0x2C, pixels, bytes);
        control(idle);
        spi.detach();
        if (!ok) {
            spi.available = false;
            screen.invalidate(); // retry the whole page via the software path
            if (bitmap) graphics.invalidate();
        }
    } else {
        command(0x2A); word16(col); word16(right);
        command(0x2B); word16(row); word16(row + height - 1);
        command(0x2C);
        for (unsigned i=0; i<bytes; ++i) writeByte(pixels[i]);
    }
    end();
}

// Leave U8 LE low throughout. One bounded span between mailbox polls.
inline void step(bool debuggerActive = false) {
    enum Phase { Reset, Wake, Format, Draw };
    static Phase phase = Reset;
    static uint32_t last;
    const uint32_t now = millis();
    if ((phase == Wake || phase == Format) && now - last < 150) return;
    if (phase == Draw) {
        int first, length;
        const int limit = spi.available ? TextScreen::cols : 4;
        if (graphics.active && !debuggerActive) {
            if (graphics.nextSpan(now, first, length, limit)) draw(first, length, true);
        } else if (screen.nextSpan(now, first, length, limit))
            draw(first, length);
        return;
    }
    if (phase == Reset) spi.init();
    begin();
    switch (phase) {
    case Reset:
        control(cs | sd);
        delayMicroseconds(50);
        control(idle);
        last = millis();
        phase = Wake;
        break;
    case Wake:
        command(0x11); // SLPOUT
        last = millis();
        phase = Format;
        break;
    case Format:
        command(0x3A); writeByte(0x55); // RGB565
        command(0x36); writeByte(0x28); // landscape, BGR
        command(0x29); // DISPON
        phase = Draw;
        break;
    case Draw: break; // handled above
    }
    end();
}
} // namespace tft
