#pragma once
#include "hid_keys.h"
#include "keyboard.h"

namespace keyboard {
// Seven-bit mailbox payloads. A common key takes one payload, which the BIOS
// expands. Any other key and the modifiers take a record: its type, then
// 16 bits in three payloads of 20h..5Fh, high bits first.
constexpr uint8_t flagsRecord = 0x1A, keyRecord = 0x1C;
// Bit 4 of the first of the three. The BIOS drops a marked key while the
// program still has an unread one.
constexpr uint32_t repeatMark = 0x10000;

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
        bool repeated = false; // the first key, a repeat needs an empty queue
        bool push(uint16_t key, bool repeat = false) {
            if (count == sizeof items / sizeof items[0]) return false;
            items[(head + count) % (sizeof items / sizeof items[0])] = key;
            ++count;
            repeated |= repeat;
            return true;
        }
        uint16_t peek() const { return count ? items[head] : 0; }
        void pop() {
            if (!count) return;
            head = (head + 1) % (sizeof items / sizeof items[0]);
            --count;
            repeated = false;
        }
    } keys{}, debugKeys{};
    struct Output {
        uint8_t bytes[4], position = 0, count = 0;
        bool pending() const { return position < count; }
        void single(uint8_t payload) { bytes[0] = payload; position = 0; count = 1; }
        void record(uint8_t type, uint32_t value) {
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
    bool heldRead = false; // the program reads held keys itself
    uint32_t repeatAt = 0;
    Status status = Disconnected;

    void accept(uint16_t key, bool repeated) {
        if (!active) return;
        // F11 and F12 stay on the ESP32 unless Ctrl or Alt is held.
        const bool fps = key == 0x8500 || key == 0x8700, stop = key == 0x8600 || key == 0x8800;
        if (fps || stop) {
            if (!repeated) (fps ? fpsPending : breakPending) = !debugging;
        } else if (debugging) {
            if (const uint8_t payload = shortPayload(key)) debugKeys.push(payload);
        } else if (!keys.push(key, repeated)) overflow = true;
    }

public:
    // The times of the IBM keyboard, in milliseconds.
    static constexpr uint32_t repeatDelay = 500, repeatPeriod = 100;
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
        decoder.stopRepeat();
        keys = {};
        output = {};
        sentFlags = 0;
        overflow = false;
    }

    void debugInput(bool on) {
        breakPending = fpsPending = false;
        if (debugging == on) return;
        debugKeys = {};
        decoder.stopRepeat();
        debugging = on;
    }

    bool report(const uint8_t *data, size_t length, uint32_t now) {
        const uint8_t repeating = decoder.repeating();
        if (!decoder.report(data, length, [this](uint16_t key) { accept(key, false); })) {
            reset(Unsupported);
            return false;
        }
        if (decoder.repeating() != repeating) repeatAt = now + repeatDelay;
        status = Ready;
        return true;
    }

    // Call often. A repeat waits until the BIOS has taken the last key. The
    // BIOS menu gets no repeats, nor does a program that asked for held keys
    // in a graphics mode.
    void repeat(uint32_t now, bool osRunning, bool graphics) {
        if (!graphics) heldRead = false;
        if (!osRunning || (heldRead && !debugging)) decoder.stopRepeat();
        if (!decoder.repeating() || int32_t(now - repeatAt) < 0) return;
        repeatAt = now + repeatPeriod;
        if (debugging ? debugKeys.count : keys.count || output.pending()) return;
        decoder.repeat([this](uint16_t key) { accept(key, true); });
    }

    uint8_t controls(bool shiftAction) {
        heldRead = true;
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
        const bool repeated = keys.repeated;
        keys.pop();
        if (repeated) output.record(keyRecord, repeatMark | key);
        else if (const uint8_t payload = shortPayload(key)) output.single(payload);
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
