// Host test for the Rev 1.0 U2 shift register and SPI waveform.
#include <cassert>
#include <cstdint>
#include <vector>

enum { GPIO_NUM_0=0, GPIO_NUM_1, GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_8=8, GPIO_NUM_43=43 };
enum { GPIO_MODE_INPUT, GPIO_MODE_INPUT_OUTPUT_OD };
#define ESP_ERROR_CHECK(call) assert((call) == 0)
static bool pin[49], enabled, irqExpected;
static unsigned irqEdges, nmiEdges, nmiStart;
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
        if (!(flags & 16) && (shiftReg & 16)) {
            assert(enabled && shiftReg == 0x1b); // both CS high
            ++irqEdges;
        }
        if (shiftReg & 32) {
            assert(enabled && !(flags & 32) && (shiftReg & 15) == 11);
            nmiStart = timeUs;
            ++nmiEdges;
        } else if (flags & 32) assert(timeUs - nmiStart >= 10);
        flags = shiftReg;
        assert((flags & 0xC2) == 2); // SD inactive, HOLD low
        if (irqExpected) assert(enabled && (flags & 16));
    }
    if (p == 1 && v && enabled) {
        assert((flags & 9) == 8); // CS low, no reset
        spi = (spi << 1) | pin[2];
        if (++clocks % 8 == 0) stream.push_back(spi | ((flags & 4) ? 256 : 0));
    }
    pin[p] = v;
}
#include "../src/tft.h"

static void checkFps() {
    GraphicsScreen g;
    uint32_t now = 0xFFFFFF00u; // cross the millis() wrap during the first sample
    auto control = [&](uint8_t v) { g.accept(0xE0 | (v >> 4), 0x90 | (v & 15), now); };
    auto expect = [&](const char *text) {
        for (unsigned y = 0; y < 20; ++y)
            for (unsigned x = 0; x < 320; ++x) {
                bool ink = text && x >= 248 && x < 312 && y >= 8 && y < 16 &&
                    (font8x8[uint8_t(text[x/8-31])][y-8] & (128 >> (x%8)));
                assert(g.pixel(x, y, tft::palette) == (ink ? 0x07E0 : 0));
            }
    };
    int first, len;
    control(0x4E);
    control(0x4F);
    while (g.nextSpan(now+5, first, len, 40)) {}
    expect(nullptr);
    g.toggleFps();
    assert(g.nextSpan(now+5, first, len, 40) && first == 71 && len == 8);
    expect(" 0.0 FPS");
    control(0x4D);
    for (int frame = 1; frame <= 4; ++frame) {
        now += 250;
        // Two separate bursts, several changed pixels, one held-key poll.
        for (int low : {0xC0, 0xC4})
            for (int cmd : {0xB0, 0, low, frame, 0xC2, 0xEF}) g.burstLatched(cmd,now);
        control(0x4D);
    }
    expect(" 4.0 FPS");
    g.invalidate(); // SPI retries and unchanged writes must not count
    for (int cmd : {0xB0, 0, 0xC0, 4, 0xC2, 0xEF}) g.burstLatched(cmd,now);
    now += 1000;
    control(0x4D);
    expect(" 0.0 FPS");
    control(0x4C);
    expect(nullptr);
    g.toggleFps();
    control(0x4D);
    for (int frame = 0; frame < 3; ++frame) {
        now += 400;
        control(0x71); // CGA XOR
        control(0x4D);
    }
    expect(" 2.5 FPS");
    while (g.nextSpan(now+5, first, len, 40)) {}
    now += 3000;
    assert(g.nextSpan(now, first, len, 40) && first == 71 && len == 8);
    expect(" 0.0 FPS");
    g.toggleFps();
    assert(g.nextSpan(now, first, len, 40) && first == 71 && len == 8);
    expect(nullptr);
    assert(g.color(0,20) == 3);
}

int main() {
    checkFps();
    auto &screen = tft::screen;
    screen.accept(0xE4,0x96, millis());
    screen.accept(0xA1,0x9E, millis());
    screen.accept(0xC4,0x91, millis()); // yellow A on blue
    assert(screen.page[0].ch == 'A' && screen.page[0].attr == 0x1E);
    screen.accept(0xE4,0x97, millis()); // hide cursor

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
    auto put = [&](uint8_t v){ screen.accept(0x80 | (v >> 4), 0x90 | (v & 15), millis()); };
    for (int line = 0; line < 30; ++line) {
        put('A'+line); put(13); put(10);
    }
    assert(screen.page[0].ch == 'B' && screen.y == 29 && screen.x == 0);
    put('X'); put(8); put('Y');
    assert(screen.page[1160].ch == 'Y');
    screen.accept(0xE2, 0x97, millis()); // x=39
    put('Z');
    assert(screen.page[1159].ch == 'Z' && screen.x == 0 && screen.y == 29);
    int first, length;
    assert(screen.nextSpan(millis()+24, first, length));
    assert(screen.glyph(0,0) == font8x8['C'][0]);
    // A scroll arriving during a redraw must not change its remaining rows.
    TextScreen busy;
    busy.clear();
    busy.accept(0xe4, 0x97, 0);
    for (int row = 0; row < 30; ++row)
        for (int col = 0; col < 40; ++col)
            busy.accept(0xc4, 0x91 + row%2, 0);
    for (int row = 0; row < 30; ++row) {
        assert(busy.nextSpan(row, first, length));
        assert(first == row*40 && length == 40);
        if (!row) busy.accept(0x80, 0x9a, 0); // LF while sending the first row
        for (int line = 0; line < 8; ++line)
            assert(busy.glyph(first,line) == font8x8['A'+row%2][line]);
    }
    for (int row = 0; row < 30; ++row) {
        assert(busy.nextSpan(50+row, first, length));
        assert(first == row*40 && length == 40);
        for (int line = 0; line < 8; ++line)
            assert(busy.glyph(first,line) == font8x8[row == 29 ? ' ' : 'B'-row%2][line]);
    }
    assert(!busy.nextSpan(100,first,length));

    // Two scrolls spanning millis() rollover should send a single page.
    // Ordinary typing after that page must not wait for another quiet gap.
    TextScreen batched;
    batched.clear();
    const uint32_t base = UINT32_MAX - 10;
    batched.accept(0xe4, 0x97, base-100); // hide cursor
    batched.accept(0xe4, 0x95, base-100); // bottom row
    while (batched.nextSpan(base-100, first, length)) {}
    batched.accept(0x84, 0x91, base);      // A
    batched.accept(0x80, 0x9a, base);      // LF
    assert(!batched.nextSpan(base+15, first, length));
    batched.accept(0x84, 0x92, base+18);   // B
    batched.accept(0x80, 0x9a, base+20);
    assert(!batched.nextSpan(base+43, first, length));
    assert(batched.nextSpan(base+44, first, length) && first == 27*40 && length == 1);
    assert(batched.nextSpan(base+45, first, length) && first == 28*40+1 && length == 1);
    assert(!batched.nextSpan(base+46, first, length));
    batched.accept(0x84, 0x93, base+60);
    assert(batched.nextSpan(base+60, first, length) && first == 29*40+2);
    assert(!batched.nextSpan(base+60, first, length));

    // Constant LF traffic cannot indefinitely postpone the next frame.
    for (unsigned ms = 0; ms <= 100; ms += 10) {
        batched.accept(0x80, 0x9a, base+100+ms);
        assert(!batched.nextSpan(base+100+ms, first, length));
    }
    assert(batched.nextSpan(base+210, first, length) && first == 16*40);

    // Distant changes on the same line should not send the intervening cells.
    TextScreen sparse;
    sparse.clear();
    sparse.accept(0xe4, 0x97, 0);
    while (sparse.nextSpan(0, first, length)) {}
    sparse.accept(0x84, 0x91, 20);
    sparse.accept(0xe0, 0x94, 20); // three unchanged cells
    sparse.accept(0x84, 0x92, 20);
    sparse.accept(0xe2, 0x97, 20); // column 39
    sparse.accept(0xc4, 0x93, 20);
    assert(sparse.nextSpan(20, first, length) && first == 0 && length == 5);
    assert(sparse.nextSpan(21, first, length) && first == 39 && length == 1);
    assert(!sparse.nextSpan(22, first, length));
    // Padded bands share a boundary and leave the last shortcut at pixel 239.
    TextScreen monitor;
    monitor.clear();
    monitor.accept(0xe4, 0x97, 0);
    monitor.page[40] = {'A', 0x30};
    monitor.page[41] = {0xb3, 0x30};
    TextScreen::SavedPage guest;
    monitor.save(guest);
    monitor.accept(0xe4, 0x9b, 0);
    while (monitor.nextSpan(0, first, length)) {
        assert(length * monitor.height(first/40) * 16 <= tft::RowSPI::rowBytes);
    }
    assert(monitor.top(0) == 0 && monitor.top(1) == 12 && monitor.top(2) == 24);
    assert(monitor.top(29) == 228 && monitor.top(30) == 240);
    assert(!monitor.glyph(40, -2) && !monitor.glyph(40, 9));
    assert(monitor.glyph(41, 8) == font8x8[0xb3][0]);
    monitor.restore(guest);
    assert(monitor.nextSpan(20, first, length) && first == 0);
    for (int r = 0; r <= 30; ++r) assert(monitor.top(r) == r*8);
    // Graphics mode, including both CGA banks and the last visible pixel.
    auto video = [&](uint8_t op, uint8_t v) {
        tft::accept(op | (v >> 4), 0x90 | (v & 15), millis());
    };
    auto &g = tft::graphics;
    video(0xE0, 0x4C);
    assert(g.active);
    video(0xE0, 0x80);
    video(0xA0, 0);
    video(0xC0, 0x1B);
    video(0xC0, 0xFF);
    assert(g.color(0,20) == 0 && g.color(1,20) == 3 && g.color(2,20) == 5);
    assert(g.color(3,20) == 7 && g.color(4,20) == 7 && g.color(3,21) == 0);
    video(0xE0, 0xBF);
    video(0xA0, 0x3F);
    video(0xE0, 0x6E); // pixel 319,199 = 2
    video(0xE0, 0xC1); // blue background, green/red/brown
    assert(g.color(319,219) == 4 && g.color(318,219) == 1);
    assert(g.color(319,220) == 0 && g.color(0,19) == 0);
    while (g.nextSpan(millis()+5, first, length, 40)) {}
    video(0xE0, 0x7F); // XOR with 3
    assert(g.color(319,219) == 2);
    assert(g.nextSpan(millis()+5, first, length, 40));
    assert(first == 27 * 40 + 39 && length == 1);
    assert(!g.nextSpan(millis()+5, first, length, 40));
    tft::draw(first, length, true);
    assert(tft::pixels[62] == 5 && tft::pixels[63] == 0x40);
    video(0xE0, 0x4E); // 320x200, 8-bit indices
    assert(g.active && g.vga);
    video(0x80, 0xFC);
    video(0xA0, 0xFD);
    video(0xC0, 0xFF); // 6-bit red
    video(0xC0, 0x20);
    video(0xC0, 0x02);
    video(0xC0, 0xFF); // past the DAC, must not wrap
    assert(!g.pixel(0,20,tft::palette));
    while (g.nextSpan(millis()+5, first, length, 40)) {}
    video(0x80, 0xF9);
    video(0xA0, 0xFF);
    video(0xC0, 0xFF); // last pixel
    assert(g.nextSpan(millis()+5, first, length, 40));
    assert(first == 27 * 40 + 39 && length == 1);
    tft::draw(first, length, true);
    assert(tft::pixels[62] == 0xFC && tft::pixels[63] == 1);
    video(0xC0, 63); // FA00h, change index 0 without touching any pixels
    assert(g.pixel(0,20,tft::palette) == 0xF800);
    assert(!g.pixel(0,19,tft::palette) && !g.pixel(319,220,tft::palette));
    assert(g.nextSpan(millis()+5, first, length, 40));
    uint8_t ack;
    assert(!g.burstReply(0xB0, ack)); // mode 13h without a 4Fh probe
    video(0xE0, 0x4F);
    auto packet = [&](const std::vector<uint8_t> &commands) {
        unsigned i = 0;
        for (auto cmd : commands) {
            assert(g.burstReply(cmd, ack));
            const uint8_t expected = i == 0 ? 0x7F : i == 1 ? 0x70 : cmd;
            assert(ack == expected);
            assert(g.burstReply(cmd, ack) && ack == expected); // U8 busy
            g.burstLatched(cmd, millis());
            ++i;
        }
    };
    // A row of 256 repeated colors. Nothing becomes visible before EFh.
    std::vector<uint8_t> run = {0xB0, 0, 0xC0};
    for (unsigned i = 0; i < 8; ++i) {
        run.push_back(1);
        run.push_back(0xDE);
    }
    packet(run);
    assert(g.receiving() && !g.burstReply(0xF0, ack));
    assert(g.pixel(255,20,tft::palette) == 0xF800);
    g.burstLatched(0xEF, millis());
    assert(!g.receiving() && !g.pixel(255,20,tft::palette));
    assert(g.pixel(256,20,tft::palette) == 0xF800);
    packet({0xBF,0x67,0xDD,0,63,0,0xEF}); // FCFDh, green entry 255
    packet({0xBF,0x4F,0xDF,0xE3,0xDF,0xEF}); // F9FFh, final pixel
    assert(g.pixel(319,219,tft::palette) == 0x07E0);
    packet({0xBF,0x67,0xDD,63,0xC2,0xEF}); // overrun, discard whole span
    assert(g.pixel(319,219,tft::palette) == 0x07E0);
    packet(run);
    g.burstLatched(0xC0, millis()); // 257th index
    assert(!g.receiving() && !g.burstReply(0xB0, ack));
    video(0xE0, 0x4C);
    assert(!g.vga && !g.color(319,219));
    video(0xE0, 0x46);
    assert(!g.active && screen.page[0].ch == ' ');
    // An IRQ survives every latch update in a complete TFT transfer.
    assert(!irqEdges && !nmiEdges);
    tft::pulseNmi();
    assert(nmiEdges == 1 && !enabled && flags == 11);
    tft::setIrq(true);
    irqExpected = true;
    tft::pulseNmi();
    assert(nmiEdges == 2 && irqEdges == 1 && flags == 27);
    tft::setIrq(true);
    tft::draw(0, 1);
    assert(enabled && flags == 0x1b && irqEdges == 1);
    irqExpected = false;
    tft::setIrq(false);
    assert(flags == 11 && !enabled && gpio_get_level(GPIO_NUM_0));
    tft::setIrq(true);
    assert(irqEdges == 2);
    tft::setIrq(false);
    // A held BOOT switch must not hang the mailbox.
    riseUs = 100000;
    tft::begin();
    tft::end();
    assert(!gpio_get_level(GPIO_NUM_0) && timeUs - releasedAt < 3000);
}
