#pragma once
#include <stdint.h>
#include <stdio.h>

namespace keyboard {
// Mailbox values above 04h carry key data. The bus loop offers IRQs on 04h.
enum Status : uint8_t { Ready = 0, Disconnected = 1, Overflow = 2, Unsupported = 3 };

constexpr uint8_t debugKey = 0x1F; // F12, opens the debugger of the BIOS

void begin();
void capture(bool on);
bool takeBreak();
bool takeFpsToggle();
uint8_t controls(bool shiftAction);
void repeat(uint32_t now, bool osRunning, bool graphics);
void debugInput(bool on);
uint8_t peek();
void consume(uint8_t reply);

// Only the mailbox task touches the display.
struct Banner {
    char title[41], message[41];
    uint32_t started, duration;
    // A success badge has one short line. Pairing prompts keep both rows.
    uint8_t badgeWidth;

    static Banner success(const char *text, uint32_t now, uint32_t duration) {
        Banner b{};
        b.started = now;
        b.duration = duration;
        b.badgeWidth = snprintf(b.message, sizeof b.message, " %.38s ", text);
        return b;
    }

    bool expire(uint32_t now) {
        if (!duration || now - started < duration) return false;
        duration = 0;
        return true;
    }
};
bool readBanner(Banner &banner);
}
