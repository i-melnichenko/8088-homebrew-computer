#include "../src/keyboard_input.h"
#include <cassert>
#include <vector>

int main() {
    keyboard::Input input;
    uint32_t now = 0xFFFFFF00; // the clock wraps during the test
    using Payloads = std::vector<uint8_t>;
    auto report = [&](uint8_t mods, uint8_t a, uint8_t b = 0, uint8_t c = 0) {
        uint8_t data[] = {mods,0,a,b,c,0,0,0};
        input.report(data, sizeof data, now);
    };
    // Every payload is stable until the mailbox has latched it.
    auto drain = [&]() {
        Payloads out;
        while (const uint8_t payload = input.peek()) {
            assert(input.peek() == payload && payload < 0x7F);
            out.push_back(payload);
            input.consume(payload);
            if (payload <= 4) break;
        }
        return out;
    };
    const Payloads noFlags = {0x1A,0x20,0x20,0x20}, leftShift = {0x1A,0x20,0x20,0x22};
    auto join = [](Payloads a, const Payloads &b) { a.insert(a.end(), b.begin(), b.end()); return a; };

    input.capture(true);
    assert(input.peek() == 1);
    input.reset(keyboard::Ready);
    uint8_t idle = input.peek();
    report(2,79,68,69); // Shift+Right, F11, F12
    input.consume(idle); // a key arrived while U8 was being latched
    assert(input.controls(false) == 1 && input.controls(true) == 17);
    assert(input.fpsPending && input.breakPending);
    assert(drain() == join(leftShift, {10}));
    input.reset(keyboard::Disconnected); // link loss while held
    assert(!input.controls(true) && !input.fpsPending && !input.breakPending);
    assert(drain() == join(noFlags, {1})); // Shift does not stay down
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
    report(1,6); // the debugger has no use for Ctrl+C or the modifiers
    input.consume('b');
    assert(!input.peek());
    report(0,0);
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
    input.report(shortPacket, sizeof shortPacket, now);
    assert(input.peek() == 3 && !input.controls(false));
    report(0,82);
    assert(input.peek() == 5);
    assert(drain() == Payloads{5});

    // Records: 7800h is Alt+1, 2E03h Ctrl+C and 0000h Ctrl+Break.
    report(4,30);
    assert(drain() == join({0x1A,0x20,0x28,0x28}, {0x1C,0x27,0x40,0x20}));
    report(1,6);
    assert(drain() == join({0x1A,0x20,0x24,0x24}, {0x1C,0x22,0x58,0x23}));
    report(1,72);
    assert(drain() == (Payloads{0x1C,0x20,0x20,0x20}));
    report(0,0);
    assert(drain() == noFlags);

    // Both Delete keys, either side of Ctrl/Alt, even if released before
    // the next poll. Holding the chord must never repeat the reset.
    for (uint8_t del : {76, 99}) {
        for (uint8_t mods : {5, 65, 20, 80}) {
            report(mods, del);
            report(mods, del);
            report(0, 0);
            assert(drain() == (Payloads{0x1C,0x25,0x2F,0x5F}));
        }
    }
    report(5,76);
    assert(drain() == (Payloads{0x1A,0x20,0x2C,0x2C,0x1C,0x25,0x2F,0x5F}));
    input.repeat(now + 1000, true, false);
    assert(!input.peek());
    report(0,0);
    assert(drain() == noFlags);

    // The modifiers overtake waiting keys but never split a record.
    report(0,30);
    report(2,30);
    report(2,31);
    report(0,0);
    report(2,0);
    assert(input.peek() == 0x1A);
    input.consume(0x1A);
    report(0,0);
    assert(drain() == join(Payloads{0x20,0x20,0x22}, join(noFlags, {'1',0x1C,0x20,0x2D,0x20})));

    // The debugger can interrupt a record. Its rest follows afterwards.
    report(1,6);
    for (uint8_t payload : {0x1A,0x20,0x24}) { assert(input.peek() == payload); input.consume(payload); }
    input.debugInput(true);
    assert(!input.peek());
    input.debugInput(false);
    assert(drain() == (Payloads{0x24,0x1C,0x22,0x58,0x23}));

    // A new session learns the active modifiers, and only those.
    input.capture(false);
    input.capture(true);
    assert(drain() == (Payloads{0x1A,0x20,0x24,0x24}));
    report(0,0);
    input.capture(false);
    input.capture(true);
    assert(!input.peek());

    // Held keys repeat after 500 ms, ten times a second.
    bool osRunning = true, graphics = false;
    auto wait = [&](unsigned ms, bool read = true) {
        unsigned count = 0;
        while (ms--) {
            input.repeat(++now, osRunning, graphics);
            if (read) count += drain().size();
        }
        return count;
    };
    // A repeat is a marked record, also of a key with a short payload.
    const Payloads right = {0x1C,0x34,0x57,0x40};
    report(0,79);
    assert(wait(499) == 1 && wait(1) == 4 && wait(99) == 0 && wait(1) == 4);
    assert(wait(1000) == 40);
    // A busy program finds one repeat, not a queue of them.
    assert(wait(1000, false) == 0);
    report(0,0);
    assert(drain() == right && wait(1000) == 0);

    // The next key has no mark, neither behind a waiting repeat nor after a
    // new session has discarded one.
    report(0,79);
    assert(wait(499) == 1 && wait(1, false) == 0);
    report(0,80);
    report(0,0);
    report(0,79);
    assert(drain() == join(right, {7,10}));
    assert(wait(499) == 0 && wait(1, false) == 0);
    input.capture(false);
    input.capture(true);
    report(0,80);
    assert(drain() == Payloads{7});
    report(0,0);

    // F11 and F12 act once.
    report(0,68);
    report(0,68,69);
    input.fpsPending = input.breakPending = false;
    assert(wait(1000) == 0 && !input.fpsPending && !input.breakPending);

    // Keys pressed in the BIOS menu do not repeat, not even after the boot.
    osRunning = false;
    report(0,40);
    assert(wait(1000) == 1);
    osRunning = true;
    assert(wait(1000) == 0);

    // The same holds once a program reads held keys in a graphics mode.
    report(0,0);
    graphics = true;
    report(0,79);
    assert(wait(1000) == 1 + 6*4);
    assert(input.controls(false) == 1);
    assert(wait(1000) == 0);
    report(0,80);
    assert(wait(1000) == 1);
    input.debugInput(true); // the debugger scrolls with held keys
    report(0,81);
    assert(wait(1000) == 1 + 6);
    input.debugInput(false);
    assert(wait(1000) == 0);
    report(0,0);
    graphics = false;
    report(0,82);
    assert(wait(1000) == 1 + 6*4);
    input.reset(keyboard::Disconnected); // link loss while held
    input.reset(keyboard::Ready);
    assert(wait(1000) == 0);
}
