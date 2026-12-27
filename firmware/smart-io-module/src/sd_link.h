#pragma once
#include <stdint.h>
#include <stddef.h>
#include "hard_disk.h"
#include "network.h"
#include "rtc.h"

namespace floppy {
constexpr unsigned blockSize = 512, sectors = 2880, maxImages = 16, nameSize = 17;
constexpr unsigned listSize = 1 + maxImages * nameSize;
enum Result : uint8_t { Ok, NoCard, NoVolume, Empty, BadImage, ReadError, Invalid,
                        Protected, WriteError, BadCRC, InUse, SaveError, NoDisk,
                        ClockPending, NoClock,
                        // For an image command.
                        NameTaken = InUse, CardFull = SaveError, Fragmented = NoDisk,
                        InDrive = ClockPending, Unfinished = 15 };
enum Operation : uint8_t { Check = 0, List = 1, Write = 4, Configure = 5,
                           WriteB = 7, ReadB = 8, HardDisk = 9, Read = 11,
                           NetStatus = 12, NetCommand = 13, NetCatalog = 14, Clock = 15 };
constexpr unsigned configSize = 2 * (1 + nameSize);
constexpr uint16_t listHardDisks = 1, configureC = 0x200; // arguments of List and Configure
constexpr unsigned listPage = 4; // a page of maxImages names above this bit of a List argument
constexpr uint16_t driveBTag = 0x1000; // part of the write CRC, outside the 12-bit LBA
// An argument has three digits. The address of a sector on C has seven, the
// drive number 2 and a 24-bit LBA.
constexpr unsigned shortArgument = 3, longArgument = 7;
constexpr uint32_t driveC = 0x2000000, lbaMask = 0xffffff;

// A network command with one of these actions works on an image. A new one is
// taken to a level: 0 removes it, 32 is the full size, 33 gives it its name.
// Only a new image has a level and a size, only Rename has a target.
// Unfinished asks for the same command again.
constexpr uint8_t newImage = 7, deleteImage = 8, renameImage = 9, fullLevel = 32;
struct ImageCommand {
    uint8_t action, level;
    uint8_t kb[4];
    char name[nameSize], target[nameSize];
    uint8_t reserved[sizeof(network::Command) - 6 - 2 * nameSize];
};
static_assert(sizeof(ImageCommand) == sizeof(network::Command), "both share one request");

void begin();
Result imageRequest(const ImageCommand &command);
Result request(uint8_t op, uint16_t arg, uint8_t *buffer);
Result hardDisk(uint8_t op, uint32_t lba, uint8_t *buffer);
Result hardDiskParameters(uint8_t *buffer);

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
    uint32_t arg = 0;
    uint8_t op = 0, stage = 0, digits = 0, last = 0, ack = 0;
    uint32_t touched = 0;

    bool writing() const { return op == Write || op == WriteB || op == NetCommand; }
    unsigned writeSize() const { return op == NetCommand ? sizeof(network::Command) : blockSize; }
    bool packing() const { return op == Read || op == ReadB; }

    Result start(const network::Status *updater) {
        if (op >= NetStatus && op <= Clock) {
            if (arg != network::marker) return Invalid;
            if (op == NetStatus) {
                if (!updater) return network::readStatus(bytes) ? Ok : SaveError;
                memcpy(bytes, updater, sizeof *updater);
                return Ok;
            }
            if (updater) return Invalid;
            if (op == Clock) {
                const auto state = rtc::read(bytes);
                if (state == rtc::Ready) return Ok;
                return state == rtc::Pending ? ClockPending : NoClock;
            }
            if (op == NetCatalog) return network::readCatalog(bytes) ? Ok : Invalid;
            return Ok; // command payload and CRC follow
        }
        if (updater) return Invalid;
        if (digits == longArgument) {
            if ((arg & ~lbaMask) != driveC) return Invalid;
            if (op == Write) return Ok; // the commit checks the LBA
            if (op != Check && op != Read) return Invalid;
            return hardDisk(op, arg & lbaMask, bytes);
        }
        if (op == HardDisk) return arg ? Invalid : hardDiskParameters(bytes);
        if (writing()) return arg < sectors ? Ok : Invalid;
        return request(op, arg, bytes);
    }

    Result commit() {
        if (digits == longArgument) return hardDisk(op, arg & lbaMask, bytes);
        if (op != NetCommand) return request(op, arg, bytes);
        if (bytes[0] >= newImage && bytes[0] <= renameImage) {
            ImageCommand image;
            memcpy(&image, bytes, sizeof image);
            return imageRequest(image);
        }
        network::Command command;
        memcpy(&command, bytes, sizeof command);
        if (!command.valid()) return Invalid;
        return network::submit(command) ? Ok : SaveError;
    }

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
    void reset() {
        if (op == NetCommand) memset(bytes, 0, sizeof(network::Command));
        stage = last = op = 0;
    }
    bool respond(uint8_t cmd, uint32_t now, uint8_t &out,
                 const network::Status *updater = nullptr) {
        if (active() && now - touched > 5000) reset();
        if (cmd == 0xf6) {
            reset();
            index = replies = arg = digits = 0;
            stage = 1;
            ack = 0x7f;
        } else if (!active()) return false;
        else if (cmd == last) { out = ack; return true; }
        else if (stage < 5 && ((cmd >> 4) == stage ||
                               (stage == 4 && (cmd >> 4) == 2 && digits < longArgument-1))) {
            // Digits alternate between 2x and 3x, 4x is the last one.
            stage = cmd >> 4;
            if (stage == 1) op = cmd & 15;
            else {
                arg = (arg << 4) | (cmd & 15);
                ++digits;
            }
            ack = 0xa0 | stage;
            if (++stage == 5) {
                const Result status = digits == shortArgument || digits == longArgument
                                      ? start(updater) : Invalid;
                // Nothing follows a check. Like the status of a write it keeps
                // bit 7 set, or the next keyboard poll could take it for a key.
                ack = (op == Check ? 0xd0 : 0x50) | status;
                if (status == Ok && writing()) {
                    replies = 2 * (writeSize()+2) + 1; // data, CRC, explicit commit
                } else if (status == Ok && op != Check) {
                    unsigned length = op == List ? listSize : op == Configure ? configSize : blockSize;
                    if (op == NetStatus) length = sizeof(network::Status);
                    if (op == NetCatalog) length = sizeof(network::Catalog);
                    if (op == Clock) length = rtc::size;
                    if (op == HardDisk) length = hardDiskSize + nameSize;
                    uint16_t sum = crc(bytes, length, 0xffff);
                    bytes[length++] = uint8_t(sum);
                    bytes[length++] = uint8_t(sum >> 8);
                    replies = packing() ? length + (length + 6) / 7 : length * 2;
                }
            }
        } else if (stage == 5 && writing() && index < replies) {
            const unsigned size = writeSize();
            if (index == 2 * (size+2) && cmd == 0x51) {
                // Include the little-endian address so a damaged header cannot
                // direct a valid payload to the wrong sector.
                const uint32_t address = arg | (op == WriteB ? driveBTag : 0);
                const uint8_t lba[] = {uint8_t(address), uint8_t(address >> 8),
                                       uint8_t(address >> 16), uint8_t(address >> 24)};
                uint16_t sum = crc(bytes, size, crc(lba, digits == longArgument ? 4 : 2, 0xffff));
                uint16_t sent = bytes[size] | (bytes[size+1] << 8);
                ack = 0xd0 | (sum == sent ? commit() : BadCRC);
            } else if (index < 2 * (size+2) && (cmd >> 4) == 2 + (index & 1)) {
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
            if (packing()) {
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
