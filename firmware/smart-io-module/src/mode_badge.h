#pragma once
#include <stdint.h>
#include <string.h>

// Name of the new video mode in the top right corner. The badge covers the
// outgoing frame only, so programs can keep drawing underneath.
class ModeBadge {
    const char *text = "";
    uint32_t started = 0;

public:
    static constexpr uint32_t duration = 3000;
    static constexpr uint8_t attr = 0x1F;
    int width = 0; // in cells, zero while hidden

    void show(const char *name, uint32_t now) {
        text = name;
        width = strlen(name);
        started = now;
    }
    bool expire(uint32_t now) {
        if (!width || now - started < duration) return false;
        width = 0;
        return true;
    }
    uint8_t operator[](int i) const { return text[i]; }
};
