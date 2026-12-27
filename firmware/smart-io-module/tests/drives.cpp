#include "../src/drives.h"
#include <cassert>
#include <initializer_list>

using namespace floppy;

struct MemoryStore {
    Selection settings[2] = {};
    Selection handles[2] = {};
    Format formats[2] = {Floppy1440, Floppy1440};
    Format format(unsigned d) const {
        assert(handles[d].access);
        return formats[d];
    }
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

// Hard disks: LOCKED.IMG has the read-only attribute, BROKEN.IMG no usable
// geometry.
struct HardStore {
    Selection saved = {}, trial = {};
    char names[4][nameSize] = {"WORK.IMG", "LOCKED.IMG", "BROKEN.IMG", "C.IMG"};
    bool rejectSave = false, gone = false;
    unsigned commits = 0, opens = 0;
    Selection opened = {};

    bool loadHard(Selection &s) {
        s = saved;
        return true;
    }
    bool saveHard(const Selection &s) {
        if (rejectSave) return false;
        ++commits;
        saved = s;
        return true;
    }
    void activateHard() { opened = trial; }
    const char *lookupHard(unsigned i) { return i < 4 ? names[i] : nullptr; }
    uint8_t probeHard(const Selection &s) {
        trial = s;
        if (gone || !strcmp(s.name, "BROKEN.IMG")) return Missing;
        return strcmp(s.name, "LOCKED.IMG") ? s.access : ReadOnly;
    }
    uint8_t openHard(const Selection &s) {
        ++opens;
        opened = s;
        return probeHard(s);
    }
};

// Names that must not be deleted or renamed. Drives answer before their first query.
static void heldImages() {
    MemoryStore store;
    store.settings[0] = {ReadOnly, "OS.IMG"};
    store.settings[1] = {ReadWrite, "Gone.img"};   // not on this card
    Drives<MemoryStore> disks(store);
    assert(disks.holds("os.img") && disks.holds("GONE.IMG") && !disks.holds("DATA.IMG"));
    uint8_t bytes[configSize];
    assert(disks.configure(0x140, bytes) == Ok && !disks.holds("GONE.IMG"));
    assert(disks.configure(0x111, bytes) == Ok && disks.holds("DATA.IMG") && disks.holds("OS.IMG"));
    strcpy(store.settings[0].name, "../OS.IMG");
    Drives<MemoryStore> damaged(store);
    assert(damaged.holds("DATA.IMG") && damaged.holds("OTHER.IMG"));

    HardStore hard;
    HardDrive<HardStore> empty(hard);
    assert(!empty.holds("C.IMG"));
    hard.saved = {ReadWrite, "C.IMG"};
    HardDrive<HardStore> disk(hard);
    assert(disk.holds("c.img") && !disk.holds("WORK.IMG") && !hard.opens);
    assert(disk.configure(Select, bytes) == Ok && disk.holds("WORK.IMG") && !disk.holds("C.IMG"));
    hard.saved.access = 9;
    HardDrive<HardStore> unknown(hard);
    assert(unknown.holds("OTHER.IMG"));
}

static void hardDrive() {
    constexpr unsigned second = 1 + nameSize;
    HardStore store;
    uint8_t bytes[configSize];
    char name[nameSize];
    auto shows = [&](uint8_t mode, const char *name) {
        return bytes[0] == mode && !strcmp((char *)bytes + 1, name) &&
               !memcmp(bytes, bytes + second, second);
    };

    HardDrive<HardStore> disk(store);
    assert(disk.start(name) == EmptyDrive && !name[0] && !disk.ready());
    assert(disk.configure(0, bytes) == Ok && shows(EmptyDrive, ""));
    assert(disk.configure(SetRO, bytes) == NoDisk && !store.commits && !store.opens);

    // Setup publishes the validated map immediately after saving.
    assert(disk.configure(Select + 3, bytes) == Ok && shows(ReadWrite, "C.IMG"));
    assert(disk.writable() && !strcmp(store.opened.name, "C.IMG"));
    assert(disk.configure(Select, bytes) == Ok && shows(ReadWrite, "WORK.IMG"));
    assert(disk.resume() && !strcmp(store.opened.name, "WORK.IMG"));
    assert(disk.start(name) == ReadWrite && !strcmp(name, "WORK.IMG"));
    assert(!store.opens && store.commits == 2);
    {
        HardDrive<HardStore> restarted(store); // the module alone
        assert(restarted.resume() && !strcmp(store.opened.name, "WORK.IMG"));
        assert(restarted.configure(0, bytes) == Ok && shows(ReadWrite, "WORK.IMG"));
        HardDrive<HardStore> reset(store);
        assert(reset.start(name) == ReadWrite && !strcmp(name, "WORK.IMG"));
        assert(reset.start(name) == ReadWrite && store.opens == 2 && store.commits == 2);
    }

    // Access. Choosing the same file again keeps it, an attribute wins.
    assert(disk.configure(SetRO, bytes) == Ok && shows(ReadOnly, "WORK.IMG"));
    assert(!disk.writable());
    assert(disk.configure(Select, bytes) == Ok && bytes[0] == ReadOnly);
    assert(disk.start(name) == ReadOnly && disk.ready() && !disk.writable());
    assert(disk.configure(Select + 1, bytes) == Ok && shows(ReadOnly, "LOCKED.IMG"));
    assert(disk.configure(SetRW, bytes) == Protected);

    // Failures change nothing.
    const unsigned commits = store.commits;
    assert(disk.configure(Select + 2, bytes) == BadImage && disk.configure(Select + 4, bytes) == BadImage);
    assert(disk.configure(0x21, bytes) == Invalid && disk.configure(0x50, bytes) == Invalid);
    store.rejectSave = true;
    assert(disk.configure(Select, bytes) == SaveError && store.commits == commits);
    assert(disk.configure(0, bytes) == Ok && shows(ReadOnly, "LOCKED.IMG"));
    assert(disk.configure(Eject, bytes) == SaveError);
    assert(disk.start(name) == ReadOnly && disk.ready() && !disk.writable());
    assert(!strcmp(name, "LOCKED.IMG") && !strcmp(store.opened.name, name));
    assert(!strcmp(store.saved.name, name) && store.commits == commits);
    store.rejectSave = false;

    // No disk at all.
    HardDrive<HardStore> last(store);
    assert(last.configure(Eject, bytes) == Ok && shows(EmptyDrive, ""));
    assert(last.start(name) == EmptyDrive && !name[0] && !last.resume());
    assert(last.configure(Select, bytes) == Ok && last.start(name) == ReadWrite);
    store.gone = true;
    HardDrive<HardStore> card(store);          // another card
    assert(card.start(name) == Missing && !strcmp(name, "WORK.IMG") && !card.resume());
    assert(card.configure(0, bytes) == Ok && shows(Missing, "WORK.IMG"));
    store.gone = false;
    assert(card.start(name) == ReadWrite);

    strcpy(store.saved.name, "../C.IMG");
    HardDrive<HardStore> damaged(store);
    assert(damaged.start(name) == Missing && !name[0]);
    assert(damaged.configure(0, bytes) == SaveError);
}

// A restarted module has no open files and reads the saved settings again.
static Drives<MemoryStore> restarted(MemoryStore &store) {
    for (unsigned d=0; d<2; ++d) store.close(d);
    return Drives<MemoryStore>(store);
}

int main() {
    hardDrive();
    heldImages();
    assert(!hardDiskImage(2880 * blockSize) && hardDiskImage(2881 * blockSize));
    for (unsigned count : {720u, 1440u, 2880u}) {
        const unsigned bytes = count * blockSize;
        assert(imageFormat(bytes) == (count == 720 ? Floppy360 : count == 1440 ? Floppy720 : Floppy1440));
        assert(imageFormat(bytes-1) == Unsupported && imageFormat(bytes+1) == Unsupported);
        assert(sectorFits(count-1, bytes) && !sectorFits(count, bytes));
    }
    assert(imageFormat(0) == Unsupported && imageFormat(1228800) == Unsupported);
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
    strcpy(store.names[0], "DATA.IMG");
    strcpy(store.names[1], "OS.IMG");
    auto reboot = restarted(store);
    assert(reboot.configure(0, bytes) == Ok);
    assert(bytes[0] == ReadOnly && bytes[b] == ReadWrite);
    assert(!strcmp(store.handles[0].name, "OS.IMG"));
    assert(!strcmp(store.handles[1].name, "DATA.IMG"));
    store.formats[0] = Floppy360;
    store.formats[1] = Floppy720;
    auto resized = restarted(store);
    assert(resized.configure(0, bytes) == Ok && bytes[0] == 0x11 && bytes[b] == 0x22);
    assert(store.settings[0].access == ReadOnly && store.settings[1].access == ReadWrite);
    store.formats[0] = store.formats[1] = Floppy1440;
    assert(store.commits == 3);

    store.rejectSave = true;
    assert(resized.configure(0x30, bytes) == SaveError);
    assert(store.handles[0].access == ReadOnly);
    assert(resized.configure(0x140, bytes) == SaveError);
    assert(store.handles[1].access == ReadWrite);
    store.rejectSave = false;
    assert(resized.configure(0x12, bytes) == Ok && bytes[0] == ReadOnly);
    assert(resized.configure(0x30, bytes) == Protected);
    assert(store.handles[0].access == ReadOnly);

    store.missing = true;
    auto incomplete = restarted(store);
    assert(incomplete.configure(0, bytes) == Ok && bytes[b] == Missing);
    assert(!memcmp(bytes+b+1, "DATA.IMG", 9));
    assert(!store.handles[1].access && store.handles[0].access == ReadOnly);
    assert(incomplete.configure(0x140, bytes) == Ok && !bytes[b] && !bytes[b+1]);
    store.missing = false;
    auto ejected = restarted(store);
    assert(ejected.configure(0, bytes) == Ok && !bytes[b]);
    assert(ejected.configure(0x130, bytes) == NoDisk);

    store.settings[1] = {ReadWrite, "locked.img"};
    auto damaged = restarted(store);
    assert(damaged.configure(0, bytes) == SaveError);
    assert(!store.handles[0].access && !store.handles[1].access);
    store.settings[1] = {};
    strcpy(store.settings[0].name, "../DATA.IMG");
    assert(damaged.configure(0, bytes) == SaveError);
    assert(!store.handles[0].access);
}
