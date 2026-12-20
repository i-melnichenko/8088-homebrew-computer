#include "../src/sd_link.h"
#include <cassert>
#include <cstring>

static unsigned requests;
static uint16_t argument;
static uint8_t saved[floppy::blockSize];
static floppy::Result writeResult;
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
    } else if (op == Write && arg < sectors) {
        if (writeResult != Ok) return writeResult;
        memcpy(saved, dst, blockSize);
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
        link.latched();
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
    assert(!link.active());
    assert(requests == 1 && bytes[0] == 1 && !memcmp(bytes+1, "DISK.IMG", 9));
    assert(start(Read, 2879) == 0x50);
    receive(blockSize);
    assert(!link.active());
    assert(requests == 2 && argument == 2879);
    for (unsigned i=0; i<blockSize; ++i) assert(bytes[i] == uint8_t(i));
    assert(!link.respond(0x60, now, reply) && !link.active());
    assert(start(Read, 2880) == (0x50 | Invalid));
    assert(!link.active());
    assert(!link.respond(0x50, now, reply));
    assert(send(0xf6) == 0x7f);
    assert(!link.respond(0x30, now, reply) && !link.active());
    assert(send(0xf6) == 0x7f);
    assert(!link.respond(0x11, now+5001, reply) && !link.active());

    // send() repeats every request before latching. Include the short
    // group containing byte 511 and the two CRC bytes.
    unsigned before = requests;
    assert(start(PackedRead, 1234) == 0x50);
    unsigned count = 0;
    auto word = [&]() {
        uint8_t cmd = 0x50 | (count & 1);
        assert(link.active());
        uint8_t v = send(cmd);
        assert(((v ^ cmd) & 1) == 1);
        ++count;
        return v >> 1;
    };
    for (unsigned i = 0; i < sizeof bytes;) {
        unsigned top = word();
        for (unsigned j = 0; j < 7 && i < sizeof bytes; ++j) {
            bytes[i++] = word() | ((top & 1) << 7);
            top >>= 1;
        }
        assert(!top);
    }
    assert(count == 588 && !link.active() && requests == before+1 && argument == 1234);
    for (unsigned i=0; i<blockSize; ++i) assert(bytes[i] == uint8_t(i));
    assert(crc(bytes, blockSize, 0xffff) == (bytes[512] | bytes[513] << 8));
    assert(start(PackedRead, 2880) == (0x50 | Invalid) && !link.active());
    assert(start(PackedRead, 10) == 0x50);
    send(0x50);
    assert(start(Read, 20) == 0x50); // F6h aborts an unfinished packed stream
    receive(blockSize);
    assert(!link.active());

    // Nothing reaches storage until a complete, LBA-bound frame and
    // commit arrive. send() also retries the commit before latching it.
    auto sendByte = [&](uint8_t b) {
        assert(send(0x20 | (b >> 4)) == (0xb0 | (b >> 4)));
        assert(send(0x30 | (b & 15)) == (0xc0 | (b & 15)));
    };
    auto upload = [&](unsigned lba, uint16_t corrupt) {
        assert(start(Write, lba) == 0x50);
        const uint8_t address[] = {0x3f, 0x0b}; // 2879
        uint16_t sum = crc(bytes, blockSize, crc(address, 2, 0xffff)) ^ corrupt;
        for (unsigned i=0; i<blockSize; ++i) sendByte(bytes[i]);
        sendByte(sum);
        sendByte(sum >> 8);
        assert(link.active());
    };
    before = requests;
    assert(start(Write, 2880) == (0x50 | Invalid) && !link.active());
    assert(start(Write, 1) == 0x50);
    sendByte(42);
    assert(!link.respond(0x51, ++now, reply) && !link.active());
    upload(2879, 0);
    now += 5001;
    assert(!link.respond(0x51, now, reply) && !link.active());
    upload(2879, 0); // abort even after CRC
    upload(2878, 0);
    assert(send(0x51) == (0xd0 | BadCRC) && !link.active());
    upload(2879, 1);
    assert(send(0x51) == (0xd0 | BadCRC) && !link.active());
    upload(2879, 0);
    assert(requests == before);
    assert(send(0x51) == 0xd0 && !link.active());
    assert(!link.respond(0x51, ++now, reply));
    assert(requests == before+1 && argument == 2879 && !memcmp(saved, bytes, blockSize));
    writeResult = WriteError;
    upload(2879, 0);
    assert(send(0x51) == (0xd0 | WriteError) && !link.active());
    assert(requests == before+2);
}
