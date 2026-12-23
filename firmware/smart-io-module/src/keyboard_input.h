#pragma once
#include "hid_keys.h"
#include "keyboard.h"

namespace keyboard {
// BLE delivers complete reports. Only the bus task consumes a key
// after U8 has latched its reply. The debugger leaves the guest queue intact.
class Input {
    struct Queue {
        uint8_t bytes[64], head = 0, count = 0;
        bool push(uint8_t key) {
            if (count == sizeof bytes) return false;
            bytes[(head + count) % sizeof bytes] = key;
            ++count;
            return true;
        }
        uint8_t peek() const { return count ? bytes[head] : 0; }
        void pop() {
            if (!count) return;
            head = (head + 1) % sizeof bytes;
            --count;
        }
    } keys{}, debugKeys{};
    HidKeys decoder;
    bool active = false, debugging = false, overflow = false;
    Status status = Disconnected;

public:
    bool breakPending = false, fpsPending = false;

    void reset(Status state) {
        status = state;
        decoder = HidKeys{};
        keys = debugKeys = {};
        overflow = breakPending = fpsPending = false;
    }

    void capture(bool on) {
        if (active == on) return;
        active = on;
        debugInput(false);
        keys = {};
        overflow = false;
    }

    void debugInput(bool on) {
        breakPending = fpsPending = false;
        if (debugging == on) return;
        debugKeys = {};
        debugging = on;
    }

    bool report(const uint8_t *data, size_t length) {
        if (!decoder.report(data, length, [this](uint8_t key) {
            if (!active) return;
            if (key == HidKeys::fpsKey) fpsPending = !debugging;
            else if (key == 0x1F) breakPending = !debugging;
            else if (debugging) debugKeys.push(key);
            else if (!keys.push(key)) overflow = true;
        })) {
            reset(Unsupported);
            return false;
        }
        status = Ready;
        return true;
    }

    uint8_t controls(bool shiftAction) const {
        if (status || !active || debugging) return 0;
        const uint8_t held = decoder.controls();
        return (held & 31) | (shiftAction && (held & 32) ? 16 : 0);
    }

    uint8_t peek() const {
        if (status) return status;
        if (debugging) return debugKeys.peek();
        return overflow ? Overflow : keys.peek();
    }

    void consume(uint8_t reply) {
        if (reply == Overflow) overflow = false;
        if (reply > 4) (debugging ? debugKeys : keys).pop();
    }
};
} // namespace keyboard
