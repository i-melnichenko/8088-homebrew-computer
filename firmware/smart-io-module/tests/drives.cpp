#include "../src/drives.h"
#include <cassert>

using namespace floppy;

struct MemoryStore {
    Selection settings[2] = {};
    Selection handles[2] = {};
    char names[3][nameSize] = {"OS.IMG", "DATA.IMG", "LOCKED.IMG"};
    unsigned commits = 0;
    bool rejectSave = false, missing = false;

    bool load(Selection (&dst)[2]) {
        memcpy(dst, settings, sizeof settings);
        return true;
    }
    bool save(unsigned drive, const Selection &s) {
        if (rejectSave) return false;
        ++commits;
        settings[drive] = s;
        return true;
    }
    const char *lookup(unsigned i) { return i < 3 ? names[i] : nullptr; }
    void close(unsigned d) { handles[d] = {}; }
    Result open(unsigned d, const Selection &s) {
        assert(handles[d].access == EmptyDrive);
        if (missing && !strcmp(s.name, "DATA.IMG")) return BadImage;
        if (s.access == ReadWrite && !strcmp(s.name, "LOCKED.IMG")) return Protected;
        handles[d] = s;
        return Ok;
    }
};

int main() {
    MemoryStore store;
    Drives<MemoryStore> disks(store);
    uint8_t bytes[configSize];
    constexpr unsigned b = 1 + nameSize;
    assert(disks.configure(0, bytes) == Ok && !bytes[0] && !bytes[b]);
    assert(disks.configure(0x10, bytes) == Ok && bytes[0] == ReadWrite);
    assert(disks.configure(0x20, bytes) == Ok && bytes[0] == ReadOnly);
    assert(disks.configure(0x10, bytes) == Ok && bytes[0] == ReadOnly);
    assert(store.commits == 2);
    assert(disks.configure(0x110, bytes) == InUse);
    assert(disks.configure(0x111, bytes) == Ok && bytes[b] == ReadWrite);
    assert(!memcmp(bytes+1, "OS.IMG", 7) && !memcmp(bytes+b+1, "DATA.IMG", 9));
    assert(disks.configure(0x11, bytes) == InUse);
    assert(disks.configure(0x11f, bytes) == BadImage);
    assert(disks.configure(0x130, bytes) == Ok && store.commits == 3);
    assert(disks.configure(0x200, bytes) == Invalid);
    assert(disks.configure(0x121, bytes) == Invalid);

    // Reconstruct from NVS after the directory order changed.
    disks.reset();
    strcpy(store.names[0], "DATA.IMG");
    strcpy(store.names[1], "OS.IMG");
    Drives<MemoryStore> reboot(store);
    assert(reboot.configure(0, bytes) == Ok);
    assert(bytes[0] == ReadOnly && bytes[b] == ReadWrite);
    assert(!strcmp(store.handles[0].name, "OS.IMG"));
    assert(!strcmp(store.handles[1].name, "DATA.IMG"));
    assert(store.commits == 3);

    store.rejectSave = true;
    assert(reboot.configure(0x30, bytes) == SaveError);
    assert(store.handles[0].access == ReadOnly);
    assert(reboot.configure(0x140, bytes) == SaveError);
    assert(store.handles[1].access == ReadWrite);
    store.rejectSave = false;
    assert(reboot.configure(0x12, bytes) == Ok && bytes[0] == ReadOnly);
    assert(reboot.configure(0x30, bytes) == Protected);
    assert(store.handles[0].access == ReadOnly);

    reboot.reset();
    store.missing = true;
    assert(reboot.configure(0, bytes) == Ok && bytes[b] == Missing);
    assert(!memcmp(bytes+b+1, "DATA.IMG", 9));
    assert(!store.handles[1].access && store.handles[0].access == ReadOnly);
    assert(reboot.configure(0x140, bytes) == Ok && !bytes[b] && !bytes[b+1]);
    reboot.reset();
    store.missing = false;
    assert(reboot.configure(0, bytes) == Ok && !bytes[b]);
    assert(reboot.configure(0x130, bytes) == NoDisk);

    reboot.reset();
    store.settings[1] = {ReadWrite, "locked.img"};
    assert(reboot.configure(0, bytes) == SaveError);
    assert(!store.handles[0].access && !store.handles[1].access);
    store.settings[1] = {};
    strcpy(store.settings[0].name, "../DATA.IMG");
    assert(reboot.configure(0, bytes) == SaveError);
    assert(!store.handles[0].access);
}
