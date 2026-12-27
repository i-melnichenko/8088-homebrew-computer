// Host test for rectangles sent without an echo per byte.
#include <cassert>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>
#include "../src/rect_link.h"

// WR# strobes of 360 ns on a simulated clock in nanoseconds.
struct Bus {
    uint32_t startLimit = 5000000, gapLimit = 100000;
    uint32_t sample = 10;
    struct Write { uint32_t at; uint8_t value; };
    std::vector<Write> writes;
    uint32_t now = 0xFFFFF000u; // cross the wrap of the clock
    size_t position = 0;
    uint32_t origin = now;

    void send(const std::vector<uint8_t> &values, uint32_t first = 20000, uint32_t gap = 4200) {
        uint32_t t = (writes.empty() ? 0 : writes.back().at) + first;
        for (auto v : values) { writes.push_back({t, v}); t += gap; }
    }
    uint32_t clock() { return now; }
    bool strobe() {
        now += sample;
        const uint32_t t = now - origin;
        while (position < writes.size() && t >= writes[position].at + 360) ++position;
        return position < writes.size() && t >= writes[position].at;
    }
    uint8_t data() { assert(position); return writes[position-1].value; }
};

static uint8_t crc8(const std::vector<uint8_t> &data) {
    unsigned crc = 0;
    for (auto v : data) {
        crc ^= v;
        for (int bit = 0; bit < 8; ++bit) crc = (crc << 1 ^ (crc >> 7) * 0x107) & 0xFF;
    }
    return crc;
}

// Header, CRC, pixels, sum and EFh as the BIOS sends them after START.
static std::vector<uint8_t> packet(unsigned address, unsigned width, unsigned rows,
                                   const std::vector<uint8_t> &pixels, uint8_t start = 0x10) {
    std::vector<uint8_t> p = {uint8_t(address >> 8), uint8_t(address), uint8_t(width), uint8_t(rows)};
    start |= width >> 8;
    p.push_back(crc8({start, p[0], p[1], p[2], p[3]}));
    uint16_t sum = address + width + rows * 256;
    size_t i = 0;
    for (unsigned y = 0; y < rows; ++y) {
        if (width & 1) sum += pixels[i++];
        for (unsigned x = 0; x < width / 2; ++x, i += 2) sum += pixels[i] + pixels[i+1] * 256;
    }
    p.insert(p.end(), pixels.begin(), pixels.end());
    p.push_back(sum);
    p.push_back(sum >> 8);
    p.push_back(0xEF);
    return p;
}

static std::vector<uint8_t> packet(unsigned address, unsigned width, unsigned rows) {
    std::vector<uint8_t> pixels(width * rows);
    for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = i * 7 + 0xEF; // starts like EFh
    return packet(address, width, rows, pixels);
}

static void accepted(unsigned address, unsigned width, unsigned rows, bool vga = true) {
    Bus bus;
    RectPacket rect;
    auto p = packet(address, width, rows);
    bus.send(p);
    assert(rect.receive(bus, 0x10 | (width >> 8), vga));
    assert(rect.address == address && rect.width == width && rect.rows == rows);
    assert(!memcmp(rect.pixels(), p.data() + 5, width * rows));
}

static void rejected(const std::vector<uint8_t> &p, uint8_t start = 0x10, uint32_t sample = 10,
                     bool vga = true) {
    Bus bus;
    RectPacket rect;
    bus.sample = sample;
    bus.send(p);
    assert(!rect.receive(bus, start, vga));
    // The host has finished, so its next read sees the rejection.
    assert(bus.position == bus.writes.size());
}

// Lose, double and flip every byte of packets of all shapes. Pixels equal to
// EFh look like the end of a packet, equal ones hide a shift.
static void damaged() {
    static const struct { unsigned width, rows; } shapes[] = {
        {1, 1}, {2, 1}, {3, 1}, {1, 7}, {4, 4}, {5, 3}, {16, 16}, {17, 15}, {8, 32}, {1, 200},
        {255, 1}, {256, 1}, {257, 1}, {319, 1}, {320, 1}};
    std::mt19937 random(1);
    for (auto shape : shapes) {
        const uint8_t start = 0x10 | shape.width >> 8;
        for (int fill = 0; fill < 4; ++fill) {
            std::vector<uint8_t> pixels(shape.width * shape.rows);
            for (auto &p : pixels) p = fill == 0 ? 0 : fill == 1 ? 0xEF : fill == 2 ? 0xE8 + random() % 8 : random();
            const auto good = packet(320 * 10 + 5 * fill, shape.width, shape.rows, pixels);
            for (size_t i = 0; i < good.size(); ++i) {
                auto p = good;
                p.erase(p.begin() + i);
                rejected(p, start, 90);
                p = good;
                p.insert(p.begin() + i, p[i]);
                // Another EFh after a complete packet changes nothing. The
                // high byte of the sum can be EFh as well.
                if (i < good.size() - 2 || p[i] != 0xEF) rejected(p, start, 90);
                p = good;
                p[i] ^= 1 << random() % 8;
                rejected(p, start, 90);
            }
            rejected(good, start ^ 1, 90); // the ninth bit of the width
        }
    }
}

// Dark pixels in small packets. Here a sum alone accepts a packet whose
// header has lost or doubled a byte, with another address and size.
static void shifted() {
    // Address 0, 8x1 becomes address 8, 1x7 with the same sum 070Fh.
    auto p = packet(0, 8, 1, {7, 6, 0, 0, 0, 0, 0, 0});
    p.erase(p.begin());
    rejected(p);
    p.erase(p.begin() + 3); // with the CRC lost too the sizes line up
    rejected(p);

    std::mt19937 random(1);
    for (int n = 0; n < 150000; ++n) {
        const unsigned width = 1 + random() % 16, rows = 1 + random() % 8;
        const unsigned address = random() % 8 ? random() % 60000 : random() % 16;
        std::vector<uint8_t> pixels(width * rows);
        for (auto &v : pixels) v = random() % 3 ? 0 : random() % 8;
        const auto good = packet(address, width, rows, pixels);
        for (int i = 0; i < 5; ++i)
            for (bool twice : {false, true}) {
                p = good;
                if (twice) p.insert(p.begin() + i, p[i]);
                else p.erase(p.begin() + i);
                Bus bus;
                RectPacket rect;
                bus.sample = 180;
                bus.gapLimit = 2000;
                bus.send(p, 400, 900);
                assert(!rect.receive(bus, 0x10, true));
            }
    }
}

int main() {
    assert(RectPacket::isStart(0x10) && RectPacket::isStart(0x13));
    assert(!RectPacket::isStart(0x0F) && !RectPacket::isStart(0x14) && !RectPacket::isStart(0x60));
    accepted(0, 1, 1);
    accepted(0x1234, 24, 10);
    accepted(63680, 320, 1);
    accepted(319, 1, 200);
    accepted(64768 - 320, 320, 1);

    const auto good = packet(1000, 24, 10);
    for (size_t lost = 0; lost < good.size(); ++lost) {
        auto p = good;
        p.erase(p.begin() + lost);
        rejected(p);
    }
    for (size_t twice : {size_t(0), size_t(3), size_t(50), good.size() - 2}) {
        auto p = good;
        p.insert(p.begin() + twice, p[twice]);
        rejected(p);
    }
    rejected(packet(64768 - 319, 320, 1), 0x11);
    rejected(packet(64000, 2, 4));
    rejected(packet(0, 0, 1));
    rejected(packet(0, 1, 0));
    rejected(packet(0, 200, 2));
    rejected({});
    // Mode 04h has 200 lines of 80 bytes.
    accepted(0, 80, 4, false);
    accepted(79, 1, 200, false);
    accepted(80 * 197 + 60, 20, 3, false);
    accepted(80 * 200 - 1, 1, 1, false);
    rejected(packet(80 * 197 + 60, 20, 4), 0x10, 10, false);
    rejected(packet(80 * 197 + 61, 20, 3), 0x10, 10, false);
    rejected(packet(0, 81, 1), 0x10, 10, false);
    rejected(packet(0, 320, 1), 0x11, 10, false);
    rejected(packet(80 * 200, 1, 1), 0x10, 10, false);
    damaged();
    shifted();

    // A pause longer than the limit abandons the packet and frees the bus.
    Bus bus;
    RectPacket rect;
    bus.send(good, 6000000);
    assert(!rect.receive(bus, 0x10, true) && !bus.position);
}
