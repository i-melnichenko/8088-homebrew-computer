#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Standard keyboard input report, with the Report ID supplied separately by GATT.
class HidKeys {
    uint8_t held[6] = {};
    bool caps = false, shiftHeld = false;

    uint8_t translate(uint8_t key, uint8_t modifiers, bool bios) const {
        if (modifiers & 0xCC) return 0; // Alt/GUI
        if (modifiers & 0x11) {
            if (bios && key == 6) return 0x1C; // Ctrl+C, 03 is a bus status
            if (bios && key == 29) return 0x1A; // Ctrl+Z
            return 0;
        }
        // Reserved payloads for INT 16h only. KBD.COM stays plain ASCII.
        if (bios && key >= 73 && key <= 82) {
            static const uint8_t navigation[] = {
                0x10,0x0B,0x0E,0x11,0x0C,0x0F,0x0A,0x07,0x06,0x05
            };
            return navigation[key-73];
        }
        if (bios && key >= 58 && key <= 67) // F1..F10
            return key < 66 ? 0x12 + (key-58) : 0x1D + (key-66);
        if (bios && key == 68) return fpsKey; // F11 stays on the ESP32
        if (bios && key == 69) return 0x1F; // F12, separate break request
        const bool shift = modifiers & 0x22;
        if (key >= 4 && key <= 29)
            return (shift != caps ? 'A' : 'a') + key - 4;
        static const char normal[] = "1234567890\r\x1b\b\t -=[]\\#;'`,./";
        static const char upper[]  = "!@#$%^&*()\r\x1b\b\t _+{}|~:\"~<>?";
        if (key >= 30 && key <= 56) return (shift ? upper : normal)[key-30];
        if (key == 88) return '\r'; // keypad Enter
        return 0;
    }
public:
    static constexpr uint8_t fpsKey = 0xFF; // internal event, never sent to U8
    // Snapshot for games. Rollover retains the last valid report.
    uint8_t controls() const {
        uint8_t mask = shiftHeld ? 32 : 0;
        for (auto key : held) {
            if (key >= 79 && key <= 82) mask |= 1u << (key - 79);
            if (key == 58) mask |= 16; // F1
        }
        return mask;
    }

    template<typename Emit>
    bool report(const uint8_t *data, size_t length, Emit emit, bool bios = false) {
        if (length != 8 || data[1] != 0) return false;
        for (int i = 2; i < 8; ++i)
            if (data[i] && data[i] <= 3) return true; // rollover: retain state
        for (int i = 2; i < 8; ++i) {
            uint8_t key = data[i];
            if (!key || memchr(held, key, sizeof held) || memchr(data+2, key, i-2)) continue;
            if (key == 57) caps = !caps;
            uint8_t c = translate(key, data[0], bios);
            if (c) emit(c);
        }
        shiftHeld = data[0] & 0x22;
        memcpy(held, data+2, sizeof held);
        return true;
    }
};
