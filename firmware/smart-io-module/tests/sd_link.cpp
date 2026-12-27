#include "../src/sd_link.h"
#include <cassert>
#include <cstring>
#include <initializer_list>

static unsigned requests;
static uint8_t operation;
static uint16_t argument;
static uint8_t saved[floppy::blockSize];
static floppy::Result writeResult;
namespace rtc {
State state = Unavailable;
time_t now = 1709210040; // 2024-02-29 12:34:00 UTC
State read(uint8_t *dst) {
    if (state == Ready) assert(encode(dst, now, 0));
    return state;
}
}
namespace network {
unsigned submitted;
Command lastCommand;
Status current = {};
Catalog results = {};
bool submit(const Command &cmd) {
    ++submitted;
    lastCommand = cmd;
    return true;
}
bool readStatus(uint8_t *dst) {
    memcpy(dst, &current, sizeof current);
    return true;
}
bool readCatalog(uint8_t *dst) {
    memcpy(dst, &results, sizeof results);
    return true;
}
}

namespace floppy {
Result request(uint8_t op, uint16_t arg, uint8_t *dst) {
    ++requests;
    operation = op;
    argument = arg;
    if (op == Configure) {
        memset(dst, 0, configSize);
    } else if (op == List) {
        memset(dst, 0, listSize);
        dst[0] = 1;
        memcpy(dst + 1, "DISK.IMG", 8);
    } else if ((op == Read || op == ReadB) && arg < sectors) {
        for (unsigned i = 0; i < blockSize; ++i) dst[i] = uint8_t(i);
    } else if ((op == Write || op == WriteB) && arg < sectors) {
        if (writeResult != Ok) return writeResult;
        memcpy(saved, dst, blockSize);
    } else return Invalid;
    return Ok;
}

static unsigned hardRequests;
static uint32_t hardSector;
Result hardDisk(uint8_t op, uint32_t lba, uint8_t *data) {
    ++hardRequests;
    operation = op;
    hardSector = lba;
    if (op == Write) memcpy(saved, data, blockSize);
    else for (unsigned i = 0; i < blockSize; ++i) data[i] = uint8_t(lba + i);
    return lba < 0xfc000 ? Ok : Invalid;
}
Result hardDiskParameters(uint8_t *dst) {
    writeParameters(dst, {1024, 16, 63}, 2);
    memcpy(dst + hardDiskSize, "WORK.IMG\0\0\0\0\0\0\0\0", nameSize);
    return Ok;
}

static unsigned imageRequests;
static ImageCommand lastImage;
static Result imageResult;
Result imageRequest(const ImageCommand &command) {
    ++imageRequests;
    lastImage = command;
    return imageResult;
}
}

int main() {
    using namespace floppy;
    const auto *check = reinterpret_cast<const uint8_t *>("123456789");
    assert(crc(check, 9, 0xffff) == 0x29b1);
    assert(crc(check, 9, 0) == 0x31c3);
    Link link;
    const network::Status *updater = nullptr;
    uint8_t reply;
    uint32_t now = 0;
    auto send = [&](uint8_t cmd) {
        assert(link.respond(cmd, ++now, reply, updater));
        uint8_t retry;
        assert(link.respond(cmd, ++now, retry, updater) && retry == reply);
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
    assert(start(List, listHardDisks) == 0x50 && operation == List && argument == 1);
    receive(listSize);
    assert(!link.active() && requests == 2);
    assert(start(List, 3 << listPage | listHardDisks) == 0x50 && argument == 0x31);
    receive(listSize);
    requests = 2;

    // Sectors are packed. send() repeats every request before latching.
    // Include the short group containing byte 511 and the two CRC bytes.
    unsigned count = 0;
    auto word = [&]() {
        uint8_t cmd = 0x50 | (count & 1);
        assert(link.active());
        uint8_t v = send(cmd);
        assert(((v ^ cmd) & 1) == 1);
        ++count;
        return v >> 1;
    };
    auto receiveSector = [&]() {
        count = 0;
        for (unsigned i = 0; i < sizeof bytes;) {
            unsigned top = word();
            for (unsigned j = 0; j < 7 && i < sizeof bytes; ++j) {
                bytes[i++] = word() | ((top & 1) << 7);
                top >>= 1;
            }
            assert(!top);
        }
        assert(count == 588 && !link.active());
        assert(crc(bytes, blockSize, 0xffff) == (bytes[512] | bytes[513] << 8));
    };
    assert(start(Read, 2879) == 0x50);
    receiveSector();
    assert(requests == 3 && operation == Read && argument == 2879);
    for (unsigned i=0; i<blockSize; ++i) assert(bytes[i] == uint8_t(i));
    assert(!link.respond(0x60, now, reply) && !link.active());
    assert(start(Read, 2880) == (0x50 | Invalid));
    assert(!link.active());
    assert(!link.respond(0x50, now, reply));
    assert(send(0xf6) == 0x7f);
    assert(!link.respond(0x30, now, reply) && !link.active());
    assert(send(0xf6) == 0x7f);
    assert(!link.respond(0x11, now+5001, reply) && !link.active());

    assert(start(Read, 10) == 0x50);
    send(0x50);
    assert(start(Read, 20) == 0x50); // F6h aborts an unfinished sector
    receiveSector();

    // Nothing reaches storage until a complete, LBA-bound frame and
    // commit arrive. send() also retries the commit before latching it.
    auto sendByte = [&](uint8_t b) {
        assert(send(0x20 | (b >> 4)) == (0xb0 | (b >> 4)));
        assert(send(0x30 | (b & 15)) == (0xc0 | (b & 15)));
    };
    uint8_t writeOp = Write;
    uint8_t tag = 0;
    auto upload = [&](unsigned lba, uint16_t corrupt) {
        assert(start(writeOp, lba) == 0x50);
        const uint8_t address[] = {0x3f, uint8_t(0x0b | tag)}; // 2879
        uint16_t sum = crc(bytes, blockSize, crc(address, 2, 0xffff)) ^ corrupt;
        for (unsigned i=0; i<blockSize; ++i) sendByte(bytes[i]);
        sendByte(sum);
        sendByte(sum >> 8);
        assert(link.active());
    };
    unsigned before = requests;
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

    // A changed command byte must never redirect a valid write to B.
    writeResult = Ok;
    writeOp = WriteB;
    before = requests;
    upload(2879, 0);
    assert(send(0x51) == (0xd0 | BadCRC) && requests == before);
    tag = 0x10;
    upload(2879, 0);
    assert(send(0x51) == 0xd0 && requests == before+1);
    assert(operation == WriteB && argument == 2879 && !link.active());
    assert(start(ReadB, 17) == 0x50 && operation == ReadB && argument == 17);
    receiveSector();
    // Hard disk C: seven digits, drive 2 and a 24-bit LBA.
    before = requests;
    auto startHard = [&](uint8_t op, uint32_t address, unsigned length = 7) {
        assert(send(0xf6) == 0x7f);
        assert(send(0x10 | op) == 0xa1);
        for (unsigned i = 0; i + 1 < length; ++i) {
            const uint8_t tag = 2 + (i & 1);
            assert(send(tag << 4 | ((address >> 4 * (length-1-i)) & 15)) == (0xa0 | tag));
        }
        return send(0x40 | (address & 15));
    };
    assert(start(HardDisk, 0) == 0x50);
    receive(hardDiskSize + nameSize);
    assert(!link.active() && bytes[1] == 4 && bytes[2] == 16 && bytes[14] == 63 && bytes[15] == 2);
    assert(!strcmp(reinterpret_cast<char *>(bytes + hardDiskSize), "WORK.IMG"));
    assert(start(HardDisk, 1) == (0x50 | Invalid));
    assert(startHard(Read, 0x20fbfff) == 0x50);
    assert(hardRequests == 1 && operation == Read && hardSector == 0xfbfff);
    count = 0;
    word();
    assert((word() | 0x80) == 0xff);
    while (link.active()) word();
    assert(count == 588);
    assert(startHard(Check, 0x20f1234) == 0xd0 && !link.active()); // status only, not a key
    assert(hardRequests == 2 && operation == Check && hardSector == 0xf1234);
    assert(startHard(Check, 0x20fc000) == (0xd0 | Invalid) && hardRequests == 3);
    // Another drive, digit count or operation never reaches the card.
    assert(startHard(Read, 0x0000001) == (0x50 | Invalid));
    assert(startHard(Read, 0x3000001) == (0x50 | Invalid));
    assert(startHard(Read, 0x20000, 5) == (0x50 | Invalid));
    assert(startHard(ReadB, 0x2000001) == (0x50 | Invalid));
    assert(startHard(WriteB, 0x2000001) == (0x50 | Invalid));
    assert(startHard(HardDisk, 0x2000000) == (0x50 | Invalid));
    assert(requests == before);
    assert(start(Check, 0) == (0xd0 | Invalid)); // needs an address on C
    before = requests;
    assert(send(0xf6) == 0x7f && send(0x1b) == 0xa1);
    for (uint8_t digit : {0x22, 0x30, 0x20, 0x31, 0x20, 0x30}) send(digit);
    assert(!link.respond(0x20, ++now, reply) && !link.active()); // an eighth digit
    assert(hardRequests == 3 && requests == before);
    auto uploadHard = [&](uint32_t address, uint32_t bound) {
        assert(startHard(Write, address) == 0x50);
        const uint8_t lba[] = {uint8_t(bound), uint8_t(bound >> 8), uint8_t(bound >> 16), uint8_t(bound >> 24)};
        for (unsigned i=0; i<blockSize; ++i) bytes[i] = uint8_t(3*i);
        uint16_t sum = crc(bytes, blockSize, crc(lba, 4, 0xffff));
        for (unsigned i=0; i<blockSize; ++i) sendByte(bytes[i]);
        sendByte(sum);
        sendByte(sum >> 8);
        return send(0x51);
    };
    assert(uploadHard(0x20abcde, 0x20abcdf) == (0xd0 | BadCRC) && hardRequests == 3);
    assert(uploadHard(0x20abcde, 0x00abcde) == (0xd0 | BadCRC) && hardRequests == 3);
    assert(uploadHard(0x20abcde, 0x20abcde) == 0xd0 && !link.active());
    assert(hardRequests == 4 && operation == Write && hardSector == 0xabcde);
    assert(!memcmp(saved, bytes, blockSize) && requests == before);

    before = requests;
    assert(start(Configure, 0x11f) == 0x50);
    receive(configSize);
    assert(!link.active() && requests == before+1 && argument == 0x11f);
    assert(start(Configure, configureC | 0x10) == 0x50);
    receive(configSize);
    assert(!link.active() && requests == before+2 && argument == 0x210);

    before = requests;
    using namespace network;
    assert(!rtc::encode(bytes, 0, 0));
    assert(!rtc::encode(bytes, rtc::now, 1000000));
    assert(rtc::encode(bytes, 1709251199, 999999));
    const uint8_t last[] = {0x23,0x59,0x59,0, 0x20,0x24,0x02,0x29, 0xaf,0,0x18,0};
    assert(!memcmp(bytes, last, sizeof last));
    assert(rtc::encode(bytes, 1709251200, 0));
    const uint8_t midnight[] = {0,0,0,0, 0x20,0x24,0x03,0x01, 0,0,0,0};
    assert(!memcmp(bytes, midnight, sizeof midnight));
    assert(start(Clock, 0) == (0x50 | Invalid));
    assert(start(Clock, marker) == (0x50 | NoClock) && !link.active());
    rtc::state = rtc::Pending;
    assert(start(Clock, marker) == (0x50 | ClockPending) && !link.active());
    rtc::state = rtc::Ready;
    assert(start(Clock, marker) == 0x50);
    ++rtc::now;                     // time advancing must not tear a reply
    receive(rtc::size);
    const uint8_t snapshot[] = {0x12,0x34,0,0, 0x20,0x24,0x02,0x29, 0x6d,0x91,0x0c,0};
    assert(!memcmp(bytes, snapshot, sizeof snapshot));
    assert(!link.active() && requests == before);
    current.state = Connected;
    strcpy(current.address, "192.168.10.2");
    assert(start(NetStatus, marker) == 0x50);
    receive(sizeof current);
    assert(!memcmp(bytes, &current, sizeof current));
    results.add("Lab", true);
    results.add("Lab", false);
    results.add("", true);
    results.add("Guest", false);
    assert(results.count == 2 && results.entries[0].locked && !results.entries[1].locked);
    assert(start(NetCatalog, marker) == 0x50);
    receive(sizeof results);
    assert(!memcmp(bytes, &results, sizeof results));
    assert(start(NetCommand, 2879) == (0x50 | Invalid));
    assert(start(Write, marker) == (0x50 | Invalid));
    assert(start(NetCommand, marker) == 0x50);
    sendByte(Update);
    assert(!link.respond(0x51, ++now, reply) && !link.active());

    Command command = {};
    auto action = [&](uint16_t corrupt) {
        assert(start(NetCommand, marker) == 0x50);
        const uint8_t address[] = {0x57, 0x0f};
        const auto *data = reinterpret_cast<const uint8_t *>(&command);
        uint16_t sum = crc(data, sizeof command, crc(address, 2, 0xffff)) ^ corrupt;
        for (unsigned i=0; i<sizeof command; ++i) sendByte(data[i]);
        sendByte(sum);
        sendByte(sum >> 8);
        return send(0x51);
    };
    command.action = Update;
    assert(action(1) == (0xd0 | BadCRC) && !submitted);
    assert(action(0) == 0xd0 && submitted == 1 && lastCommand.action == Update);
    strcpy(command.profile.ssid, "Lab");
    assert(action(0) == (0xd0 | Invalid)); // unexpected payload
    command.action = Join;
    strcpy(command.profile.password, "short");
    assert(action(0) == (0xd0 | Invalid) && submitted == 1);
    strcpy(command.profile.password, "testpass");
    assert(action(0) == 0xd0 && submitted == 2);
    assert(!memcmp(&lastCommand, &command, sizeof command));

    // A new image has its own record in the same request. Every status reaches
    // the host with bit 7 set.
    ImageCommand image = {newImage, 32, {0, 0, 4}, "C.IMG", {}, {}};
    memcpy(&command, &image, sizeof command);
    assert(action(1) == (0xd0 | BadCRC) && !imageRequests);
    for (Result result : {Ok, NameTaken, Unfinished}) {
        imageResult = result;
        assert(action(0) == (0xd0 | result) && !link.active());
        assert(!memcmp(&lastImage, &image, sizeof image));
    }
    assert(imageRequests == 3 && submitted == 2);
    image = {renameImage, 0, {}, "OLD.IMG", "NEW.IMG", {}};
    for (uint8_t code : {deleteImage, renameImage}) {
        image.action = code;
        memcpy(&command, &image, sizeof command);
        imageResult = InDrive;
        assert(action(0) == (0xd0 | InDrive) && !memcmp(&lastImage, &image, sizeof image));
        assert(!strcmp(lastImage.target, "NEW.IMG"));
    }
    command.action = renameImage + 1;
    assert(action(0) == (0xd0 | Invalid) && imageRequests == 5 && submitted == 2);

    // The updater accepts only a status read. Freeze its snapshot for
    // the whole response even if the HTTP upload starts mid-transfer.
    Status window = {};
    window.state = OtaLan;
    strcpy(window.address, "10.0.0.42");
    updater = &window;
    assert(start(Clock, marker) == (0x50 | Invalid));
    assert(start(Read, 0) == (0x50 | Invalid));
    assert(startHard(Read, 0x2000000) == (0x50 | Invalid) && hardRequests == 4);
    assert(start(HardDisk, 0) == (0x50 | Invalid));
    assert(start(NetCommand, marker) == (0x50 | Invalid));
    assert(start(NetStatus, 0) == (0x50 | Invalid));
    assert(start(NetStatus, marker) == 0x50);
    window.state = OtaWriting;
    receive(sizeof window);
    assert(bytes[0] == OtaLan && !memcmp(bytes + 34, "10.0.0.42", 10));
    assert(start(NetStatus, marker) == 0x50);
    receive(sizeof window);
    assert(!memcmp(bytes, &window, sizeof window));
    assert(requests == before && submitted == 2 && !link.active());
}
