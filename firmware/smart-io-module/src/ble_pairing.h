#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace keyboard {
namespace ble {
// Keep the NVS record from the original BLE firmware (smart-kbd / peer).
struct Peer {
    uint8_t address[6], type;

    bool same(const Peer &other) const {
        // PUBLIC/RANDOM and their resolved identities share the low bit.
        return (type & 1) == (other.type & 1) && !memcmp(address, other.address, 6);
    }
};
static_assert(sizeof(Peer) == 7, "BLE peer layout");

struct Candidate {
    Peer peer;
    char name[32];
    int rssi;
    uint16_t appearance;
    bool hid;

    // Each AD record starts with the length of the type and payload.
    void decode(const uint8_t *p, size_t n) {
        while (n && *p && *p < n) {
            const size_t len = p[0] - 1;
            const uint8_t *value = p + 2;
            if (p[1] == 8 || p[1] == 9) { // short or complete local name
                size_t i = 0;
                for (; i < len && i < sizeof(name)-1; ++i)
                    name[i] = value[i] >= 32 && value[i] <= 126 ? value[i] : '?';
                name[i] = 0;
            } else if (p[1] == 0x19 && len == 2) {
                appearance = value[0] | value[1] << 8;
            } else if (p[1] == 2 || p[1] == 3) { // 16-bit service UUID list
                for (size_t i = 1; i < len; i += 2)
                    hid |= value[i-1] == 0x12 && value[i] == 0x18; // HID service
            }
            n -= len + 2;
            p += len + 2;
        }
    }

    int priority() const {
        if (appearance == 0x03C1) return 2; // keyboard
        if (hid && (!appearance || appearance == 0x03C0)) return 1; // generic HID
        return 0; // including mice and gamepads
    }
};

struct Scan {
    Peer saved;
    bool hasSaved, pairing;
    Candidate best;
    int priority;

    void consider(const Candidate &c) {
        const int rank = hasSaved && saved.same(c.peer) ? 3 : pairing ? c.priority() : 0;
        if (rank && (rank > priority || (rank == priority && c.rssi > best.rssi))) {
            best = c;
            priority = rank;
        }
    }
};

// A saved keyboard gets the first scans to itself. New pairings require
// typing the passkey displayed by this machine, even during this window.
inline bool pairingWindow(bool saved, uint64_t elapsed) {
    return elapsed < 90000 && (!saved || elapsed >= 10000);
}

inline bool authorized(bool success, bool bondedPeer, bool passkey, bool authenticated) {
    return success && (bondedPeer || (passkey && authenticated));
}
} // namespace ble
} // namespace keyboard
