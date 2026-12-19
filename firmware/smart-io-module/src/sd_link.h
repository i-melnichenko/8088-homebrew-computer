#pragma once
#include <stdint.h>
#include <stddef.h>

namespace floppy {
constexpr unsigned blockSize = 512, sectors = 2880, maxImages = 16, nameSize = 17;
constexpr unsigned listSize = 1 + maxImages * nameSize;
enum Result : uint8_t { Ok, NoCard, NoVolume, Empty, BadImage, ReadError, Invalid,
                        Protected, WriteError, BadCRC };
enum Operation : uint8_t { List = 1, Mount = 2, Read = 3, Write = 4,
                           MountRW = 10, PackedRead = 11 };
void begin();
Result request(uint8_t op, uint16_t arg, uint8_t *buffer);

inline uint16_t crc(const uint8_t *data, size_t size, uint16_t value) {
    while (size--) {
        value ^= uint16_t(*data++) << 8;
        for (int bit=0; bit<8; ++bit)
            value = (value << 1) ^ (value & 0x8000 ? 0x1021 : 0);
    }
    return value;
}

// U4 holds each command until U8 acknowledges it. Repeated samples and
// failed U8 strobes must never advance the stream or reopen a file twice.
class Link {
    uint8_t bytes[blockSize+2];
    unsigned index = 0, replies = 0;
    uint16_t arg = 0;
    uint8_t op = 0, stage = 0, last = 0, ack = 0;
    uint32_t touched = 0;

    // Each group starts with up to seven MSBs, least significant
    // position first. The following words carry the low seven bits.
    // Bit 0 alternates starting at one, opposite the OK status (50h).
    uint8_t packed(unsigned i) const {
        const unsigned base = (i / 8) * 7;
        const unsigned slot = i & 7;
        uint8_t data = 0;
        if (slot) {
            data = bytes[base + slot - 1];
        } else {
            for (unsigned j = 0; j < 7 && base + j < sizeof bytes; ++j)
                data |= (bytes[base + j] >> 7) << j;
        }
        return uint8_t((data << 1) | ((i & 1) ^ 1));
    }
public:
    bool active() const { return stage != 0; }
    // Keep retrying a failed latch without repeating a commit.
    void latched() {
        if (stage == 5 && index == replies) reset();
    }
    void reset() { stage = last = 0; }
    bool respond(uint8_t cmd, uint32_t now, uint8_t &out) {
        if (active() && now - touched > 5000) reset();
        if (cmd == 0xf6) {
            index = replies = arg = 0;
            stage = 1;
            ack = 0x7f;
        } else if (!active()) return false;
        else if (cmd == last) { out = ack; return true; }
        else if (stage < 5 && (cmd >> 4) == stage) {
            if (stage == 1) op = cmd & 15;
            else arg = (arg << 4) | (cmd & 15);
            ack = 0xa0 | stage;
            if (++stage == 5) {
                Result status;
                if (op == Write) status = arg < sectors ? Ok : Invalid;
                else status = request(op == PackedRead ? uint8_t(Read) : op, arg, bytes);
                ack = 0x50 | status;
                if (status == Ok && op == Write) {
                    replies = 2 * sizeof bytes + 1; // data, CRC, explicit commit
                } else if (status == Ok) {
                    unsigned length = op == List ? listSize : blockSize;
                    uint16_t sum = crc(bytes, length, 0xffff);
                    bytes[length++] = uint8_t(sum);
                    bytes[length++] = uint8_t(sum >> 8);
                    replies = op == PackedRead ? length + (length + 6) / 7 : length * 2;
                }
            }
        } else if (stage == 5 && op == Write && index < replies) {
            if (index == 2 * sizeof bytes && cmd == 0x51) {
                // Include the little-endian LBA so a damaged header cannot
                // direct a valid payload to the wrong sector.
                const uint8_t lba[] = {uint8_t(arg), uint8_t(arg >> 8)};
                uint16_t sum = crc(bytes, blockSize, crc(lba, sizeof lba, 0xffff));
                uint16_t sent = bytes[blockSize] | (bytes[blockSize+1] << 8);
                ack = 0xd0 | (sum == sent ? request(Write, arg, bytes) : BadCRC);
            } else if (index < 2 * sizeof bytes && (cmd >> 4) == 2 + (index & 1)) {
                uint8_t &b = bytes[index/2];
                if (index & 1) b |= cmd & 15;
                else b = cmd << 4;
                ack = cmd + 0x90; // echo tagged nibbles as Bx/Cx
            } else {
                reset();
                return false;
            }
            ++index;
        } else if (stage == 5 && index < replies && cmd == (0x50 | (index & 1))) {
            if (op == PackedRead) {
                ack = packed(index);
            } else {
                uint8_t b = bytes[index/2];
                ack = (index & 1) ? (0xc0 | (b & 15)) : (0xb0 | (b >> 4));
            }
            ++index;
        } else {
            reset();
            return false;
        }
        last = cmd;
        touched = now;
        out = ack;
        return true;
    }
};
}
