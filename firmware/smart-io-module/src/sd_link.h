#pragma once
#include <stdint.h>
#include <stddef.h>

namespace floppy {
constexpr unsigned blockSize = 512, sectors = 2880, maxImages = 16, nameSize = 17;
constexpr unsigned listSize = 1 + maxImages * nameSize;
enum Result : uint8_t { Ok, NoCard, NoVolume, Empty, BadImage, ReadError, Invalid };
enum Operation : uint8_t { List = 1, Mount = 2, Read = 3 };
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
    unsigned index = 0, length = 0;
    uint16_t arg = 0;
    uint8_t op = 0, stage = 0, last = 0, ack = 0;
    uint32_t touched = 0;
public:
    bool active() const { return stage != 0; }
    void reset() { stage = last = 0; }
    bool respond(uint8_t cmd, uint32_t now, uint8_t &out) {
        if (active() && now - touched > 5000) reset();
        if (cmd == 0xf6) {
            index = length = arg = 0;
            stage = 1;
            ack = 0x7f;
        } else if (!active()) return false;
        else if (cmd == last) { out = ack; return true; }
        else if (stage < 5 && (cmd >> 4) == stage) {
            if (stage == 1) op = cmd & 15;
            else arg = (arg << 4) | (cmd & 15);
            ack = 0xa0 | stage;
            if (++stage == 5) {
                Result status = request(op, arg, bytes);
                ack = 0x50 | status;
                if (status == Ok) {
                    length = op == List ? listSize : blockSize;
                    uint16_t sum = crc(bytes, length, 0xffff);
                    bytes[length++] = uint8_t(sum);
                    bytes[length++] = uint8_t(sum >> 8);
                }
            }
        } else if (stage == 5 && index < length*2 && cmd == (0x50 | (index & 1))) {
            uint8_t b = bytes[index/2];
            ack = (index & 1) ? (0xc0 | (b & 15)) : (0xb0 | (b >> 4));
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
