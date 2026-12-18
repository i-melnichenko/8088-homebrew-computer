#include "../src/sd_link.h"
#include <cassert>
#include <cstring>

static unsigned requests;
static uint16_t argument;
namespace floppy {
Result request(uint8_t op, uint16_t arg, uint8_t *dst) {
    ++requests;
    argument = arg;
    if (op == List) {
        memset(dst, 0, listSize);
        dst[0] = 1;
        memcpy(dst + 1, "DISK.IMG", 8);
    } else if (op == Read && arg < sectors) {
        for (unsigned i = 0; i < blockSize; ++i) dst[i] = uint8_t(i);
    } else return Invalid;
    return Ok;
}
}

int main() {
    using namespace floppy;
    const auto *check = reinterpret_cast<const uint8_t *>("123456789");
    assert(crc(check, 9, 0xffff) == 0x29b1);
    assert(crc(check, 9, 0) == 0x31c3);
    Link link;
    uint8_t reply;
    uint32_t now = 0;
    auto send = [&](uint8_t cmd) {
        assert(link.respond(cmd, ++now, reply));
        uint8_t retry;
        assert(link.respond(cmd, ++now, retry) && retry == reply);
        return reply;
    };
    auto start = [&](uint8_t op, unsigned arg) {
        assert(send(0xf6) == 0x7f);
        assert(send(0x10 | op) == 0xa1);
        assert(send(0x20 | (arg >> 8)) == 0xa2);
        assert(send(0x30 | ((arg >> 4) & 15)) == 0xa3);
        return send(0x40 | (arg & 15));
    };
    uint8_t bytes[blockSize+2];
    auto receive = [&](unsigned size) {
        for (unsigned i=0; i<size+2; ++i) {
            uint8_t hi = send(0x50), lo = send(0x51);
            assert((hi >> 4) == 11 && (lo >> 4) == 12);
            bytes[i] = (hi << 4) | (lo & 15);
        }
        assert(crc(bytes, size, 0xffff) == (bytes[size] | bytes[size+1] << 8));
    };
    assert(!link.respond(0x60, now, reply));
    assert(start(List, 0) == 0x50);
    receive(listSize);
    assert(requests == 1 && bytes[0] == 1 && !memcmp(bytes+1, "DISK.IMG", 9));
    assert(start(Read, 2879) == 0x50);
    receive(blockSize);
    assert(requests == 2 && argument == 2879);
    for (unsigned i=0; i<blockSize; ++i) assert(bytes[i] == uint8_t(i));
    assert(!link.respond(0x60, now, reply) && !link.active());
    assert(start(Read, 2880) == (0x50 | Invalid));
    assert(!link.respond(0x50, now, reply));
    assert(send(0xf6) == 0x7f);
    assert(!link.respond(0x30, now, reply) && !link.active());
    assert(send(0xf6) == 0x7f);
    assert(!link.respond(0x11, now+5001, reply) && !link.active());
}
