// Smart IO rev 1.0: the SD select is a 74HC595 output. The SPI signals
// are also the parallel U8 data bus. All access runs on the mailbox task.
#include <Arduino.h>
#include "driver/gpio.h"
#include "ff.h"
#include "diskio_impl.h"
#include "spi_bus.h"
#include "drives.h"
#include "new_image.h"
#include "nvs.h"

namespace floppy {
namespace {
constexpr auto miso = GPIO_NUM_42;
bool ready = false, blockAddress = false;
bool slow = true;
uint32_t started;
BYTE drive = FF_DRV_NOT_USED;
char root[] = "0:/";
FATFS fs;
struct Image {
    FIL file;
    bool opened, writable;
};
Image slots[2];
bool mounted = false;
char names[maxImages][nameSize];
unsigned count = 0;
bool hardNames = false; // the last list had hard disks

uint8_t transfer(uint8_t data = 0xff) {
    uint8_t result = 0;
    for (int bit=128; bit; bit >>= 1) {
        gpio_set_level(tft::mosi, (data & bit) != 0);
        if (slow) delayMicroseconds(2);
        gpio_set_level(tft::clockPin, 1);
        result = (result << 1) | gpio_get_level(miso);
        if (slow) delayMicroseconds(2);
        gpio_set_level(tft::clockPin, 0);
    }
    return result;
}

// Never pulse U8 LE. The final eight clocks after CS rises release DO
// before the mailbox can drive GPIO42 again, including error paths.
struct Bus {
    Bus() {
        gpio_set_direction(miso, GPIO_MODE_INPUT);
        gpio_set_pull_mode(miso, GPIO_PULLUP_ONLY);
        tft::begin();
    }
    ~Bus() {
        tft::control(tft::idle);
        transfer();
        tft::end();
    }
};

uint8_t command(uint8_t cmd, uint32_t arg) {
    tft::control(tft::idle);
    transfer();
    tft::control(tft::cs | tft::rst);
    transfer();
    transfer(0x40 | cmd);
    for (int bits=24; bits>=0; bits-=8) transfer(arg >> bits);
    transfer(cmd == 0 ? 0x95 : cmd == 8 ? 0x87 : 0x01);
    for (int i=0; i<10; ++i) {
        uint8_t r = transfer();
        if (!(r & 0x80)) return r;
    }
    return 0xff;
}

uint32_t response32() {
    uint32_t v = 0;
    for (int i=0; i<4; ++i) v = (v << 8) | transfer();
    return v;
}

bool initialize() {
    if (!gpio_get_level(tft::oe)) return false;
    slow = true;
    Bus bus;
    for (int i=0; i<10; ++i) transfer();
    if (command(0,0) != 1) return false;
    uint8_t r = command(8,0x1aa);
    const bool v2 = r == 1;
    if (v2 ? (response32() & 0xfff) != 0x1aa : r != 5) return false;
    uint32_t start = millis();
    do {
        if (millis()-start > 1200 || command(55,0) > 1) return false;
        r = command(41, v2 ? 0x40000000 : 0);
        if (r > 1) return false;
        if (r) delay(2);
    } while (r);
    if (command(58,0)) return false;
    uint32_t ocr = response32();
    if (!(ocr & 0x80000000) || !(ocr & 0x00300000)) return false;
    blockAddress = v2 && (ocr & 0x40000000);
    if (!blockAddress && command(16,512)) return false;
    slow = false;
    return true;
}

bool readBlock(uint32_t lba, uint8_t *dst) {
    if (!gpio_get_level(tft::oe) || (!blockAddress && lba > 0x7fffff)) return false;
    Bus bus;
    if (command(17, blockAddress ? lba : lba * blockSize)) return false;
    const uint32_t start = millis();
    uint8_t token;
    do {
        if (millis() - start > 150) return false;
        token = transfer();
    } while (token == 0xff);
    if (token != 0xfe) return false;
    for (unsigned i=0; i<blockSize; ++i) dst[i] = transfer();
    uint16_t sum = uint16_t(transfer()) << 8;
    sum |= transfer();
    return sum == crc(dst, blockSize, 0);
}

bool writeBlock(uint32_t lba, const uint8_t *src) {
    if (!gpio_get_level(tft::oe) || (!blockAddress && lba > 0x7fffff)) return false;
    Bus bus;
    if (command(24, blockAddress ? lba : lba * blockSize)) return false;
    transfer();
    transfer(0xfe);
    for (unsigned i=0; i<blockSize; ++i) transfer(src[i]);
    const uint16_t sum = crc(src, blockSize, 0);
    transfer(sum >> 8);
    transfer(sum);
    if ((transfer() & 0x1f) != 0x05) return false;
    transfer(); // eight clocks to start programming before testing busy
    const uint32_t start = millis();
    while (transfer() != 0xff) {
        if (millis() - start > 500) return false;
        delay(1);
    }
    // CMD13 R2 includes programming and write-protection errors.
    return command(13, 0) == 0 && transfer() == 0;
}

DSTATUS status(BYTE) { return ready ? 0 : STA_NOINIT; }
DRESULT readCard(BYTE, BYTE *dst, DWORD lba, UINT n) {
    if (!ready) return RES_NOTRDY;
    for (UINT i=0; i<n; ++i) {
        if (millis()-started > 2500 || !readBlock(lba+i,dst+i*blockSize)) return RES_ERROR;
        if ((i & 7) == 7) delay(1);
    }
    return RES_OK;
}
DRESULT writeCard(BYTE, const BYTE *src, DWORD lba, UINT n) {
    if (!ready) return RES_NOTRDY;
    // Verify physical sectors (including FAT directory updates) below
    // the FatFs cache. No queued writes remain for CTRL_SYNC.
    static uint8_t check[blockSize];
    for (UINT i=0; i<n; ++i, src += blockSize) {
        if (millis()-started > 2500 || !writeBlock(lba+i, src) ||
            !readBlock(lba+i, check) || memcmp(src, check, blockSize)) return RES_ERROR;
    }
    return RES_OK;
}
DRESULT ioctlCard(BYTE, BYTE cmd, void *data) {
    if (cmd == GET_SECTOR_SIZE) *static_cast<WORD *>(data) = blockSize;
    else if (cmd != CTRL_SYNC) return RES_PARERR;
    return RES_OK;
}
const ff_diskio_impl_t driver = {status, status, readCard, writeCard, ioctlCard};

Result volume() {
    if (mounted) return Ok;
    if (drive == FF_DRV_NOT_USED) {
        if (ff_diskio_get_drive(&drive) != ESP_OK) return NoVolume;
        ff_diskio_register(drive, &driver);
        root[0] = '0' + drive;
    }
    f_mount(nullptr, root, 0);
    ready = initialize();
    if (!ready) return NoCard;
    if (f_mount(&fs, root, 1) != FR_OK) return NoVolume;
    mounted = true;
    return Ok;
}

// The volume remains mounted while browsing. Re-registering it would
// invalidate both FatFs file handles, even if the user pressed Esc.
Result catalog(bool hard, unsigned page, uint8_t *dst) {
    count = 0;
    hardNames = hard;
    Result status = volume();
    if (status != Ok) return status;
    FF_DIR dir;
    if (f_opendir(&dir, root) != FR_OK) return NoVolume;
    FILINFO info;
    memset(names, 0, sizeof names);
    Result result = Ok;
    unsigned skip = page * maxImages;
    for (unsigned i=0; i<512 && count < maxImages; ++i) {
        if (millis()-started > 2500 || f_readdir(&dir,&info) != FR_OK) {
            result = ReadError;
            break;
        }
        if (!info.fname[0]) break;
        const char *name = info.fname;
        size_t len = strlen(name);
        if ((info.fattrib & (AM_DIR|AM_HID|AM_SYS)) || name[0] == '.' ||
            len < 5 || len >= nameSize || strcasecmp(name+len-4, ".img") ||
            (hard ? !hardDiskImage(info.fsize) : imageFormat(info.fsize) == Unsupported)) continue;
        bool printable = true;
        for (size_t j=0; j<len; ++j)
            if (name[j] < 32 || name[j] > 126) printable = false;
        if (!printable) continue;
        if (skip) --skip;
        else memcpy(names[count++], name, len);
    }
    f_closedir(&dir);
    if (result != Ok) { count = 0; return result; }
    if (!count) return Empty;
    dst[0] = count;
    memcpy(dst+1,names,sizeof names);
    return Ok;
}

struct CardStore {
    Format format(unsigned d) const {
        return imageFormat(f_size(&slots[d].file));
    }

    const char *lookup(unsigned i) const {
        return !hardNames && i < count ? names[i] : nullptr;
    }
    const char *lookupHard(unsigned i) const {
        return hardNames && i < count ? names[i] : nullptr;
    }

    // `s` stays as it is without a saved one. Returns false after an error.
    static bool load(const char *key, Selection &s) {
        nvs_handle_t handle;
        esp_err_t err = nvs_open("smart-floppy", NVS_READONLY, &handle);
        if (err == ESP_ERR_NVS_NOT_FOUND) return true;
        if (err != ESP_OK) return false;
        size_t len = sizeof s;
        Selection value;
        err = nvs_get_blob(handle, key, &value, &len);
        nvs_close(handle);
        if (err == ESP_ERR_NVS_NOT_FOUND) return true;
        if (err != ESP_OK || len != sizeof s) return false;
        s = value;
        return true;
    }

    static bool save(const char *key, const Selection &s) {
        nvs_handle_t handle;
        if (nvs_open("smart-floppy", NVS_READWRITE, &handle) != ESP_OK) return false;
        bool ok = nvs_set_blob(handle, key, &s, sizeof s) == ESP_OK &&
                  nvs_commit(handle) == ESP_OK;
        nvs_close(handle);
        return ok;
    }

    bool load(Selection (&saved)[2]) {
        memset(saved, 0, sizeof saved);
        return load("a", saved[0]) && load("b", saved[1]);
    }
    bool save(unsigned d, const Selection &s) { return save(d ? "b" : "a", s); }

    bool loadHard(Selection &s) { return load("c", s); }
    bool saveHard(const Selection &s) { return save("c", s); }
    void activateHard();
    uint8_t openHard(const Selection &s);
    uint8_t probeHard(const Selection &s);

    void close(unsigned d) {
        Image &image = slots[d];
        if (image.opened) f_close(&image.file);
        image.opened = image.writable = false;
    }

    Result open(unsigned d, const Selection &s) {
        Result status = volume();
        if (status != Ok) return status;
        char path[sizeof root + nameSize];
        snprintf(path, sizeof path, "%s%s", root, s.name);
        Image &image = slots[d];
        const bool rw = s.access == ReadWrite;
        FRESULT result = f_open(&image.file, path, FA_READ | (rw ? FA_WRITE : 0));
        if (rw && (result == FR_DENIED || result == FR_WRITE_PROTECTED)) return Protected;
        if (result != FR_OK) return BadImage;
        image.opened = true;
        image.writable = rw;
        if (format(d) == Unsupported) {
            close(d);
            return BadImage;
        }
        return Ok;
    }
};
CardStore store;
Drives<CardStore> disks(store);

struct HardDiskFile {
    SectorMap map;
    Geometry geometry;
};
// Validate candidates and new images without touching the map in use.
HardDiskFile hard, trial;
HardDrive<CardStore> hardDrive(store);

// Fails if the file is in too many pieces.
bool mapFile(FIL &file, uint32_t sectors, SectorMap &map) {
    const uint32_t begun = started, step = fs.csize;
    map.clear();
    for (uint32_t at = 0; at < sectors; at += step) {
        started = millis();
        // One sector into a cluster selects it without reading any data. The
        // BIOS gives up after five seconds.
        if (started - begun >= 4000 ||
            f_lseek(&file, FSIZE_t(at + 1) * blockSize) != FR_OK ||
            !map.add(fs.database + (file.clust - 2) * step, min(step, sectors - at)))
            return false;
    }
    return true;
}

// The file stays closed: its clusters are fixed, and only the sectors of the
// map are read or written. Returns the mode, Missing without a usable file.
uint8_t openHardDisk(const Selection &s, HardDiskFile &disk) {
    disk.geometry = {};
    if (volume() != Ok) return Missing;
    started = millis();
    char path[sizeof root + nameSize];
    snprintf(path, sizeof path, "%s%s", root, s.name);
    FILINFO info;
    if (f_stat(path, &info) != FR_OK || (info.fattrib & AM_DIR) ||
        imageFormat(info.fsize) != Unsupported) return Missing;
    static FIL file;
    if (f_open(&file, path, FA_READ) != FR_OK) return Missing;
    const uint32_t sectors = info.fsize / blockSize;
    const bool mapped = mapFile(file, sectors, disk.map);
    f_close(&file);
    uint32_t first;
    static uint8_t mbr[blockSize];
    bool certain;
    if (!mapped || !disk.map.find(0, first) || readCard(0, mbr, first, 1) != RES_OK ||
        !readGeometry(mbr, sectors, disk.geometry, certain)) return Missing;
    return certain && s.access == ReadWrite && !(info.fattrib & AM_RDO) ? ReadWrite : ReadOnly;
}
uint8_t CardStore::openHard(const Selection &s) { return openHardDisk(s, hard); }
uint8_t CardStore::probeHard(const Selection &s) { return openHardDisk(s, trial); }
void CardStore::activateHard() { hard = trial; }

// A new image grows under this name. What an interrupted one left behind is
// removed before the next.
constexpr char unfinishedName[] = "SMARTIO.TMP";
struct {
    FIL file;
    NewImage content;
    uint32_t kb;
    char name[nameSize];
    bool opened, old;

    uint32_t size() const { return f_size(&file) / blockSize; }
} fresh;

// Follow the clusters up to this sector and allocate the missing ones.
bool walk(FIL &file, uint32_t sector) {
    uint32_t at = f_tell(&file) / blockSize;
    if (at > sector) at = 0;
    do {
        started = millis();
        at = min(at + 128 * fs.csize, sector);
        if (f_lseek(&file, FSIZE_t(at) * blockSize) != FR_OK ||
            f_tell(&file) != FSIZE_t(at) * blockSize) return false;
    } while (at < sector);
    return true;
}

// Every request leaves a file that matches its directory entry.
Result resize(uint32_t target) {
    FIL &file = fresh.file;
    const uint32_t begun = millis(), step = 128 * fs.csize;
    bool full = false;
    while (!full && fresh.size() != target && millis() - begun < 2000) {
        const uint32_t size = fresh.size();
        started = millis();
        if (size > target) {
            // FatFs frees the clusters one by one, 256 MB can have 65,000.
            const uint32_t part = 32 * step;
            if (!walk(file, size - target > part ? size - part : target) ||
                f_truncate(&file) != FR_OK) return WriteError;
        } else if (size < fresh.content.written()) {
            static uint8_t sector[blockSize];
            UINT n = 0;
            fresh.content.sector(size, sector);
            if (f_write(&file, sector, blockSize, &n) != FR_OK) return WriteError;
            full = n != blockSize;
        } else {
            full = !walk(file, min(size + step, target));
            if (f_error(&file)) return WriteError;
        }
    }
    started = millis();
    if (f_sync(&file) != FR_OK) return WriteError;
    return full ? CardFull : fresh.size() == target ? Ok : Unfinished;
}

Result startImage(const ImageCommand &c, const char *path, const char *unfinished) {
    const uint32_t kb = tableWord(c.kb);
    const NewImage content(kb);
    if (!content.sectors()) return Invalid;
    FILINFO info;
    const FRESULT found = f_stat(path, &info);
    if (found != FR_NO_FILE)
        return found == FR_OK ? NameTaken : found == FR_INVALID_NAME ? Invalid : ReadError;
    fresh.opened = false;
    if (f_open(&fresh.file, unfinished, FA_OPEN_ALWAYS | FA_READ | FA_WRITE) != FR_OK) return WriteError;
    fresh.opened = fresh.old = true;
    fresh.content = content;
    fresh.kb = kb;
    memcpy(fresh.name, c.name, nameSize);
    return Ok;
}

Result finishImage(const char *path, const char *unfinished) {
    if (fresh.size() != fresh.content.sectors()) return Invalid;
    if (fresh.content.hardDisk() && !mapFile(fresh.file, fresh.size(), trial.map)) return Fragmented;
    fresh.opened = false;
    return f_close(&fresh.file) == FR_OK && f_rename(unfinished, path) == FR_OK ? Ok : WriteError;
}

// Compare long names. FatFs also finds a file by its short alias, under which
// no drive knows it.
Result findImage(const char *name, FILINFO &info) {
    FF_DIR dir;
    if (f_opendir(&dir, root) != FR_OK) return NoVolume;
    Result result = ReadError;
    while (millis() - started < 2500 && f_readdir(&dir, &info) == FR_OK) {
        if (info.fname[0] && strcasecmp(info.fname, name)) continue;
        result = !info.fname[0] || (info.fattrib & (AM_DIR|AM_HID|AM_SYS)) ? BadImage : Ok;
        break;
    }
    f_closedir(&dir);
    started = millis();
    return result;
}

// FatFs frees the clusters one by one, too slow for a hard disk in one
// request. The file gets shorter from its end instead. An interrupted one stays
// on the card under its name. The chain is followed once: `marks` has the last
// cluster before each part.
struct {
    FIL file;
    char name[nameSize];
    bool opened, marked;
    uint32_t part;        // clusters
    unsigned count;
    DWORD marks[256];

    uint64_t end(unsigned i) const { return uint64_t(i + 1) * part * fs.csize * blockSize; }
} doomed;

Result removeImage(const ImageCommand &c, const char *path) {
    const uint32_t begun = millis();
    FIL &file = doomed.file;
    if (!doomed.opened || strcasecmp(doomed.name, c.name)) {
        FILINFO info;
        const Result found = findImage(c.name, info);
        if (found != Ok) return found;
        if (info.fattrib & AM_RDO) return Protected;
        if (f_open(&file, path, FA_READ | FA_WRITE) != FR_OK) return WriteError;
        doomed.part = max<uint32_t>(32 * 128, info.fsize / (fs.csize * blockSize) / 256 + 1);
        doomed.count = 0;
        doomed.marked = false;
        doomed.opened = true;
        memcpy(doomed.name, c.name, nameSize);
    }
    while (!doomed.marked) {
        const uint64_t end = doomed.end(doomed.count);
        doomed.marked = end >= f_size(&file);
        if (doomed.marked) break;
        if (millis() - begun >= 2000) return Unfinished;
        if (!walk(file, end / blockSize)) {
            doomed.opened = false;
            return ReadError;
        }
        doomed.marks[doomed.count++] = file.clust;
    }
    while (doomed.count) {
        if (millis() - begun >= 2000) return Unfinished;
        started = millis();
        --doomed.count;
        // What f_lseek does, without the way from the start of the file.
        file.fptr = doomed.end(doomed.count);
        file.clust = doomed.marks[doomed.count];
        if (f_truncate(&file) != FR_OK || f_sync(&file) != FR_OK) {
            doomed.opened = false;
            return WriteError;
        }
    }
    started = millis();
    doomed.opened = false;
    return f_close(&file) == FR_OK && f_unlink(path) == FR_OK ? Ok : WriteError;
}

Result moveImage(const ImageCommand &c, const char *path) {
    if (!validName(c.target)) return Invalid;
    FILINFO info;
    const Result found = findImage(c.name, info);
    if (found != Ok) return found;
    char target[sizeof root + nameSize];
    snprintf(target, sizeof target, "%s%s", root, c.target);
    doomed.opened = false; // it knows the old directory entry
    switch (f_rename(path, target)) {
    case FR_OK: return Ok;
    case FR_EXIST: return NameTaken;
    case FR_INVALID_NAME: return Invalid;
    default: return WriteError;
    }
}
} // namespace

void begin() {
    delay(2);
    ready = initialize(); // put the card into SPI mode before TFT/U8 traffic
}

Result hardDiskParameters(uint8_t *dst) {
    started = millis();
    char *name = reinterpret_cast<char *>(dst) + hardDiskSize;
    const uint8_t mode = hardDrive.start(name);
    writeParameters(dst, hardDrive.ready() ? hard.geometry : Geometry{}, mode);
    return Ok;
}

Result hardDisk(uint8_t op, uint32_t lba, uint8_t *data) {
    started = millis();
    if (!hardDrive.resume()) return NoDisk;
    uint32_t sector;
    if (lba >= hard.geometry.total() || !hard.map.find(lba, sector)) return Invalid;
    if (op != Write) return readCard(0, data, sector, 1) == RES_OK ? Ok : ReadError;
    if (!hardDrive.writable()) return Protected;
    return writeCard(0, data, sector, 1) == RES_OK ? Ok : WriteError;
}

static Result createImage(const ImageCommand &c, const char *path) {
    if (c.level > fullLevel + 1) return Invalid;
    Result status = Ok;
    char unfinished[sizeof root + sizeof unfinishedName];
    snprintf(unfinished, sizeof unfinished, "%s%s", root, unfinishedName);
    if (!fresh.opened || fresh.kb != tableWord(c.kb) || strcasecmp(fresh.name, c.name)) {
        if (c.level != 1) return c.level ? Invalid : Ok;
        status = startImage(c, path, unfinished);
        if (status != Ok) return status;
    }
    if (c.level > fullLevel) return finishImage(path, unfinished);
    const uint32_t total = fresh.content.sectors();
    if (fresh.old) {
        status = resize(0);
        fresh.old = status == Unfinished;
        // The count is unknown if the card has none.
        if (status == Ok && fs.free_clst < fs.n_fatent && fs.free_clst < total / fs.csize) return CardFull;
    }
    if (status == Ok) status = resize(c.level == fullLevel ? total : total / fullLevel * c.level);
    if (status == Ok && !c.level) {
        fresh.opened = false;
        if (f_close(&fresh.file) != FR_OK || f_unlink(unfinished) != FR_OK) return WriteError;
    }
    // FatFs refuses a file after an error.
    if (status == WriteError) fresh.opened = false;
    return status;
}

Result imageRequest(const ImageCommand &c) {
    started = millis();
    if (!validName(c.name)) return Invalid;
    Result status = volume();
    if (status != Ok) return status;
    char path[sizeof root + nameSize];
    snprintf(path, sizeof path, "%s%s", root, c.name);
    if (c.action == newImage) return createImage(c, path);
    if (disks.holds(c.name) || hardDrive.holds(c.name)) return InDrive;
    status = c.action == deleteImage ? removeImage(c, path) : moveImage(c, path);
    if (status == Ok) count = 0; // a selection needs a new list
    return status;
}

Result request(uint8_t op, uint16_t arg, uint8_t *dst) {
    started = millis();
    if (op == List) {
        const unsigned kind = arg % (1 << listPage);
        return kind <= listHardDisks ? catalog(kind == listHardDisks, arg >> listPage, dst) : Invalid;
    }
    if (op == Configure) return (arg & 0xf00) == configureC ? hardDrive.configure(uint8_t(arg), dst)
                                                           : disks.configure(arg, dst);
    if ((op != Read && op != Write && op != ReadB && op != WriteB) || arg >= sectors) return Invalid;
    Image &slot = slots[op == ReadB || op == WriteB];
    if (!slot.opened) return NoDisk;
    FIL &image = slot.file;
    // FatFs can extend writable files on seek, including during a read.
    if (!sectorFits(arg, f_size(&image))) return Invalid;
    UINT n = 0;
    DWORD offset = DWORD(arg) * blockSize;
    if (op == Write || op == WriteB) {
        if (!slot.writable) return Protected;
        if (f_lseek(&image, offset) != FR_OK || f_tell(&image) != offset ||
            f_write(&image, dst, blockSize, &n) != FR_OK || n != blockSize ||
            f_sync(&image) != FR_OK) return WriteError;
        return Ok;
    }
    if (f_lseek(&image, offset) != FR_OK || f_tell(&image) != offset ||
        f_read(&image, dst, blockSize, &n) != FR_OK || n != blockSize) return ReadError;
    return Ok;
}
}
