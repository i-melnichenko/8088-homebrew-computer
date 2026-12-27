#pragma once
#include "hid_keys.h"
#include "keyboard.h"

namespace keyboard {
// Seven-bit mailbox payloads. A common key takes one payload, which the BIOS
// expands. Any other key and the modifiers take a record: its type, then
// 16 bits in three payloads of 20h..5Fh, high bits first.
constexpr uint8_t flagsRecord = 0x1A, keyRecord = 0x1C;

inline uint8_t shortPayload(uint16_t key) {
    static const struct { uint16_t key; uint8_t payload; } special[] = {
        {0x48E0,0x05},{0x50E0,0x06},{0x4BE0,0x07},{0x4DE0,0x0A},{0x47E0,0x0B},{0x4FE0,0x0C},
        {0x49E0,0x0E},{0x51E0,0x0F},{0x52E0,0x10},{0x53E0,0x11},
        {0x3B00,0x12},{0x3C00,0x13},{0x3D00,0x14},{0x3E00,0x15},{0x3F00,0x16},{0x4000,0x17},
        {0x4100,0x18},{0x4200,0x19},{0x4300,0x1D},{0x4400,0x1E},
        {0x0E08,0x08},{0x0F09,0x09},{0x1C0D,0x0D},{0x011B,0x1B},{0x3920,0x20},
    };
    for (auto &item : special) if (item.key == key) return item.payload;
    // Main block characters without Shift, and both cases of a letter.
    static const char characters[] = "\0\0" "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./";
    const uint8_t scan = key >> 8, ascii = key;
    if (scan >= sizeof characters - 1 || !characters[scan]) return 0;
    const uint8_t c = characters[scan];
    return ascii == c || (c >= 'a' && c <= 'z' && ascii == c - 32) ? ascii : 0;
}

// BLE delivers complete reports. Only the bus task consumes a key
// after U8 has latched its reply. The debugger leaves the guest queue intact.
class Input {
    struct Queue {
        uint16_t items[64];
        uint8_t head = 0, count = 0;
        bool push(uint16_t key) {
            if (count == sizeof items / sizeof items[0]) return false;
            items[(head + count) % (sizeof items / sizeof items[0])] = key;
            ++count;
            return true;
        }
        uint16_t peek() const { return count ? items[head] : 0; }
        void pop() {
            if (!count) return;
            head = (head + 1) % (sizeof items / sizeof items[0]);
            --count;
        }
    } keys{}, debugKeys{};
    struct Output {
        uint8_t bytes[4], position = 0, count = 0;
        bool pending() const { return position < count; }
        void single(uint8_t payload) { bytes[0] = payload; position = 0; count = 1; }
        void record(uint8_t type, uint16_t value) {
            bytes[0] = type;
            bytes[1] = 0x20 + (value >> 12);
            bytes[2] = 0x20 + (value >> 6 & 63);
            bytes[3] = 0x20 + (value & 63);
            position = 0;
            count = 4;
        }
    } output{};
    HidKeys decoder;
    uint16_t sentFlags = 0; // the BIOS starts each session with zero
    bool active = false, debugging = false, overflow = false;
    Status status = Disconnected;

public:
    bool breakPending = false, fpsPending = false;

    void reset(Status state) {
        status = state;
        decoder.release();
        keys = debugKeys = {};
        output = {};
        overflow = breakPending = fpsPending = false;
    }

    void capture(bool on) {
        if (active == on) return;
        active = on;
        debugInput(false);
        keys = {};
        output = {};
        sentFlags = 0;
        overflow = false;
    }

    void debugInput(bool on) {
        breakPending = fpsPending = false;
        if (debugging == on) return;
        debugKeys = {};
        debugging = on;
    }

    bool report(const uint8_t *data, size_t length) {
        if (!decoder.report(data, length, [this](uint16_t key) {
            if (!active) return;
            // F11 and F12 stay on the ESP32 unless Ctrl or Alt is held.
            if (key == 0x8500 || key == 0x8700) fpsPending = !debugging;
            else if (key == 0x8600 || key == 0x8800) breakPending = !debugging;
            else if (debugging) {
                if (const uint8_t payload = shortPayload(key)) debugKeys.push(payload);
            } else if (!keys.push(key)) overflow = true;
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

    // The modifiers overtake waiting keys, because programs ask for their
    // current state. A record is never interrupted.
    uint8_t peek() {
        if (!debugging) {
            if (!output.pending() && decoder.flags() != sentFlags)
                output.record(flagsRecord, sentFlags = decoder.flags());
            if (output.pending()) return output.bytes[output.position];
        }
        if (status) return status;
        if (debugging) return debugKeys.peek();
        if (overflow) return Overflow;
        if (!keys.count) return 0;
        const uint16_t key = keys.peek();
        keys.pop();
        if (const uint8_t payload = shortPayload(key)) output.single(payload);
        else output.record(keyRecord, key);
        return output.bytes[0];
    }

    void consume(uint8_t reply) {
        if (reply == Overflow) overflow = false;
        if (reply <= 4) return;
        if (debugging) debugKeys.pop();
        else if (output.pending()) ++output.position;
    }
};
} // namespace keyboard
