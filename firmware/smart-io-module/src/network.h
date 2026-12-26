#pragma once
#include <stdint.h>
#include <string.h>

namespace network {
// F6 transactions share the disk framing. The marker is outside both
// the floppy LBA range and the valid set of drive configuration arguments.
constexpr uint16_t marker = 0xf57;
enum Action : uint8_t { Scan = 1, Connect, Disconnect, Forget, Join, Update };
enum State : uint8_t { Offline, Scanning, Connecting, Connected, Results,
                       ScanFailed, NoSaved, JoinFailed, SaveFailed, NoNetworks,
                       OtaStarting, OtaLan, OtaAP, OtaWriting, OtaFailed, OtaDone, OtaExpired };

struct Profile {
    char ssid[33], password[64];

    bool valid() const {
        if (!ssid[0] || ssid[32] || password[63]) return false;
        size_t len = strlen(password);
        return !len || len >= 8;
    }
};

struct Command {
    uint8_t action;
    Profile profile;

    bool valid() const {
        if (action == Join) return profile.valid();
        const Profile empty = {};
        return action >= Scan && action <= Update &&
               !memcmp(&profile, &empty, sizeof empty);
    }
};

struct Status {
    uint8_t state;
    char ssid[33], address[16], signal[14];
};

struct Catalog {
    uint8_t count;
    struct Entry { char ssid[33]; uint8_t locked; } entries[12];

    void add(const char *ssid, bool locked) {
        if (!ssid[0] || strlen(ssid) > 32 || count >= 12) return;
        for (unsigned i = 0; i < count; ++i)
            if (!strcmp(entries[i].ssid, ssid)) return;
        strcpy(entries[count].ssid, ssid);
        entries[count++].locked = locked;
    }
};

static_assert(sizeof(Command) == 98 && sizeof(Status) == 64 && sizeof(Catalog) == 409,
              "BIOS network record layout");

bool load(Profile &profile);
void begin();
void poll();
bool readStatus(uint8_t *dst);
bool readCatalog(uint8_t *dst);
bool submit(const Command &command);
} // namespace network
