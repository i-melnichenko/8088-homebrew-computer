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
#include "tft.h"
#include "ota_panel.h"

static void checkMenuFrames() {
    TextScreen s;
    int start, length;
    auto control = [&](uint8_t v) { s.accept(0xE0 | (v >> 4), 0x90 | (v & 15), 0); };
    auto begin = [&]() {
        control(0x57);
        control(0x46);
        control(0x47);
        s.accept(0xA7, 0x90, 0); // the page takes the color set before 4Bh
        control(0x4B);
        control(0x59); // legacy split command must have no effect
        s.label(0, 0, 0x1F, " MAIN MENU");
    };
    begin();
    s.label(0, 2, 0x1F, " \x10 Boot            ");
    s.label(21, 2, 0x71, "Drive A");
    assert(!s.nextSpan(50, start, length));
    control(0x58);
    while (s.nextSpan(100, start, length)) {}
    assert(s.color(23*40+39) == 0x70 && s.color(1*40+20) == 0x70 && s.color(3*40+19) == 0x70);
    // A selected row is ordinary text. No generated cells in either gap.
    assert(s.color(2*40) == 0x1F && s.color(2*40+18) == 0x1F);
    for (int row : {1, 3}) {
        for (int x = 0; x < 19; ++x) {
            assert(s.color(row*40+x) == 0x70);
            for (int line = 0; line < 8; ++line) assert(!s.glyph(row*40+x, line));
        }
    }

    control(0x57); // moving the highlight must not publish the gap between rows
    s.label(0, 2, 0x70, "   Boot            ");
    assert(!s.nextSpan(200, start, length));
    s.label(0, 4, 0x1F, " \x10 Smart IO        ");
    control(0x58);
    assert(s.nextSpan(250, start, length) && start == 2*40);
    assert(s.color(1*40) == 0x70 && s.color(3*40) == 0x70 && s.color(5*40) == 0x70);
    begin(); // allow the old SPI transfer to finish while receiving another page
    while (s.nextSpan(300, start, length)) assert(start/40 == 4);
    assert(s.color(4*40) == 0x1F);
    s.label(1, 3, 0xF0, " text in a field   ");
    s.label(1, 4, 0x70, " next line         ");
    assert(!s.nextSpan(400, start, length));
    control(0x58);
    while (s.nextSpan(450, start, length)) assert(start/40 <= 5);
    assert(s.glyph(4*40+2, 0) == font8x8['n'][0] && s.color(4*40+2) == 0x70); // no padding

    // A full-width selection also leaves the following line intact.
    control(0x57); control(0x46); control(0x47);
    s.accept(0xA7, 0x90, 0);
    control(0x4B);
    s.label(0, 2, 0x1F, " \x10 A.IMG                                ");
    s.label(3, 3, 0x70, "B.IMG");
    control(0x58);
    while (s.nextSpan(480, start, length)) {}
    assert(s.color(1*40) == 0x70 && s.color(3*40) == 0x70 && s.glyph(3*40+3, 0) == font8x8['B'][0]);

    control(0x57); // an interrupted update cannot freeze the OS console
    control(0x54);
    assert(s.nextSpan(500, start, length) && s.cols == 80);
}

// A fill changes cells only. Neither screen geometry nor the cursor moves.
static void checkFill(bool wide) {
    TextScreen s;
    s.clear(wide);
    int start, length;
    s.accept(0xE4, 0x97, 0);
    s.x = 7;
    s.y = 12;
    s.label(0, 12, 7, "Text");
    while (s.nextSpan(100, start, length)) {}
    s.accept(0xE4, 0x9B, 0);
    assert(s.x == 7 && s.y == 12 && s.cols == (wide ? 80 : 40));
    assert(s.nextSpan(200, start, length) && start == 12*s.cols && length == 4);
    assert(!s.nextSpan(200, start, length));
    s.attr = 0x70;
    s.accept(0xE4, 0x9B, 0);
    while (s.nextSpan(300, start, length)) {}
    for (int row = 0; row < s.rows; ++row) {
        assert(s.top(row) == row*240/25);
        assert(s.inset(row) == (s.height(row)-8)/2);
        for (int x = 0; x < s.cols; ++x)
            assert(s.color(row*s.cols+x) == 0x70 && s.page[row*s.cols+x].ch == ' ');
    }
}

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
    assert(g.color(0,20) == 11); // the mode starts with bright colors
}

static void checkBanner(bool wide) {
    TextScreen screen;
    screen.clear(wide);
    const int col = (screen.cols - 40) / 2;
    const int cell = 23 * screen.cols + col;
    screen.label(col, 23, 0x07, "Original");
    auto paint = [&](uint32_t now) {
        int first, length;
        while (screen.nextSpan(now, first, length)) {}
    };
    const uint32_t start = 0xFFFFFF00;
    screen.banner({"BLE  Test", "Type 001234 and press Enter", start, 1000, 0});
    paint(start);
    assert(screen.page[cell].ch == 'O');
    assert(screen.color(cell - screen.cols) == 0x1F && screen.color(cell) == 0x1E);
    for (int line = 0; line < 8; ++line)
        assert(screen.glyph(cell+5,line) == (wide ? narrowGlyph('0',line) : font8x8['0'][line]));
    screen.label(col, 23, 0x0B, "New text");
    paint(start + 950);
    assert(screen.color(cell) == 0x1E && screen.page[cell].ch == 'N');
    paint(start + 1000);
    assert(screen.color(cell) == 0x0B && screen.color(cell - screen.cols) == 7);

    const int left = screen.cols - 20;
    const uint32_t connected = start + 1300;
    screen.label(left, 0, 0x1F, "Original");
    screen.banner(keyboard::Banner::success("Keyboard connected", connected, 1800));
    paint(connected);
    assert(screen.color(left-1) == 7 && screen.color(cell) == 0x0B);
    assert(screen.glyph(0, 7) == 255); // DOS cursor outside the badge
    for (int i = 0; i < 20; ++i) {
        assert(screen.color(left+i) == 0x2F);
        const uint8_t ch = " Keyboard connected "[i];
        for (int line = 0; line < 8; ++line)
            assert(screen.glyph(left+i,line) == (wide ? narrowGlyph(ch,line) : font8x8[ch][line]));
    }
    screen.label(left, 0, 0x0E, "Updated");
    paint(connected + 1700);
    assert(screen.color(left) == 0x2F && screen.page[left].ch == 'U');
    paint(connected + 1800);
    assert(screen.color(left) == 0x0E);
    assert(screen.glyph(left, 2) == (wide ? narrowGlyph('U',2) : font8x8['U'][2]));

    screen.clear();
    screen.accept(0xE4,0x97,0);
    screen.accept(0xE4,0x9B,0);
    screen.label(0, 0, 0x1F, " MAIN MENU                              ");
    screen.banner(keyboard::Banner::success("Keyboard connected", connected + 2000, 1800));
    paint(connected + 2000);
    assert(screen.color(20) == 0x2F && screen.color(19) == 0x1F);
    screen.label(34, 0, 0x4F, " FAIL ");
    paint(connected + 2100);
    assert(screen.color(35) == 0x4F && screen.color(23*40+20) == 0x2F);
}

static void checkGraphicsBanner() {
    GraphicsScreen g;
    const uint32_t start = 0xFFFFFF00;
    int first, len;
    for (int mode : {0x9C, 0x9E}) {
        g.accept(0xE4, mode, start);
        g.toggleFps();
        while (g.nextSpan(start+5, first, len, 40)) {}
        g.banner(keyboard::Banner::success("Keyboard connected", start, 1800));
        assert(g.nextSpan(start+10, first, len, 40) && first == 20 && len == 20);
        assert(g.pixel(159, 0, tft::palette) == 0 && g.pixel(160, 0, tft::palette) == tft::palette[2]);
        assert(g.pixel(168, 0, tft::palette) == tft::palette[15]); // K
        assert(!g.nextSpan(start+1799, first, len, 40));
        assert(g.nextSpan(start+1800, first, len, 40) && first == 20 && len == 20);
        assert(g.pixel(160, 0, tft::palette) == 0);
        g.banner({"BLE  Test", "Type 001234 and press Enter", start+2000, 1000, 0});
        assert(g.nextSpan(start+2000, first, len, 40) && first == 28*40 && len == 40);
        assert(g.nextSpan(start+2000, first, len, 40) && first == 29*40 && len == 40);
        assert(g.pixel(319, 239, tft::palette) == tft::palette[1]);
        g.banner(keyboard::Banner::success("Keyboard saved", start+2100, 3000));
        assert(g.nextSpan(start+2100, first, len, 40) && first == 24 && len == 16);
        assert(g.pixel(319, 239, tft::palette) == 0);
        while (g.nextSpan(start+5100, first, len, 40)) {}
    }
}

// Only a change of the video mode shows its name, for 3 seconds.
static void checkModeBadge() {
    auto &screen = tft::screen;
    auto &g = tft::graphics;
    uint32_t now = 0xFFFFF000; // cross the millis() wrap while a badge is visible
    int first, len;
    auto word = [&](uint8_t op, uint8_t v) { tft::accept(op | (v >> 4), 0x90 | (v & 15), now); };
    auto paint = [&](uint32_t at) {
        if (g.active) while (g.nextSpan(at, first, len, 40)) {}
        else while (screen.nextSpan(at, first, len)) {}
    };
    auto text = [&](const char *name) { // the badge or the cells of the page
        const int width = name ? strlen(name) : 0;
        for (int x = screen.cols - 20; x < screen.cols; ++x) {
            const int i = x - (screen.cols - width);
            const uint8_t ch = i >= 0 ? name[i] : screen.page[x].ch;
            assert(screen.color(x) == (i >= 0 ? 0x1F : screen.page[x].attr));
            for (int line = 0; line < 8; ++line)
                assert(screen.glyph(x, line) == (screen.cols == 80 ? narrowGlyph(ch, line) : font8x8[ch][line]));
        }
    };
    auto border = [&](const char *name) {
        const unsigned left = 40 - (name ? strlen(name) : 0);
        for (unsigned y = 0; y < 20; ++y) for (unsigned x = 0; x < 320; ++x) {
            const bool badge = y < 8 && x/8 >= left;
            const bool ink = badge && (font8x8[uint8_t(name[x/8-left])][y] & (128 >> (x%8)));
            assert(g.pixel(x, y, tft::palette) == (badge ? tft::palette[ink ? 15 : 1] : 0));
        }
    };

    word(0xE0, 0x54);
    word(0xE0, 0x46);
    now += 5000;
    paint(now);
    paint(now + 100);
    text(nullptr);
    word(0xE0, 0x46); // the menu clears the page without a change of the mode
    paint(now + 200);
    text(nullptr);

    word(0xE0, 0x54);
    word(0xE0, 0x47);
    paint(now + 300);
    text(" 80x25 TEXT ");
    screen.label(66, 0, 0x4E, "Program title");
    assert(screen.page[70].ch == 'r' && screen.page[70].attr == 0x4E);
    const uint32_t changed = now;
    now += 2000;
    word(0xE0, 0x54); // the same mode does not extend the notice
    word(0xE0, 0x47);
    screen.label(66, 0, 0x4E, "Program title");
    paint(changed + 2980); // text frames are at least 12 ms apart
    text(" 80x25 TEXT ");
    paint(changed + 3000);
    text(nullptr);
    assert(screen.color(70) == 0x4E);

    // Neither a pairing prompt nor the keyboard badge loses its place.
    now = changed + 5000;
    word(0xE0, 0x46);
    screen.banner({"BLE  Test", "Type 001234 and press Enter", now, 60000, 0});
    paint(now + 100);
    text(" 40x25 TEXT ");
    assert(screen.color(22*40) == 0x1F && screen.color(23*40) == 0x1E);
    screen.banner(keyboard::Banner::success("Keyboard connected", now + 200, 1800));
    paint(now + 200);
    for (int x = 20; x < 40; ++x) assert(screen.color(x) == 0x2F);
    paint(now + 2000);
    text(" 40x25 TEXT ");
    paint(now + 3000);
    text(nullptr);

    for (bool vga : {false, true}) {
        const char *name = vga ? " 320x200 VGA " : " 320x200 CGA ";
        now += 5000;
        word(0xE0, vga ? 0x4E : 0x4C);
        paint(now + 100);
        border(name);
        const uint32_t start = now;
        now += 1000;
        word(0xE0, vga ? 0x4E : 0x4C); // clears the page again
        paint(start + 2999);
        border(name);
        assert(g.nextSpan(start + 3000, first, len, 40) && first == 27 && len == 13);
        assert(!g.nextSpan(start + 3000, first, len, 40));
        border(nullptr);
    }
    now += 5000;
    word(0xE0, 0x4C);
    g.toggleFps();
    g.banner({"BLE  Test", "Type 001234 and press Enter", now, 60000, 0});
    paint(now + 100);
    assert(g.pixel(319, 0, tft::palette) == tft::palette[1]);
    assert(g.pixel(319, 239, tft::palette) == tft::palette[1]); // prompt
    unsigned green = 0;
    for (unsigned y = 8; y < 16; ++y) for (unsigned x = 248; x < 312; ++x)
        green += g.pixel(x, y, tft::palette) == 0x07E0;
    assert(green); // FPS counter below the badge
    g.banner(keyboard::Banner::success("Keyboard connected", now + 200, 1800));
    assert(g.pixel(160, 0, tft::palette) == tft::palette[2]);
    paint(now + 2000);
    assert(g.pixel(160, 0, tft::palette) == 0 && g.pixel(319, 0, tft::palette) == tft::palette[1]);
    paint(now + 3000);
    assert(g.pixel(319, 0, tft::palette) == 0);

    // RESET leaves graphics without a video word. The menu announces 40x25.
    now += 5000;
    tft::closeGraphics();
    paint(now);
    text(nullptr);
    word(0xE0, 0x54);
    word(0xE0, 0x46);
    paint(now + 100);
    text(" 40x25 TEXT ");
    now += 5000;
    paint(now);
    text(nullptr);
}

// Teletype keeps the color of its cells. A new row takes the one at the cursor.
static void checkTeletype(bool wide) {
    TextScreen s;
    s.clear(wide);
    const int last = 24*s.cols;
    auto put = [&](uint8_t ch) { s.accept(0x80 | (ch >> 4), 0x90 | (ch & 15), 0); };
    for (int i = 0; i < s.cols; ++i) s.page[last+i] = {'-', uint8_t(i)};
    s.attr = 0x4F;
    s.x = 5;
    s.y = 24;
    put('A');
    assert(s.page[last+5].ch == 'A' && s.page[last+5].attr == 5 && s.x == 6);
    put(10);
    assert(s.x == 6 && s.y == 24 && s.page[last-s.cols+5].ch == 'A');
    for (int i = 0; i < s.cols; ++i)
        assert(s.page[last+i].ch == ' ' && s.page[last+i].attr == 6);
    s.page[last].attr = 0x1E; // after a wrap the cursor is in column 0
    s.x = s.cols-1;
    put('B');
    assert(s.x == 0 && s.page[last-1].ch == 'B' && s.page[last-1].attr == 6);
    assert(s.page[last].attr == 0x1E && s.page[last+s.cols-1].attr == 0x1E);
}

// Scroll windows of every shape and compare them with a row-by-row copy.
static void checkWindows(bool wide) {
    TextScreen s;
    s.clear(wide);
    const int cols = s.cols;
    auto control = [&](uint8_t v) { s.accept(0xE0 | (v >> 4), 0x90 | (v & 15), 100); };
    auto position = [&](int row, int col) {
        control(col < 40 ? col : 0x80 + col - 40);
        control(40 + row);
        assert(s.x == col && s.y == row);
    };
    unsigned seed = 1;
    auto random = [&](int n) { return int((seed = seed * 1103515245u + 12345u) >> 16) % n; };
    std::vector<TextScreen::Cell> before(cols * 25);
    for (int pass = 0; pass < 3000; ++pass) {
        for (int i = 0; i < cols * 25; ++i)
            before[i] = s.page[i] = {uint8_t(random(256)), uint8_t(random(256))};
        const int top = random(25), left = random(cols);
        const int bottom = top + random(25 - top), right = left + random(cols - left);
        const int lines = random(25), height = bottom - top + 1;
        const bool down = random(2);
        s.attr = 0x1E;
        position(top, left);
        control(0x5A);
        position(bottom, right);
        control((down ? 0xE0 : 0xC0) + lines);
        assert(s.x == right && s.y == bottom && s.attr == 0x1E);
        for (int row = 0; row < 25; ++row) for (int col = 0; col < cols; ++col) {
            TextScreen::Cell want = before[row*cols + col];
            if (row >= top && row <= bottom && col >= left && col <= right) {
                const int from = down ? row - lines : row + lines;
                const bool moved = lines && lines < height && from >= top && from <= bottom;
                want = moved ? before[from*cols + col] : TextScreen::Cell{' ', 0x1E};
            }
            const auto &cell = s.page[row*cols + col];
            assert(cell.ch == want.ch && cell.attr == want.attr);
        }
    }
    // A corner behind the cursor, also one left by the other width, does nothing.
    s.label(0, 0, 7, "Text");
    position(5, 5);
    control(0x5A);
    position(4, 39);
    control(0xC0);
    position(24, cols - 1);
    control(0x5A);
    control(wide ? 0x46 : 0x54);
    s.label(0, 0, 7, "Text");
    position(24, wide ? 39 : 38);
    control(0xC0);
    assert(s.page[0].ch == 'T' && s.page[3].ch == 't');

    // The panel receives the moved rows after the text that follows them.
    int start, length;
    s.clear(wide);
    control(0x47);
    s.label(0, 3, 7, "Row");
    while (s.nextSpan(200, start, length)) {}
    position(1, 0);
    control(0x5A);
    position(23, cols - 1);
    control(0xC1);
    assert(!s.nextSpan(110, start, length));
    assert(s.nextSpan(300, start, length) && start == 2*cols && length == 3);
    assert(s.nextSpan(300, start, length) && start == 3*cols && length == 3);
    assert(!s.nextSpan(300, start, length));
}

int main() {
    checkMenuFrames();
    checkFill(false);
    checkFill(true);
    checkTeletype(false);
    checkTeletype(true);
    checkWindows(false);
    checkWindows(true);
    checkBanner(false);
    checkBanner(true);
    checkGraphicsBanner();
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
    for (int row = 0; row < 25; ++row) {
        const int top = row*240/25, height = (row+1)*240/25 - top;
        const int span = 4*8/height;
        for (int col = 0; col < 40; col += span) {
            const int width = 8 * (col + span <= 40 ? span : 40 - col);
            expect(0x2A); data(col*8); data(col*8+width-1);
            expect(0x2B); data(top); data(top+height-1);
            expect(0x2C);
            for (int y = 0; y < height; ++y) {
                int line = y - (height-8)/2;
                for (int x = 0; x < width; ++x) {
                    bool letter = !row && !col && x < 8;
                    bool ink = letter && line >= 0 && line < 8 && (font8x8['A'][line] & (128 >> x));
                    data(ink ? 0xFFEA : letter ? 0x0015 : 0);
                }
            }
        }
    }
    assert(pos == stream.size() && clocks == 8 * pos);
    screen.clear();
    auto put = [&](uint8_t v){ screen.accept(0x80 | (v >> 4), 0x90 | (v & 15), millis()); };
    for (int line = 0; line < 25; ++line) {
        put('A'+line); put(13); put(10);
    }
    assert(screen.page[0].ch == 'B' && screen.y == 24 && screen.x == 0);
    put('X'); put(8); put('Y');
    assert(screen.page[960].ch == 'Y');
    screen.accept(0xE2, 0x97, millis()); // x=39
    put('Z');
    assert(screen.page[959].ch == 'Z' && screen.x == 0 && screen.y == 24);
    int first, length;
    assert(screen.nextSpan(millis()+24, first, length));
    assert(screen.glyph(0,0) == font8x8['C'][0]);
    // A scroll arriving during a redraw must not change its remaining rows.
    TextScreen busy;
    busy.clear();
    busy.accept(0xe4, 0x97, 0);
    for (int row = 0; row < 25; ++row)
        for (int col = 0; col < 40; ++col)
            busy.accept(0xc4, 0x91 + row%2, 0);
    for (int pass = 0; pass <= 1; ++pass) {
        int seen = 0;
        while (busy.nextSpan(pass * 50, first, length)) {
            const int row = first/40;
            assert(first == seen && length > 0 && first%40 + length <= 40);
            if (!pass && !first) busy.accept(0x80, 0x9a, 0); // LF during first row
            const int ch = pass ? (row == 24 ? ' ' : 'B'-row%2) : 'A'+row%2;
            for (int line = 0; line < 8; ++line)
                assert(busy.glyph(first,line) == font8x8[ch][line]);
            seen += length;
        }
        assert(seen == 25 * 40);
    }
    assert(!busy.nextSpan(100,first,length));

    // Two scrolls spanning millis() rollover should send a single page.
    // Ordinary typing after that page must not wait for another quiet gap.
    TextScreen batched;
    batched.clear();
    const uint32_t base = UINT32_MAX - 10;
    batched.accept(0xe4, 0x97, base-100); // hide cursor
    batched.accept(0xe4, 0x90, base-100); // bottom row
    while (batched.nextSpan(base-100, first, length)) {}
    batched.accept(0x84, 0x91, base);      // A
    batched.accept(0x80, 0x9a, base);      // LF
    assert(!batched.nextSpan(base+15, first, length));
    batched.accept(0x84, 0x92, base+18);   // B
    batched.accept(0x80, 0x9a, base+20);
    assert(!batched.nextSpan(base+43, first, length));
    assert(batched.nextSpan(base+44, first, length) && first == 22*40 && length == 1);
    assert(batched.nextSpan(base+45, first, length) && first == 23*40+1 && length == 1);
    assert(!batched.nextSpan(base+46, first, length));
    batched.accept(0x84, 0x93, base+60);
    assert(batched.nextSpan(base+60, first, length) && first == 24*40+2);
    assert(!batched.nextSpan(base+60, first, length));

    // Constant LF traffic cannot indefinitely postpone the next frame.
    for (unsigned ms = 0; ms <= 100; ms += 10) {
        batched.accept(0x80, 0x9a, base+100+ms);
        assert(!batched.nextSpan(base+100+ms, first, length));
    }
    assert(batched.nextSpan(base+210, first, length) && first == 11*40);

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
    // The full 25-row text grid fits the SPI buffer and ends at pixel 239.
    TextScreen monitor;
    monitor.clear();
    monitor.accept(0xe4, 0x97, 0);
    TextScreen::SavedPage guest;
    monitor.page[40] = {'A', 0x30};
    monitor.save(guest);
    monitor.accept(0xe4, 0x9b, 0);
    monitor.page[40] = {'A', 0x70};
    monitor.page[41] = {0xb3, 0x78};
    while (monitor.nextSpan(0, first, length)) {
        assert(length * monitor.height(first/40) * 16 <= tft::RowSPI::rowBytes);
    }
    assert(monitor.top(0) == 0 && monitor.top(1) == 9 && monitor.top(2) == 19);
    assert(monitor.top(24) == 230 && monitor.top(25) == 240);
    for (int r = 1; r < 24; ++r) assert(monitor.height(r) == 9 || monitor.height(r) == 10);
    assert(!monitor.glyph(40, -2) && !monitor.glyph(40, 9));
    assert(monitor.glyph(41, 8) == font8x8[0xb3][0]);
    monitor.restore(guest);
    assert(monitor.nextSpan(20, first, length) && first == 0);
    for (int r = 0; r <= 25; ++r) assert(monitor.top(r) == r*240/25);

    // Rev 1 mirrors the updater snapshot without an F5 session.
    network::Status update = {};
    auto panel = [&](network::State state, int row, const char *left, const char *right = "") {
        update.state = state;
        drawOtaPanel(monitor, update, millis());
        const auto *cell = monitor.page + row * monitor.cols;
        const int n = strlen(right);
        assert(int(strlen(left)) + n <= monitor.cols - 2);
        for (int i = 0; left[i]; ++i) assert(cell[1+i].ch == uint8_t(left[i]));
        for (int i = 0; i < n; ++i) assert(cell[39-n+i].ch == uint8_t(right[i]));
        for (int i = 40; i < 24*40; ++i) assert(monitor.page[i].attr >> 4 == 7);
        assert(monitor.page[24*40].attr == 0x1F && monitor.page[24*40+39].attr == 0x1F);
    };
    strcpy(update.address, "10.0.0.12");
    panel(network::OtaLan, 0, "OTA UPDATE", "READY");
    panel(network::OtaLan, 2, "Status", "Ready for upload");
    panel(network::OtaLan, 4, "IP address", "10.0.0.12");
    panel(network::OtaLan, 6, "Host", "smart-io.local");
    panel(network::OtaLan, 11, "make smart-io-ota");
    strcpy(update.address, "192.168.4.1");
    panel(network::OtaAP, 4, "IP address", "192.168.4.1");
    panel(network::OtaAP, 6, "Network", "Fallback AP");
    panel(network::OtaAP, 10, "Get the AP password, then connect");
    panel(network::OtaAP, 11, "make smart-io-ap");
    panel(network::OtaAP, 13, "SMART_IO_HOST=192.168.4.1 \\");
    panel(network::OtaAP, 14, "make smart-io-ota");
    panel(network::OtaWriting, 2, "Status", "Writing firmware...");
    panel(network::OtaWriting, 22, "Keep power on.");
    assert(monitor.page[4*40+1].ch == ' ' && monitor.page[22*40+1].attr == 0x74);
    panel(network::OtaDone, 0, "OTA UPDATE", "DONE");
    assert(monitor.page[38].attr == 0x2F);
    panel(network::OtaDone, 2, "Status", "Update complete");
    panel(network::OtaExpired, 0, "OTA UPDATE", "ERROR");
    assert(monitor.page[38].attr == 0x4F);
    panel(network::OtaExpired, 2, "Status", "Update timed out");

    // Graphics mode, including both CGA banks and the last visible pixel.
    auto video = [&](uint8_t op, uint8_t v) {
        tft::accept(op | (v >> 4), 0x90 | (v & 15), millis());
    };
    // Change stride while the old frame is incomplete. Check the last
    // column at pixel 319, the caret, the scroll and both resume commands.
    video(0xE0, 0x54);
    assert(screen.cols == 80 && screen.cellWidth() == 4 && !screen.painting());
    assert(narrowGlyph('0', 3) != narrowGlyph('O', 3));
    assert(narrowGlyph(0xb3, 0) == 0x20 && narrowGlyph(0xba, 0) == 0x50);
    assert(narrowGlyph(0xb1, 0) == 0x50 && narrowGlyph(0xdb, 0) == 0xf0);
    video(0xE0, 0x80);
    assert(screen.x == 40);
    video(0xE0, 0xA7);
    video(0xE0, 0x40);
    video(0xA0, 0x1E);
    video(0xC0, 'A');
    video(0xE0, 0x56);
    assert(screen.x == 79 && screen.y == 24 && screen.page[1999].ch == 'A');
    int cells = 0;
    while (screen.nextSpan(2000, first, length)) {
        const int h = screen.height(first/80);
        assert(first == cells && first%80 + length <= 80);
        assert(length * h * 8 <= tft::RowSPI::rowBytes);
        tft::raster(first, length, h);
        cells += length;
    }
    assert(cells == 2000 && screen.color(1999) == 0x1E);
    assert(screen.glyph(1999, 1) == 0x40 && screen.glyph(1999, 6) == 0xFF);
    pos = stream.size();
    tft::draw(1999, 1);
    expect(0x2A); data(316); data(319);
    expect(0x2B); data(230); data(239);
    expect(0x2C);
    assert(stream.size() == pos + 4*10*2);
    assert(tft::pixels[16] == 0 && tft::pixels[17] == 0x15);
    assert(tft::pixels[18] == 0xFF && tft::pixels[19] == 0xEA);
    put('Z');
    assert(screen.x == 0 && screen.y == 24 && screen.page[1919].ch == 'Z');
    video(0xE0, 0x55);
    assert(screen.cols == 40 && screen.x == 0 && screen.y == 0);
    video(0xE0, 0xA7);
    assert(screen.x == 0);
    video(0xE0, 0x56);
    assert(screen.cols == 80 && screen.page[1919].ch == ' ');
    auto &g = tft::graphics;
    video(0xE0, 0x4C);
    assert(g.active);
    video(0xE0, 0x80);
    video(0xA0, 0);
    video(0xC0, 0x1B);
    video(0xC0, 0xFF);
    assert(g.color(0,20) == 0 && g.color(1,20) == 11 && g.color(2,20) == 13);
    assert(g.color(3,20) == 15 && g.color(4,20) == 15 && g.color(3,21) == 0);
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
    assert(g.burstReply(0xB0, ack) && ack == 0x7F);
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
    assert(!g.receiving() && g.burstReply(0xB0, ack));
    // Rectangles repaint only the changed cells and may reach the palette.
    while (g.nextSpan(millis()+5, first, length, 40)) {}
    static RectPacket rect;
    auto fill = [&](unsigned address, unsigned width, unsigned rows, uint8_t v) {
        rect.address = address;
        rect.width = width;
        rect.rows = rows;
        memset(rect.bytes, v, sizeof rect.bytes);
        g.writeRect(rect, millis());
    };
    assert(g.rectReady(0x10) && g.rectReady(0x13) && !g.rectReady(0x14));
    fill(320 * 11 + 30, 20, 3, 2);  // rows 11..13, screen lines 31..33
    assert(g.pixel(30,30,tft::palette) == g.pixel(0,60,tft::palette));
    fill(64000 + 2 * 3, 3, 1, 0x7F); // index 2 becomes white
    assert(g.pixel(30,31,tft::palette) == 0xFFFF && g.pixel(49,33,tft::palette) == 0xFFFF);
    assert(g.pixel(29,31,tft::palette) != 0xFFFF && g.pixel(50,33,tft::palette) != 0xFFFF);
    while (g.nextSpan(millis()+5, first, length, 40)) {}
    fill(320 * 11 + 30, 20, 3, 2);
    assert(!g.nextSpan(millis()+5, first, length, 40)); // nothing changed
    rect.bytes[RectPacket::header + 25] = 1; // second row, column 35
    g.writeRect(rect, millis());
    assert(g.nextSpan(millis()+5, first, length, 40) && first == 4 * 40 + 4 && length == 1);
    assert(!g.nextSpan(millis()+5, first, length, 40));
    g.burstLatched(0xB0, millis());
    assert(!g.rectReady(0x10)); // payload of a span
    g.resetBurst();
    video(0xE0, 0x4C);
    assert(!g.burstReply(0xB0, ack) && g.rectReady(0x10));
    assert(!g.vga && !g.color(319,219));
    // Mode 04h rectangles count lines from the top and store them interlaced.
    while (g.nextSpan(millis()+5, first, length, 40)) {}
    fill(80 * 11 + 6, 3, 3, 0x1B);  // rows 11..13, screen lines 31..33
    for (unsigned y = 30; y < 35; ++y)
        for (unsigned x = 0; x < 320; ++x) {
            const bool inside = y > 30 && y < 34 && x >= 24 && x < 36;
            assert(g.color(x, y) == (inside && x % 4 ? 9 + 2 * (x % 4) : 0));
        }
    assert(g.nextSpan(millis()+5, first, length, 40) && first == 3 * 40 + 3 && length == 2);
    assert(g.nextSpan(millis()+5, first, length, 40) && first == 4 * 40 + 3 && length == 2);
    fill(80 * 11 + 6, 3, 3, 0x1B);
    assert(!g.nextSpan(millis()+5, first, length, 40)); // nothing changed
    fill(80 * 198 + 78, 4, 1, 0xFF); // the end of a line and the start of the next
    assert(g.color(319, 218) == 15 && g.color(0, 219) == 15 && g.color(7, 219) == 15 && !g.color(8, 219));
    assert(g.color(311, 218) == 0 && g.color(312, 218) == 15);
    assert(g.nextSpan(millis()+5, first, length, 40) && first == 27 * 40 && length == 40);
    video(0xE0, 0x4C);
    assert(!g.color(24 + 1, 31));
    video(0xE0, 0x54);
    assert(!g.active && screen.cols == 80);
    video(0xE0, 0x4C);
    video(0xE0, 0x46);
    assert(!g.active && screen.cols == 40 && screen.page[0].ch == ' ');
    checkModeBadge();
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
