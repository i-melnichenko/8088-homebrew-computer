#include "../src/hid_keys.h"
#include <cassert>
#include <vector>

// The expected codes come from running the keyboard BIOS of the IBM PC/XT
// (01/10/86) with the scan codes of the same keys.
constexpr uint8_t ctrl = 1, shift = 2, alt = 4, rightCtrl = 16, rightShift = 32, rightAlt = 64;
constexpr int none = -1;

int main() {
    HidKeys keys;
    std::vector<uint16_t> codes;
    auto emit = [&](uint16_t c){codes.push_back(c);};
    auto report = [&](uint8_t mods, uint8_t a, uint8_t b) {
        uint8_t data[] = {mods,0,a,b,0,0,0,0};
        assert(keys.report(data, sizeof data, emit));
    };
    auto expect = [&](std::vector<uint16_t> expected) {
        assert(codes == expected);
        codes.clear();
    };
    report(0,4,0);
    report(0,4,0);
    report(0,1,1); // rollover does not release a
    report(0,4,5);
    report(0,5,4);
    report(0,0,0);
    report(shift,4,30);
    report(0,57,0);
    report(0,57,5);
    report(rightShift,6,0);
    report(0,40,42);
    report(0,41,43);
    report(0,57,0);
    expect({0x1E61,0x3062,0x1E41,0x0221,0x3042,0x2E63,0x1C0D,0x0E08,0x011B,0x0F09});
    uint8_t extended[16] = {0, 0xAA, 4};
    assert(!keys.report(extended, 7, emit));
    assert(!keys.report(extended, 8, emit));
    extended[1] = 0;
    assert(!keys.report(extended, sizeof extended, emit));
    report(0,0,0);
    expect({});

    const struct { uint8_t usage; int plain, shifted, control, alternate; } table[] = {
        {4,  0x1E61,0x1E41,0x1E01,0x1E00}, {6,  0x2E63,0x2E43,0x2E03,0x2E00}, // A, C
        {29, 0x2C7A,0x2C5A,0x2C1A,0x2C00}, {30, 0x0231,0x0221,none,  0x7800}, // Z, 1
        {31, 0x0332,0x0340,0x0300,0x7900}, {39, 0x0B30,0x0B29,none,  0x8100}, // 2, 0
        {40, 0x1C0D,0x1C0D,0x1C0A,0x1CF0}, {41, 0x011B,0x011B,0x011B,0x01F0}, // Enter, Esc
        {42, 0x0E08,0x0E08,0x0E7F,0x0EF0}, {43, 0x0F09,0x0F00,0x9400,0xA500}, // Backspace, Tab
        {44, 0x3920,0x3920,0x3920,0x3920}, {45, 0x0C2D,0x0C5F,0x0C1F,0x8200}, // Space, -
        {49, 0x2B5C,0x2B7C,0x2B1C,0x2BF0}, {50, 0x2B23,0x2B7E,0x2B1C,0x2BF0}, // \, #
        {58, 0x3B00,0x5400,0x5E00,0x6800}, {67, 0x4400,0x5D00,0x6700,0x7100}, // F1, F10
        {68, 0x8500,0x8700,0x8900,0x8B00}, {69, 0x8600,0x8800,0x8A00,0x8C00}, // F11, F12
        {70, none,  none,  0x7200,none  }, {72, none,  none,  0x0000,none  }, // Print Screen, Pause
        {76, 0x53E0,0x53E0,0x93E0,0xA300}, {74, 0x47E0,0x47E0,0x77E0,0x9700}, // Delete, Home
        {82, 0x48E0,0x48E0,0x8DE0,0x9800}, {80, 0x4BE0,0x4BE0,0x73E0,0x9B00}, // Up, Left
        {84, 0xE02F,0xE02F,0x9500,0xA400}, {85, 0x372A,0x372A,0x9600,0x37F0}, // keypad / *
        {86, 0x4A2D,0x4A2D,0x8E00,0x4AF0}, {88, 0xE00D,0xE00D,0xE00A,0xA600}, // keypad - Enter
        {93, 0x4CF0,0x4C35,0x8F00,none  }, {97, 0x4900,0x4939,0x8400,none  }, // keypad 5 9
        {100,0x565C,0x567C,none,  none  },
    };
    for (auto &row : table) {
        const struct { uint8_t mods; int code; } cases[] = {
            {0,row.plain}, {shift,row.shifted}, {rightShift,row.shifted}, {ctrl,row.control},
            {rightCtrl,row.control}, {ctrl|shift,row.control}, {alt,row.alternate},
            {rightAlt,row.alternate}, {alt|shift,row.alternate}, {8,none}, {128,none},
        };
        for (auto &c : cases) {
            HidKeys fresh;
            uint8_t data[] = {c.mods,0,row.usage,0,0,0,0,0};
            assert(fresh.report(data, sizeof data, emit));
            if (c.code == none) expect({});
            else expect({uint16_t(c.code)});
        }
    }

    // Lock keys, held keys and both sides of Ctrl and Alt.
    assert(keys.flags() == 0);
    report(ctrl|rightShift,0,0);
    assert(keys.flags() == 0x0105);
    report(rightCtrl|alt|rightAlt|shift,0,0);
    assert(keys.flags() == 0x0E0E);
    report(0,83,57);
    assert(keys.flags() == 0x6060);
    report(0,71,57);
    assert(keys.flags() == 0x5070);
    report(0,0,0);
    assert(keys.flags() == 0x0070);
    report(0,97,4);  // Num Lock and Caps Lock are on
    report(shift,90,5);
    report(0,98,73); // the digit 0 does not toggle Insert, the gray key does
    assert(keys.flags() == 0x80F0);
    report(0,0,0);
    report(ctrl,83,57); // no lock with Ctrl
    assert(keys.flags() == 0x01F4);
    expect({0x4939,0x1E41,0x5000,0x3062,0x5230,0x52E0});
    keys.release(); // a lost connection keeps the locks
    assert(keys.flags() == 0x00F0);
    report(0,83,57);
    report(0,71,73);
    report(0,0,0);
    assert(keys.flags() == 0);
    expect({0x52E0});

    // A character code typed on the keypad with Alt.
    for (uint8_t usage : {90,93,92,0}) report(alt,usage,0); // 254 = 2 5 4
    expect({});
    report(0,0,0);
    expect({0x00FE});
    report(alt,89,0);
    report(alt,4,0); // another key cancels it
    report(0,0,0);
    expect({0x1E00});

    report(shift,68,79);
    report(shift,68,79);
    expect({0x8700,0x4DE0});
    assert(keys.controls() == 33);
    report(0, 79, 58);
    assert(keys.controls() == 17);
    report(0, 1, 1);
    assert(keys.controls() == 17);
    report(0, 80, 82);
    assert(keys.controls() == 10);
    report(shift, 80, 82);
    assert(keys.controls() == 42);
    report(rightShift, 0, 0);
    assert(keys.controls() == 32);
    report(0, 0, 0);
    assert(!keys.controls());

    // The last key pressed repeats until its release or another press.
    codes.clear();
    auto repeat = [&] { keys.repeat(emit); };
    report(0,4,0);
    repeat();
    report(0,4,5);
    repeat();
    report(0,4,0);      // b is released, a does not take over
    assert(!keys.repeating());
    repeat();
    report(0,4,6);
    report(shift,4,6);  // neither does a modifier
    repeat();
    report(shift,4,7);
    report(0,4,7);      // releasing Shift changes the character
    repeat();
    expect({0x1E61,0x1E61,0x3062,0x3062,0x2E63,0x2044,0x2064});
    report(0,1,1);
    assert(keys.repeating() == 7);
    keys.release();
    assert(!keys.repeating());
    report(0,57,0);     // Caps Lock toggles once
    repeat();
    assert(keys.flags() == 0x4040);
    report(0,0,0);
    report(0,57,0);
    report(0,73,0);     // and so does Insert
    repeat();
    report(ctrl,0,0);
    report(ctrl,72,0);  // Ctrl+Break
    repeat();
    expect({0x52E0,0x0000});
}
