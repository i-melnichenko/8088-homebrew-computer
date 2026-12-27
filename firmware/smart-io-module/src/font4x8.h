#pragma once
#include <stdint.h>
#include "font8x8.h"

// Compact ASCII for 80 columns on a 320-pixel panel. Each hex digit
// describes one row of three pixels, followed by one spacing pixel.
static constexpr uint32_t font4x8[] = {
    0x00000000, 0x02222020, 0x05500000, 0x05757500, // 20..23
    0x02362720, 0x05122450, 0x02526530, 0x02200000, // 24..27
    0x01222210, 0x04222240, 0x00527250, 0x00027200, // 28..2B
    0x00000240, 0x00007000, 0x00000020, 0x01122440, // 2C..2F
    0x02575520, 0x02622270, 0x06112470, 0x06121160, // 30..33
    0x01557110, 0x07461160, 0x03465520, 0x07112220, // 34..37
    0x02525520, 0x02553160, 0x00020200, 0x00020240, // 38..3B
    0x00124210, 0x00070700, 0x00421240, 0x06122020, // 3C..3F
    0x02577530, 0x02557550, 0x06565560, 0x03444430, // 40..43
    0x06555560, 0x07464470, 0x07464440, 0x03445530, // 44..47
    0x05575550, 0x07222270, 0x01111520, 0x05566550, // 48..4B
    0x04444470, 0x05775550, 0x05577550, 0x02555520, // 4C..4F
    0x06556440, 0x02555521, 0x06556550, 0x03421160, // 50..53
    0x07222220, 0x05555570, 0x05555520, 0x05557750, // 54..57
    0x05522550, 0x05522220, 0x07122470, 0x03222230, // 58..5B
    0x04422110, 0x06222260, 0x02500000, 0x00000007, // 5C..5F
    0x04200000, 0x00025370, 0x04465560, 0x00034430, // 60..63
    0x01135530, 0x00025730, 0x01272220, 0x00035536, // 64..67
    0x04465550, 0x02062270, 0x01031152, 0x04456550, // 68..6B
    0x06222270, 0x00057750, 0x00065550, 0x00025520, // 6C..6F
    0x00065564, 0x00035531, 0x00035440, 0x00034260, // 70..73
    0x02272210, 0x00055530, 0x00055520, 0x00055750, // 74..77
    0x00052250, 0x00055532, 0x00071270, 0x03242230, // 78..7B
    0x02222220, 0x06212260, 0x00360000, // 7C..7E
};
static_assert(sizeof font4x8 / sizeof *font4x8 == 95, "ASCII 20h..7Eh");

inline uint8_t narrowGlyph(uint8_t ch, int line) {
    if (ch >= 32 && ch <= 126)
        return ((font4x8[ch - 32] >> (28 - line * 4)) & 7) << 5;
    const uint8_t bits = font8x8[ch][line];
    // Repeat the four-pixel dither and sample alternate box pixels to
    // preserve the gap between double rules and the three shade levels.
    if (ch >= 0xB0 && ch <= 0xB2) return bits & 0xF0;
    if (ch >= 0xB3 && ch <= 0xDF)
        return (bits & 0x80) | ((bits & 0x20) << 1) |
               ((bits & 0x08) << 2) | ((bits & 0x02) << 3);
    // Keep thin strokes in the remaining CP437 symbols.
    return (bits & 0xC0 ? 0x80 : 0) | (bits & 0x30 ? 0x40 : 0) |
           (bits & 0x0C ? 0x20 : 0) | (bits & 0x03 ? 0x10 : 0);
}
