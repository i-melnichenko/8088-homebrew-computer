// Smart IO rev 1.0: the SD select is a 74HC595 output. The SPI signals
// are also the parallel U8 data bus. All access runs on the mailbox task.
#include <Arduino.h>
#include "driver/gpio.h"
#include "ff.h"
#include "diskio_impl.h"
#include "spi_bus.h"
#include "sd_link.h"

namespace floppy {
namespace {
constexpr auto miso = GPIO_NUM_42;
bool ready = false, blockAddress = false;
bool slow = true;
uint32_t started;
BYTE drive = FF_DRV_NOT_USED;
char root[] = "0:/";
FATFS fs;
FIL image;
bool opened = false, writable = false;
char names[maxImages][nameSize];
unsigned count = 0;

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

void closeImage() {
    if (opened) f_close(&image);
    opened = writable = false;
}

Result catalog(uint8_t *dst) {
    closeImage();
    count = 0;
    if (drive == FF_DRV_NOT_USED) {
        if (ff_diskio_get_drive(&drive) != ESP_OK) return NoVolume;
        ff_diskio_register(drive, &driver);
        root[0] = '0' + drive;
    }
    f_mount(nullptr, root, 0);
    ready = initialize();
    if (!ready) return NoCard;
    if (f_mount(&fs, root, 1) != FR_OK) return NoVolume;
    FF_DIR dir;
    if (f_opendir(&dir, root) != FR_OK) return NoVolume;
    FILINFO info;
    memset(names, 0, sizeof names);
    Result result = Ok;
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
            info.fsize != sectors*blockSize) continue;
        bool printable = true;
        for (size_t j=0; j<len; ++j)
            if (name[j] < 32 || name[j] > 126) printable = false;
        if (printable) memcpy(names[count++], name, len);
    }
    f_closedir(&dir);
    if (result != Ok) return result;
    if (!count) return Empty;
    dst[0] = count;
    memcpy(dst+1,names,sizeof names);
    return Ok;
}
} // namespace

void begin() {
    delay(2);
    ready = initialize(); // put the card into SPI mode before TFT/U8 traffic
}

Result request(uint8_t op, uint16_t arg, uint8_t *dst) {
    started = millis();
    if (op == List && arg == 0) return catalog(dst);
    const bool mounting = op == Mount || op == MountRW;
    if (mounting) {
        closeImage();
        if (arg >= count) return BadImage;
        char path[sizeof root + nameSize];
        snprintf(path,sizeof path,"%s%s",root,names[arg]);
        FRESULT result = f_open(&image, path, FA_READ | (op == MountRW ? FA_WRITE : 0));
        if (op == MountRW && (result == FR_DENIED || result == FR_WRITE_PROTECTED))
            return Protected;
        if (result != FR_OK) return BadImage;
        opened = true;
        if (f_size(&image) != sectors * blockSize) {
            closeImage();
            return BadImage;
        }
        arg = 0;
    } else if ((op != Read && op != Write) || arg >= sectors) return Invalid;
    UINT n = 0;
    DWORD offset = DWORD(arg) * blockSize;
    if (op == Write) {
        if (!opened || !writable) return Protected;
        if (f_lseek(&image, offset) != FR_OK || f_tell(&image) != offset ||
            f_write(&image, dst, blockSize, &n) != FR_OK || n != blockSize ||
            f_sync(&image) != FR_OK) return WriteError;
        return Ok;
    }
    if (!opened || f_lseek(&image, offset) != FR_OK || f_tell(&image) != offset ||
        f_read(&image, dst, blockSize, &n) != FR_OK || n != blockSize) {
        if (mounting) closeImage();
        return ReadError;
    }
    if (mounting && (dst[510] != 0x55 || dst[511] != 0xaa)) {
        closeImage();
        return BadImage;
    }
    if (mounting) writable = op == MountRW;
    return Ok;
}
}
