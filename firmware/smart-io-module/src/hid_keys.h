#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// BLE HID keyboard. The host supplies the report ID separately.
// Keys become the codes that the IBM PC/XT BIOS of 1986 stores for the
// enhanced keyboard: AH=scan code, AL=ASCII, AL=E0h for the gray keys and
// AL=F0h for combinations that only INT 16h/AH=10h reports.
class HidKeys {
    enum : uint8_t { // HID modifiers
        LeftCtrl = 1, LeftShift = 2, LeftAlt = 4, RightCtrl = 16, RightShift = 32, RightAlt = 64,
        Ctrl = LeftCtrl | RightCtrl, Shift = LeftShift | RightShift, Alt = LeftAlt | RightAlt, Gui = 0x88
    };
    enum : uint8_t { Scroll = 16, Num = 32, Caps = 64, Insert = 128 }; // as in 0040:0017
    static constexpr int none = -1;

    uint8_t held[6] = {}, modifiers = 0, toggles = 0, toggleKeys = 0, altCode = 0;
    uint8_t lastKey = 0; // repeats while it is held and no other key goes down

    // PC scan code of a HID usage. Bit 7 marks the gray keys with an E0 prefix.
    static uint8_t scanCode(uint8_t usage) {
        static const uint8_t codes[] = {
            0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32, // A..M
            0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,0x15,0x2C, // N..Z
            0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,                // 1..0
            0x1C,0x01,0x0E,0x0F,0x39,                     // Enter, Esc, Backspace, Tab, Space
            0x0C,0x0D,0x1A,0x1B,0x2B,0x2B,0x27,0x28,0x29,0x33,0x34,0x35,0x3A, // -..Caps Lock
            0x3B,0x3C,0x3D,0x3E,0x3F,0x40,0x41,0x42,0x43,0x44,0x57,0x58,      // F1..F12
            0xB7,0x46,0xC6,                               // Print Screen, Scroll Lock, Pause
            0xD2,0xC7,0xC9,0xD3,0xCF,0xD1,0xCD,0xCB,0xD0,0xC8, // Insert..Up
            0x45,0xB5,0x37,0x4A,0x4E,0x9C,                // Num Lock, keypad / * - + Enter
            0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,0x52,0x53, // keypad 1..9 0 .
            0x56                                          // key next to the left Shift
        };
        return usage >= 4 && usage < 4 + sizeof codes ? codes[usage - 4] : 0;
    }
    // Scan codes 01h..39h
    static uint8_t character(uint8_t scan, bool shift) {
        static const char normal[] = "\x1b" "1234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
        static const char upper[]  = "\x1b" "!@#$%^&*()_+\b\0QWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";
        return (shift ? upper : normal)[scan - 1];
    }
    static bool isLetter(uint8_t scan) {
        const uint8_t c = scan < 0x3A ? character(scan, false) : 0;
        return c >= 'a' && c <= 'z';
    }
    static uint8_t toggleOf(uint8_t code) {
        switch (code & 0x7F) {
            case 0x46: return code == 0x46 ? Scroll : 0;
            case 0x45: return Num;
            case 0x3A: return Caps;
            case 0x52: return Insert;
            default: return 0;
        }
    }
    static int key(uint8_t high, uint8_t low) { return high << 8 | low; }

    int alternate(uint8_t scan, bool gray) {
        if (scan == 0x39) return key(scan, ' ');
        if (scan == 0x0F) return 0xA500; // Tab
        if (scan == 0x4A || scan == 0x4E) return key(scan, 0xF0);
        static const uint8_t digits[] = {0x52,0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49};
        if (auto digit = static_cast<const uint8_t *>(memchr(digits, scan, sizeof digits))) {
            if (gray) return key(scan + 0x50, 0);
            altCode = altCode * 10 + (digit - digits); // sent when Alt is released
            return none;
        }
        altCode = 0;
        if (isLetter(scan)) return key(scan, 0);
        if (scan >= 0x02 && scan <= 0x0D) return key(scan + 0x76, 0);
        if (scan == 0x57 || scan == 0x58) return key(scan + 0x34, 0);
        if (gray) {
            if (scan == 0x1C) return 0xA600;
            if (scan == 0x35) return 0xA400;
            return scan == 0x53 ? 0xA300 : none;
        }
        if (scan < 0x3A) return key(scan, 0xF0);
        return scan >= 0x3B && scan <= 0x44 ? key(scan + 0x2D, 0) : none;
    }

    static int control(uint8_t scan, bool gray) {
        if (scan == 0x46) return gray ? 0 : none; // Break
        if (scan == 0x37) return gray ? 0x7200 : 0x9600;
        if (scan == 0x35) return gray ? 0x9500 : none;
        if (scan < 0x3B) {
            const uint8_t high = gray ? 0xE0 : scan;
            if (isLetter(scan)) return key(high, character(scan, false) & 0x1F);
            switch (scan) {
                case 0x01: return key(high, 0x1B);
                case 0x03: return key(high, 0x00); // 2
                case 0x07: return key(high, 0x1E); // 6
                case 0x0C: return key(high, 0x1F); // -
                case 0x0E: return key(high, 0x7F); // Backspace
                case 0x0F: return 0x9400;          // Tab
                case 0x1A: return key(high, 0x1B);
                case 0x1B: return key(high, 0x1D);
                case 0x1C: return key(high, 0x0A);
                case 0x2B: return key(high, 0x1C);
                case 0x39: return key(high, ' ');
                default: return none;
            }
        }
        const uint8_t low = gray ? 0xE0 : 0;
        if (scan <= 0x44) return key(scan + 0x23, low); // F1..F10
        static const uint8_t pad[] = {0x77,0x8D,0x84,0x8E,0x73,0x8F,0x74,0x90,0x75,0x91,0x76,0x92,0x93};
        if (scan >= 0x47 && scan <= 0x53) return key(pad[scan - 0x47], low);
        return scan == 0x57 || scan == 0x58 ? key(scan + 0x32, low) : none;
    }

    int plain(uint8_t scan, bool gray) const {
        const bool shift = modifiers & Shift;
        if (scan == 0x37 && gray) return none; // Print Screen
        if (scan < 0x3A) {
            const bool upper = !gray && shift != (isLetter(scan) && (toggles & Caps));
            return key(gray ? 0xE0 : scan, character(scan, upper));
        }
        if (scan >= 0x3B && scan <= 0x44) return key(shift ? scan + 0x19 : scan, 0);
        if (scan == 0x56) return key(scan, shift ? '|' : '\\');
        if (scan == 0x57 || scan == 0x58) return key(scan + (shift ? 0x30 : 0x2E), 0);
        if (scan < 0x47 || scan > 0x53) return none;
        static const char digits[] = "789-456+1230.";
        if (scan == 0x4A || scan == 0x4E || (!gray && shift != !!(toggles & Num)))
            return key(scan, digits[scan - 0x47]);
        return key(scan, scan == 0x4C ? 0xF0 : gray ? 0xE0 : 0);
    }

    int press(uint8_t usage) {
        const uint8_t code = scanCode(usage), scan = code & 0x7F;
        const bool gray = code & 0x80;
        if (!code || (modifiers & Gui)) return none;
        // Modifier updates can overtake queued keys. Send the chord as one
        // record, once per press, for both Delete and keypad Del.
        if (scan == 0x53 && (modifiers & Ctrl) && (modifiers & Alt)) {
            altCode = lastKey = 0;
            return warmBoot;
        }
        // Keypad 0 is only Insert while it does not type a digit.
        const uint8_t toggle = toggleOf(code);
        const bool insert = !(modifiers & Alt) && (gray || !!(modifiers & Shift) == !!(toggles & Num));
        if (toggle && !(modifiers & Ctrl) && (toggle != Insert || insert)) {
            if (toggleKeys & toggle) return none; // the other Insert key is down
            toggles ^= toggle;
            toggleKeys |= toggle;
            if (toggle != Insert) return none;
        }
        const int result = modifiers & Alt ? alternate(scan, gray)
                         : modifiers & Ctrl ? control(scan, gray) : plain(scan, gray);
        if (usage == 50 && result == 0x2B5C) return 0x2B23; // # and ~ on ISO keyboards
        if (usage == 50 && result == 0x2B7C) return 0x2B7E;
        return result;
    }

public:
    static constexpr uint16_t warmBoot = 0x53FF;

    // Low byte as in 0040:0017. High byte: left Ctrl, left Alt, right Ctrl,
    // right Alt, then Scroll Lock, Num Lock, Caps Lock and Insert held down.
    uint16_t flags() const {
        const uint8_t m = modifiers;
        const uint8_t low = toggles | (m & RightShift ? 1 : 0) | (m & LeftShift ? 2 : 0) |
                            (m & Ctrl ? 4 : 0) | (m & Alt ? 8 : 0);
        const uint8_t high = toggleKeys | (m & LeftCtrl ? 1 : 0) | (m & LeftAlt ? 2 : 0) |
                             (m & RightCtrl ? 4 : 0) | (m & RightAlt ? 8 : 0);
        return high << 8 | low;
    }

    // Snapshot for games. Rollover retains the last valid report.
    uint8_t controls() const {
        uint8_t mask = modifiers & Shift ? 32 : 0;
        for (auto usage : held) {
            if (usage >= 79 && usage <= 82) mask |= 1u << (usage - 79);
            if (usage == 58) mask |= 16; // F1
        }
        return mask;
    }

    // Lost connection. The lock states belong to the PC and stay.
    void release() {
        memset(held, 0, sizeof held);
        modifiers = toggleKeys = altCode = lastKey = 0;
    }

    // HID usage of the key that repeats, or zero.
    uint8_t repeating() const { return lastKey; }
    void stopRepeat() { lastKey = 0; }

    template<typename Emit>
    void repeat(Emit emit) {
        const int result = press(lastKey);
        if (result > 0) emit(uint16_t(result)); // zero is Ctrl+Break
    }

    template<typename Emit>
    bool report(const uint8_t *data, size_t length, Emit emit) {
        if (length != 8 || data[1] != 0) return false;
        for (int i = 2; i < 8; ++i)
            if (data[i] && data[i] <= 3) return true; // rollover: retain state
        for (auto usage : held)
            if (usage && !memchr(data + 2, usage, 6)) toggleKeys &= ~toggleOf(scanCode(usage));
        const uint8_t released = modifiers & ~data[0];
        if ((data[0] & ~modifiers) || !memchr(data + 2, lastKey, 6)) lastKey = 0;
        modifiers = data[0];
        if ((released & Alt) && altCode) {
            emit(altCode);
            altCode = 0;
        }
        for (int i = 2; i < 8; ++i) {
            const uint8_t usage = data[i];
            if (!usage || memchr(held, usage, sizeof held) || memchr(data+2, usage, i-2)) continue;
            lastKey = usage;
            const int result = press(usage);
            if (result != none) emit(uint16_t(result));
        }
        memcpy(held, data+2, sizeof held);
        return true;
    }
};
