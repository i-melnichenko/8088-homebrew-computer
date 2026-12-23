#include "../src/keyboard_input.h"
#include <cassert>

int main() {
    keyboard::Input input;
    auto report = [&](uint8_t mods, uint8_t a, uint8_t b = 0, uint8_t c = 0) {
        uint8_t data[] = {mods,0,a,b,c,0,0,0};
        input.report(data, sizeof data);
    };

    input.capture(true);
    assert(input.peek() == 1);
    input.reset(keyboard::Ready);
    uint8_t idle = input.peek();
    report(2,79,68,69); // Shift+Right, F11, F12
    input.consume(idle); // a key arrived while U8 was being latched
    assert(input.peek() == 10 && input.peek() == 10);
    assert(input.controls(false) == 1 && input.controls(true) == 17);
    assert(input.fpsPending && input.breakPending);
    input.reset(keyboard::Disconnected); // link loss while held
    assert(!input.controls(true) && !input.fpsPending && !input.breakPending);
    assert(input.peek() == 1);
    input.reset(keyboard::Ready);
    assert(!input.peek());
    report(0,79);
    assert(input.peek() == 10); // same key after reconnect is a fresh press
    input.debugInput(true);
    assert(!input.controls(true) && !input.peek());
    report(0,4,68,69);
    assert(input.peek() == 'a' && !input.fpsPending && !input.breakPending);
    input.debugInput(false);
    assert(input.peek() == 10);
    input.consume(10);
    assert(!input.peek());
    input.debugInput(true);
    report(0,5);
    input.reset(keyboard::Disconnected);
    input.reset(keyboard::Ready);
    assert(!input.peek());
    report(0,5);
    assert(input.peek() == 'b');
    input.debugInput(false);
    assert(!input.peek());

    input.capture(false);
    report(0,4,68,69);
    input.capture(true);
    assert(!input.peek() && !input.breakPending && !input.fpsPending);
    for (unsigned i = 0; i < 65; ++i) report(0, 5 + (i & 1));
    assert(input.peek() == 2);
    input.consume(2);
    for (unsigned i = 0; i < 64; ++i) {
        assert(input.peek() == (i & 1 ? 'c' : 'b'));
        input.consume(input.peek());
    }
    assert(!input.peek());
    report(0,82);
    assert(input.controls(false) == 8);
    uint8_t shortPacket[3]{};
    input.report(shortPacket, sizeof shortPacket);
    assert(input.peek() == 3 && !input.controls(false));
    report(0,82);
    assert(input.peek() == 5);
}
