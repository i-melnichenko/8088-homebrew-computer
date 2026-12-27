#pragma once
#include <stdint.h>
#include <string.h>

// Contents of a new image: an empty DOS volume, on a hard disk behind a
// partition table. No card access here.
namespace floppy {
// No system yet. Print the text that follows, wait for a key and boot again.
constexpr uint8_t noSystem[] = {
    0x31, 0xdb,                         // xor bx, bx
    0x0e, 0x1f,                         // push cs / pop ds
    0xfc,                               // cld
    0xe8, 0x00, 0x00,                   // call text
    0x5e,                               // text: pop si
    0x83, 0xc6, 0x15,                   // add si, message - text
    0xac,                               // next: lodsb
    0x84, 0xc0,                         // test al, al
    0x74, 0x06,                         // jz wait
    0xb4, 0x0e,                         // mov ah, 0Eh
    0xcd, 0x10,                         // int 10h
    0xeb, 0xf5,                         // jmp next
    0x31, 0xc0,                         // wait: xor ax, ax
    0xcd, 0x16,                         // int 16h
    0xcd, 0x19,                         // int 19h
    '\r','\n','N','o',' ','s','y','s','t','e','m',' ','o','n',' ','t','h','i','s',' ','d','i','s','k','.',
    '\r','\n','P','r','e','s','s',' ','a',' ','k','e','y',' ','t','o',' ','r','e','t','r','y','.','\r','\n', 0
};

// Start the active partition. Runs at 0000:0600, noSystem follows.
constexpr uint8_t partitionLoader[] = {
    0xfa,                               // cli
    0x31, 0xc0,                         // xor ax, ax
    0x8e, 0xd0,                         // mov ss, ax
    0xbc, 0x00, 0x7c,                   // mov sp, 7C00h
    0xfb,                               // sti
    0x8e, 0xd8,                         // mov ds, ax
    0x8e, 0xc0,                         // mov es, ax
    0xfc,                               // cld
    0x89, 0xe6,                         // mov si, sp
    0xbf, 0x00, 0x06,                   // mov di, 0600h
    0xb9, 0x00, 0x01,                   // mov cx, 256
    0xf3, 0xa5,                         // rep movsw
    0xea, 0x1d, 0x06, 0x00, 0x00,       // jmp 0000:moved
    0xbe, 0xbe, 0x07,                   // moved: mov si, 07BEh
    0x80, 0x3c, 0x80,                   // next: cmp byte [si], 80h
    0x74, 0x0b,                         // je found
    0x83, 0xc6, 0x10,                   // add si, 16
    0x81, 0xfe, 0xfe, 0x07,             // cmp si, 07FEh
    0x72, 0xf2,                         // jb next
    0xeb, 0x18,                         // jmp failed
    0x8b, 0x14,                         // found: mov dx, [si]
    0x8b, 0x4c, 0x02,                   // mov cx, [si+2]
    0x89, 0xe3,                         // mov bx, sp
    0xb8, 0x01, 0x02,                   // mov ax, 0201h
    0xcd, 0x13,                         // int 13h
    0x72, 0x0a,                         // jc failed
    0x81, 0x3e, 0xfe, 0x7d, 0x55, 0xaa, // cmp word [7DFEh], 0AA55h
    0x75, 0x02,                         // jne failed
    0xff, 0xe3                          // jmp bx
};                                      // failed:
static_assert(sizeof partitionLoader + sizeof noSystem <= 446 && 62 + sizeof noSystem <= 510,
              "the code ends before the partition table and the signature");

class NewImage {
    static constexpr unsigned sectorSize = 512, heads = 16, perTrack = 63, cylinder = heads * perTrack;
    uint32_t total = 0, start = 0, volume = 0; // sectors
    uint16_t fat = 0, root = 0;                // sectors of one FAT, directory entries
    uint8_t cluster = 0, media = 0;
    bool wide = false;                         // FAT16

    static void put(uint8_t *dst, uint32_t value, unsigned size) {
        while (size--) {
            *dst++ = uint8_t(value);
            value >>= 8;
        }
    }

    // Head, sector and cylinder of a partition table.
    static void address(uint8_t *dst, uint32_t lba) {
        const unsigned at = lba / cylinder;
        dst[0] = lba / perTrack % heads;
        dst[1] = (lba % perTrack + 1) | (at >> 8) << 6;
        dst[2] = uint8_t(at);
    }

    void partitionTable(uint8_t *dst) const {
        memcpy(dst, partitionLoader, sizeof partitionLoader);
        memcpy(dst + sizeof partitionLoader, noSystem, sizeof noSystem);
        uint8_t *entry = dst + 446;
        entry[0] = 0x80;                       // active
        address(entry + 1, start);
        entry[4] = !wide ? 1 : volume < 65536 ? 4 : 6;
        address(entry + 5, start + volume - 1);
        put(entry + 8, start, 4);
        put(entry + 12, volume, 4);
    }

    void bootSector(uint8_t *dst) const {
        memcpy(dst, "\xeb\x3c\x90MSDOS3.3", 11);
        put(dst + 11, sectorSize, 2);
        dst[13] = cluster;
        dst[14] = 1;                           // reserved
        dst[16] = 2;                           // FATs
        put(dst + 17, root, 2);
        put(dst + 19, volume < 65536 ? volume : 0, 2);
        dst[21] = media;
        put(dst + 22, fat, 2);
        dst[24] = start ? perTrack : volume == 2880 ? 18 : 9;
        dst[26] = start ? heads : 2;
        put(dst + 28, start, 4);
        put(dst + 32, volume < 65536 ? 0 : volume, 4);
        dst[36] = start ? 0x80 : 0;            // drive
        memcpy(dst + 62, noSystem, sizeof noSystem);
    }

public:
    static constexpr uint32_t smallest = 5 * 1024, largest = 256 * 1024; // KB of a hard disk

    NewImage() = default;
    // Three floppy formats, a hard disk is cut to whole cylinders. MS-DOS 3.31
    // starts from up to 256 MB, 16 KB clusters overwrite its loader.
    // sectors() is 0 for any other size.
    explicit NewImage(uint32_t kb) {
        if (kb == 360 || kb == 720 || kb == 1440) {
            total = volume = kb * 2;
            cluster = kb == 1440 ? 1 : 2;
            root = kb == 1440 ? 224 : 112;
            media = kb == 360 ? 0xfd : kb == 720 ? 0xf9 : 0xf0;
        } else if (kb >= smallest && kb <= largest) {
            total = kb * 2 / cylinder * cylinder;
            start = perTrack;
            volume = total - cylinder - start; // DOS leaves out the last cylinder
            wide = volume >= 32680;
            cluster = wide ? 4 : 8;
            root = 512;
            media = 0xf8;
        } else return;
        // The loader in IO.SYS has room for a FAT of 64 KB. FORMAT chooses the
        // same cluster sizes.
        for (;; cluster *= 2) {
            fat = 0;
            uint32_t entries;
            do {
                ++fat;
                entries = (volume - 1 - root / 16 - 2 * fat) / cluster + 2;
            } while (fat * sectorSize * 2 < entries * (wide ? 4 : 3));
            if (fat <= 128) return;
        }
    }

    bool hardDisk() const { return start; }
    uint32_t sectors() const { return total; }

    // Sectors that have to be written, from the first one on. A floppy is
    // erased as a whole. On a hard disk the rest keeps what the card held.
    uint32_t written() const {
        return start ? start + 1 + 2 * fat + root / 16 : total;
    }

    void sector(uint32_t n, uint8_t *dst) const {
        memset(dst, 0, sectorSize);
        if (n < start) {
            if (n) return;
            partitionTable(dst);
        } else {
            n -= start;
            if (n == 1 || n == 1u + fat) {
                memset(dst, 0xff, wide ? 4 : 3);
                dst[0] = media;
            }
            if (n) return;
            bootSector(dst);
        }
        dst[510] = 0x55;
        dst[511] = 0xaa;
    }
};
}
