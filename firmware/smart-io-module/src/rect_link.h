#pragma once
#include <stdint.h>

// One rectangle of the graphics page. The host sends the bytes after the
// start command at its own pace, without waiting for an echo: destination
// high and low, width low, rows, a CRC-8 of the start and these four, the
// pixels row by row, a checksum low and high and a closing EFh.
struct RectPacket {
    static constexpr unsigned header = 4, maxData = 320;
    // Bytes per scan line and the end of the page, in mode 13h with the palette.
    // Mode 04h counts the lines from the top here, without the CGA interlace.
    static constexpr unsigned vgaPitch = 320, vgaEnd = 320 * 200 + 768;
    static constexpr unsigned cgaPitch = 80, cgaEnd = 80 * 200;
    static constexpr uint8_t commit = 0xEF, started = 0x7F, accepted = 0xA5, rejected = 0x5A;
    uint8_t bytes[header + maxData];
    unsigned address = 0, width = 0, rows = 0;

    // Bit 0 holds bit 8 of the width. Bit 1 alternates on retries.
    static bool isStart(uint8_t cmd) { return (cmd & 0xFC) == 0x10; }
    const uint8_t *pixels() const { return bytes + header; }

    // Polynomial 07h, from zero. A plain sum can miss a lost header byte: the
    // new size also regroups the pixels. Computed without a table in flash.
    __attribute__((always_inline)) inline uint8_t headerCrc(uint8_t start) const {
        uint8_t crc = start;
        for (unsigned i = 0;; ++i) {
            for (unsigned bit = 0; bit < 8; ++bit) crc = crc << 1 ^ (crc & 0x80 ? 0x07 : 0);
            if (i == header) return crc;
            crc ^= bytes[i];
        }
    }

    // Destination + width + 256 * rows + the pixels as little-endian words.
    // An odd row starts with a single byte. This order suits the 8088.
    __attribute__((always_inline)) inline uint16_t checksum() const {
        uint32_t sum = address + width + (rows << 8);
        const uint8_t *p = pixels();
        for (unsigned y = 0; y < rows; ++y) {
            if (width & 1) sum += *p++;
            for (unsigned x = width / 2; x; --x, p += 2) sum += p[0] | p[1] << 8;
        }
        return sum;
    }

    // Bus supplies strobe() for WR# and CS# both low, data() for U4, clock()
    // and two limits in clock units. The host disables interrupts from the
    // header to EFh, so a gap means that a byte was lost. Any error waits
    // for the bus to go quiet. The rejection cannot overtake the host then.
    template <class Bus>
    __attribute__((always_inline)) inline bool receive(Bus &bus, uint8_t start, bool vga) {
        const unsigned pitch = vga ? vgaPitch : cgaPitch, end = vga ? vgaEnd : cgaEnd;
        uint8_t value;
        for (unsigned i = 0; i < header; ++i) {
            if (!next(bus, value, i ? bus.gapLimit : bus.startLimit)) return false;
            bytes[i] = value;
        }
        if (!next(bus, value, bus.gapLimit)) return false;
        const bool trusted = value == headerCrc(start);
        address = bytes[0] << 8 | bytes[1];
        width = (start & 1) << 8 | bytes[2];
        rows = bytes[3];
        const unsigned size = width * rows;
        if (trusted && size && size <= maxData && width <= pitch &&
            address + (rows - 1) * pitch + width <= end) {
            for (unsigned i = 0; i < size; ++i) {
                if (!next(bus, value, bus.gapLimit)) return false;
                bytes[header + i] = value;
            }
            uint16_t sum = 0;
            for (unsigned shift = 0; shift < 16; shift += 8) {
                if (!next(bus, value, bus.gapLimit)) return false;
                sum |= value << shift;
            }
            if (!next(bus, value, bus.gapLimit)) return false;
            if (value == commit && sum == checksum()) return true;
        }
        for (unsigned i = 0; i < 2 * maxData && next(bus, value, bus.gapLimit); ++i) {}
        return false;
    }

private:
    // U4 is transparent during the strobe and holds the byte after it.
    template <class Bus>
    __attribute__((always_inline)) static inline bool next(Bus &bus, uint8_t &value, uint32_t limit) {
        const uint32_t since = bus.clock();
        while (!bus.strobe())
            if (bus.clock() - since > limit) return false;
        while (bus.strobe())
            if (bus.clock() - since > limit) return false;
        value = bus.data();
        return true;
    }
};
