#include "../src/hid_keys.h"
#include <cassert>
#include <string>

int main() {
    HidKeys keys;
    std::string text;
    auto emit = [&](uint8_t c){text.push_back(c);};
    auto report = [&](uint8_t mods, uint8_t a, uint8_t b) {
        uint8_t data[] = {mods,0,a,b,0,0,0,0};
        assert(keys.report(data, sizeof data, emit));
    };
    report(0,4,0);
    report(0,4,0);
    report(0,1,1); // rollover does not release a
    report(0,4,5);
    report(0,5,4);
    report(0,0,0);
    report(2,4,30);
    report(0,57,0);
    report(0,57,5);
    report(32,6,0);
    report(1,7,0);
    report(0,40,42);
    report(0,41,43);
    assert(text == "abA!Bc\r\b\x1b\t");
    uint8_t invalid[16] = {};
    assert(!keys.report(invalid, sizeof invalid, emit));
    assert(!keys.report(invalid, 7, emit));
    invalid[1] = 4;
    assert(!keys.report(invalid, 8, emit));

    text.clear();
    for (bool bios : {false,true}) {
        for (int code : {82,81,80,79,74,77,75,78,73,76,58,65,66,67,6,29}) {
            uint8_t packet[] = {uint8_t(code < 30),0,uint8_t(code),0,0,0,0,0};
            assert(keys.report(packet, sizeof packet, emit, bios));
        }
        if (!bios) assert(text.empty());
    }
    assert(text == "\x05\x06\x07\x0A\x0B\x0C\x0E\x0F\x10\x11\x12\x19\x1D\x1E\x1C\x1A");
    text.clear();
    report(0,69,0); // F12 is silent in the pairing utility
    report(0,0,0);
    uint8_t f12[] = {0,0,69,0,0,0,0,0};
    for (int i=0; i<10; ++i) assert(keys.report(f12, sizeof f12, emit, true));
    assert(text == "\x1F");
    text.clear();
    report(0,68,0); // F11 is silent during pairing too
    report(0,0,0);
    uint8_t f11[] = {2,0,68,79,0,0,0,0};
    for (int i=0; i<10; ++i) assert(keys.report(f11, sizeof f11, emit, true));
    assert(text.size() == 2 && uint8_t(text[0]) == HidKeys::fpsKey && text[1] == 0x0A);
    assert(keys.controls() == 33); // Shift+Right survives the local shortcut
    report(0,0,0);
    assert(keys.report(f11, sizeof f11, emit, true));
    assert(text.size() == 4 && uint8_t(text[2]) == HidKeys::fpsKey);
    report(0, 79, 58);
    assert(keys.controls() == 17);
    report(0, 1, 1);
    assert(keys.controls() == 17);
    report(0, 80, 82);
    assert(keys.controls() == 10);
    report(2, 80, 82);
    assert(keys.controls() == 42);
    report(32, 0, 0);
    assert(keys.controls() == 32);
    report(0, 0, 0);
    assert(!keys.controls());
}
