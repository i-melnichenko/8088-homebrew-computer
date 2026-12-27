#pragma once
#include "sd_link.h"
#include <string.h>
#include <strings.h>

namespace floppy {
enum Mode : uint8_t { EmptyDrive, ReadOnly, ReadWrite, Missing };
enum Action : uint8_t { Select = 0x10, SetRO = 0x20, SetRW = 0x30, Eject = 0x40 };

// Only the live configuration reply carries the capacity. Keep the saved
// access byte unchanged so replacing a file under the same name is safe.
enum Format : uint8_t { Floppy1440 = 0, Floppy360 = 0x10, Floppy720 = 0x20, Unsupported = 0xff };

inline Format imageFormat(uint64_t bytes) {
    switch (bytes) {
    case 720 * blockSize: return Floppy360;
    case 1440 * blockSize: return Floppy720;
    case 2880 * blockSize: return Floppy1440;
    default: return Unsupported;
    }
}

// Anything larger than a floppy. Its partition table decides.
inline bool hardDiskImage(uint64_t bytes) { return bytes > 2880 * blockSize; }

inline bool sectorFits(uint16_t lba, uint64_t bytes) {
    return (uint32_t(lba) + 1) * blockSize <= bytes;
}

struct Selection {
    uint8_t access;
    char name[nameSize];

    bool valid() const {
        if (access == EmptyDrive) return !name[0];
        if ((access != ReadOnly && access != ReadWrite) || name[nameSize-1]) return false;
        size_t n = strlen(name);
        if (n < 5 || name[0] == '.' || strcasecmp(name+n-4, ".img")) return false;
        for (size_t i=0; i<n; ++i)
            if (name[i] < 32 || name[i] > 126 || strchr("/\\:", name[i])) return false;
        return true;
    }
};

inline bool validName(const char (&name)[nameSize]) {
    Selection s = {ReadWrite, {}};
    memcpy(s.name, name, nameSize);
    return s.valid();
}
static_assert(sizeof(Selection) * 2 == configSize, "disk settings must have no padding");

// Store identifies files by name, never by a directory position. The live
// mode may differ from the saved one (missing file or FAT write protection).
template<class Store>
class Drives {
    Store &store;
    Selection saved[2] = {};
    uint8_t live[2] = {};
    bool loaded = false;

    Result open(unsigned d, Selection &s, bool fallback) {
        store.close(d);
        live[d] = EmptyDrive;
        if (!s.access) return Ok;
        live[d] = Missing;
        Result result = store.open(d, s);
        if (result == Protected && fallback) {
            s.access = ReadOnly;
            result = store.open(d, s);
        }
        if (result == Ok) live[d] = s.access;
        return result;
    }

    void restore(unsigned d) {
        Selection s = saved[d];
        open(d, s, true);
    }

    bool load() {
        if (!store.load(saved)) return false;
        for (auto &s : saved) if (!s.valid()) return false;
        if (saved[0].access && !strcasecmp(saved[0].name, saved[1].name)) return false;
        for (unsigned d=0; d<2; ++d) restore(d);
        return loaded = true;
    }

public:
    explicit Drives(Store &storage) : store(storage) {}

    // An open file must not be deleted or renamed. Without readable settings
    // any file could be the one.
    bool holds(const char *name) {
        if (!loaded && !load()) return true;
        for (auto &s : saved) if (!strcasecmp(s.name, name)) return true;
        return false;
    }

    Result configure(uint16_t arg, uint8_t *dst) {
        if (arg > 0x1ff) return Invalid;
        if (!loaded) {
            if (!load()) return SaveError;
        } else if (!arg) {
            for (unsigned d=0; d<2; ++d)
                if (live[d] == Missing) restore(d);
        }

        if (arg) {
            unsigned d = arg >> 8;
            uint8_t action = uint8_t(arg);
            Selection next = saved[d];
            bool selecting = (action & 0xf0) == Select;
            if (selecting) {
                const char *name = store.lookup(action & 15);
                if (!name) return BadImage;
                // Reselecting a file must not silently lift write protection.
                if (strcasecmp(name, next.name)) next.access = ReadWrite;
                memcpy(next.name, name, nameSize);
            } else if (action == SetRO || action == SetRW) {
                if (!next.access) return NoDisk;
                next.access = action == SetRO ? ReadOnly : ReadWrite;
            } else if (action == Eject) next = {};
            else return Invalid;

            if (next.access && !strcasecmp(next.name, saved[d^1].name)) return InUse;
            Result result = open(d, next, selecting);
            if (result == Ok && memcmp(&next, &saved[d], sizeof next) && !store.save(d, next))
                result = SaveError;
            if (result != Ok) {
                restore(d);
                return result;
            }
            saved[d] = next;
        }
        for (unsigned d=0; d<2; ++d) {
            uint8_t mode = live[d];
            if (mode == ReadOnly || mode == ReadWrite) mode |= store.format(d);
            *dst++ = mode;
            memcpy(dst, saved[d].name, nameSize);
            dst += nameSize;
        }
        return Ok;
    }
};

// Only BIOS Setup changes C. A module restarting under DOS can reopen the
// same disk from the one saved selection.
template<class Store>
class HardDrive {
    Store &store;
    Selection saved = {};
    uint8_t live = EmptyDrive;
    bool loaded = false;

    bool load() {
        if (loaded) return true;
        Selection s = {};
        if (!store.loadHard(s) || !s.valid()) return false;
        saved = s;
        loaded = true;
        return true;
    }

public:
    explicit HardDrive(Store &storage) : store(storage) {}

    bool ready() const { return live == ReadOnly || live == ReadWrite; }
    bool writable() const { return live == ReadWrite; }
    bool holds(const char *name) { return !load() || !strcasecmp(saved.name, name); }

    uint8_t start(char *name) {
        resume();
        memcpy(name, saved.name, nameSize);
        return live;
    }

    bool resume() {
        if (!load()) live = Missing;
        else if (!ready()) live = saved.access ? store.openHard(saved) : EmptyDrive;
        return ready();
    }

    Result configure(uint8_t action, uint8_t *dst) {
        if (!load()) return SaveError;
        if (action) {
            Selection next = saved;
            const bool selecting = (action & 0xf0) == Select;
            if (selecting) {
                const char *name = store.lookupHard(action & 15);
                if (!name) return BadImage;
                if (strcasecmp(name, next.name)) next.access = ReadWrite;
                memcpy(next.name, name, nameSize);
            } else if (action == SetRO || action == SetRW) {
                if (!next.access) return NoDisk;
                next.access = action == SetRO ? ReadOnly : ReadWrite;
            } else if (action == Eject) next = {};
            else return Invalid;

            if (next.access) {
                const uint8_t usable = store.probeHard(next);
                if (usable != ReadOnly && usable != ReadWrite) return BadImage;
                if (usable < next.access && !selecting) return Protected;
                next.access = usable;
            }
            if (memcmp(&next, &saved, sizeof next) && !store.saveHard(next))
                return SaveError;
            if (next.access) store.activateHard();
            saved = next;
            live = saved.access;
        } else resume();

        // A Configure reply always has two records.
        *dst = live;
        memcpy(dst + 1, saved.name, nameSize);
        memcpy(dst + sizeof(Selection), dst, sizeof(Selection));
        return Ok;
    }
};
}
