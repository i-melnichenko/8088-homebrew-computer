#pragma once
#include "text_screen.h"

// Rev 1.0, write-only ILI9341. J1.9, J1.10, touch and SD stay disconnected.
// Called synchronously from loop(), never from an IRQ or BLE callback.
namespace tft {
constexpr auto oe = GPIO_NUM_0;  // active low, BOOT switch to ground
constexpr auto latch = GPIO_NUM_3;
constexpr auto serial = GPIO_NUM_8;
constexpr auto shift = GPIO_NUM_43;
constexpr auto clockPin = GPIO_NUM_1;
constexpr auto mosi = GPIO_NUM_2;
constexpr uint8_t cs = 1, sd = 2, dc = 4, rst = 8;
constexpr uint8_t idle = cs | sd | rst;

inline void control(uint8_t bits) {
    // All eight bits every time. IRQ, NMI, HOLD and QH always zero.
    for (unsigned mask = 128; mask; mask >>= 1) {
        gpio_set_level(serial, (bits & mask) != 0);
        gpio_set_level(shift, 1);
        gpio_set_level(shift, 0);
    }
    gpio_set_level(latch, 1);
    gpio_set_level(latch, 0);
}

inline void begin() {
    // Preload safe outputs while R1 keeps /OE high. Never drive BOOT high.
    control(idle);
    gpio_set_level(clockPin, 0);
    gpio_set_level(oe, 0);
    ESP_ERROR_CHECK(gpio_set_direction(oe, GPIO_MODE_INPUT_OUTPUT_OD));
    delayMicroseconds(1);
}

inline void end() {
    control(idle);
    ESP_ERROR_CHECK(gpio_set_direction(oe, GPIO_MODE_INPUT));
    delayMicroseconds(2); // R1 and the CS pull-ups must settle before U8
}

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
static constexpr uint16_t palette[16] = {
    0x0000,0x0015,0x0540,0x0555,0xA800,0xA815,0xAAA0,0xAD55,
    0x52AA,0x52BF,0x57EA,0x57FF,0xFAAA,0xFABF,0xFFEA,0xFFFF
};

// Leave U8 LE low throughout. One bounded span between mailbox polls.
inline void step() {
    enum Phase { Reset, Wake, Format, Draw };
    static Phase phase = Reset;
    static uint32_t last;
    const uint32_t now = millis();
    if ((phase == Wake || phase == Format) && now - last < 150) return;
    int first = 0, length = 0;
    if (phase == Draw && !screen.nextSpan(now, first, length)) return;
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
    case Draw: {
        const int col = (first % TextScreen::cols) * 8;
        const int row = (first / TextScreen::cols) * 8;
        command(0x2A); word16(col); word16(col + 8*length - 1);
        command(0x2B); word16(row); word16(row + 7);
        command(0x2C);
        for (int line = 0; line < 8; ++line) {
            for (int i = first; i < first + length; ++i) {
                uint8_t bits = screen.glyph(i, line);
                uint8_t attr = screen.page[i].attr;
                for (int bit = 128; bit; bit >>= 1)
                    word16(palette[bits & bit ? attr & 15 : attr >> 4]);
            }
        }
        break;
    }
    }
    end();
}
} // namespace tft
