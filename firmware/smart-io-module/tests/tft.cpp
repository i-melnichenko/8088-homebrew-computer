// Host test for the Rev 1.0 U2 shift register and SPI waveform.
#include <cassert>
#include <cstdint>
#include <vector>

enum { GPIO_NUM_0=0, GPIO_NUM_1, GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_8=8, GPIO_NUM_43=43 };
enum { GPIO_MODE_INPUT, GPIO_MODE_INPUT_OUTPUT_OD };
#define ESP_ERROR_CHECK(call) assert((call) == 0)
static bool pin[49], enabled;
static unsigned timeUs, clocks;
static unsigned releasedAt, riseUs = 130;
static uint8_t shiftReg, flags, spi;
static std::vector<unsigned> stream;
static unsigned millis() { return timeUs / 1000; }
static void delayMicroseconds(unsigned us) { timeUs += us; }
static int gpio_set_direction(int p, int mode) {
    assert(p == 0 && flags == 11 && !pin[0]);
    enabled = mode == GPIO_MODE_INPUT_OUTPUT_OD;
    if (!enabled) releasedAt = timeUs;
    return 0;
}
static int gpio_get_level(int p) {
    assert(p == GPIO_NUM_0);
    return !enabled && timeUs - releasedAt >= riseUs;
}
static void gpio_set_level(int p, int v) {
    if (p == 43 && v) shiftReg = (shiftReg << 1) | pin[8];
    if (p == 3 && v) {
        flags = shiftReg;
        assert((flags & 0xF2) == 2); // SD inactive, no IRQ/NMI/HOLD
    }
    if (p == 1 && v && enabled) {
        assert((flags & 9) == 8); // CS low, no reset
        spi = (spi << 1) | pin[2];
        if (++clocks % 8 == 0) stream.push_back(spi | ((flags & 4) ? 256 : 0));
    }
    pin[p] = v;
}
#include "../src/tft.h"

int main() {
    auto &screen = tft::screen;
    screen.accept(0xE4,0x96);
    screen.accept(0xA1,0x9E);
    screen.accept(0xC4,0x91); // yellow A on blue
    assert(screen.page[0].ch == 'A' && screen.page[0].attr == 0x1E);
    screen.accept(0xE4,0x97); // hide cursor

    for (int i = 0; i < 1000; ++i) {
        tft::step();
        assert(!enabled && !pin[1] && gpio_get_level(GPIO_NUM_0));
        // Simulate arbitrary U8 data while the TFT is deselected.
        gpio_set_level(1, 1);
        gpio_set_level(1, 0);
        timeUs += 1000;
    }
    size_t pos = 0;
    auto expect = [&](unsigned value) { assert(stream.at(pos++) == value); };
    auto data = [&](unsigned value) { expect(256 + (value >> 8)); expect(256 + (value & 255)); };
    expect(0x11); expect(0x3A); expect(0x155); expect(0x36); expect(0x128); expect(0x29);
    for (unsigned row = 0; row < 30; ++row) {
        for (unsigned col = 0; col < 40; col += 4) {
            expect(0x2A); data(col*8); data(col*8+31);
            expect(0x2B); data(row*8); data(row*8+7);
            expect(0x2C);
            for (int line = 0; line < 8; ++line)
                for (int x = 0; x < 32; ++x) {
                    bool letter = !row && !col && x < 8;
                    data(letter ? (font8x8['A'][line] & (128 >> x) ? 0xFFEA : 0x0015) : 0);
                }
        }
    }
    assert(pos == stream.size() && clocks == 8 * pos);
    screen.clear();
    auto put = [&](uint8_t v){ screen.accept(0x80 | (v >> 4), 0x90 | (v & 15)); };
    for (int line = 0; line < 30; ++line) {
        put('A'+line); put(13); put(10);
    }
    assert(screen.page[0].ch == 'B' && screen.y == 29 && screen.x == 0);
    put('X'); put(8); put('Y');
    assert(screen.page[1160].ch == 'Y');
    screen.accept(0xE2, 0x97); // x=39
    put('Z');
    assert(screen.page[1159].ch == 'Z' && screen.x == 0 && screen.y == 29);
    assert(screen.glyph(0,0) == font8x8['C'][0]);
    // A held BOOT switch must not hang the mailbox.
    riseUs = 100000;
    tft::begin();
    tft::end();
    assert(!gpio_get_level(GPIO_NUM_0) && timeUs - releasedAt < 3000);
}
