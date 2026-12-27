#pragma once
#include <stdint.h>
#include <string.h>

// Hard disk C: a raw image with a partition table. No card access here.
namespace floppy {
constexpr unsigned hardDiskSize = 20; // without the name

struct Geometry {
    uint16_t cylinders;
    uint8_t heads, sectors;

    uint32_t total() const { return uint32_t(cylinders) * heads * sectors; }
};

inline uint32_t tableWord(const uint8_t *p) {
    return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24;
}

// True if an address of the partition table names this sector. Beyond cylinder
// 1023 it is the last one of the geometry. Sector 0 and the address FE FF FF
// carry no information.
inline bool agrees(const uint8_t *chs, uint32_t lba, unsigned heads, unsigned perTrack) {
    const unsigned head = chs[0], sector = chs[1] & 63, cylinder = chs[2] | (chs[1] & 0xc0) << 2;
    if (!sector || (cylinder == 1023 && head >= 254)) return true;
    const uint32_t end = 1024 * heads * perTrack;
    if (lba >= end) lba = end - 1;
    return head < heads && sector <= perTrack &&
           (cylinder * heads + head) * perTrack + sector - 1 == lba;
}

inline bool fits(const uint8_t *mbr, unsigned heads, unsigned perTrack) {
    for (const uint8_t *p = mbr + 446; p < mbr + 510; p += 16) {
        const uint32_t start = tableWord(p + 8), size = tableWord(p + 12);
        if (p[4] && !(agrees(p + 1, start, heads, perTrack) &&
                      agrees(p + 5, start + size - 1, heads, perTrack))) return false;
    }
    return true;
}

// A disk from another computer has the geometry in which both ends of every
// partition agree with their LBA. A partition may end anywhere in a cylinder.
// certain=false if the table fits no geometry or several unusual ones.
// Returns false if too small.
inline bool readGeometry(const uint8_t *mbr, uint32_t sectors, Geometry &g, bool &certain) {
    g = {0, 16, 63};
    certain = true;
    uint32_t used = 0;
    if (mbr[510] == 0x55 && mbr[511] == 0xaa) {
        if (!fits(mbr, g.heads, g.sectors)) {
            unsigned found = 0;
            Geometry other = g;
            for (unsigned heads = 1; heads <= 255; ++heads)
                for (unsigned perTrack = 1; perTrack <= 63; ++perTrack)
                    if (fits(mbr, heads, perTrack)) {
                        other.heads = heads;
                        other.sectors = perTrack;
                        ++found;
                    }
            certain = found == 1;
            if (certain) g = other;
        }
        for (const uint8_t *p = mbr + 446; p < mbr + 510; p += 16) {
            const uint32_t end = tableWord(p + 8) + tableWord(p + 12);
            if (p[4] && end > used && end <= sectors) used = end;
        }
    }
    // The image may end with the partition, inside its last cylinder.
    const unsigned size = g.heads * g.sectors;
    uint32_t cylinders = sectors / size;
    if (used > cylinders * size) ++cylinders;
    g.cylinders = cylinders < 1024 ? cylinders : 1024;
    return g.cylinders > 2;
}

// The parameter table of the PC/AT (INT 41h) with the access mode in its
// reserved last byte, then the number of sectors.
inline void writeParameters(uint8_t *dst, const Geometry &g, uint8_t mode) {
    memset(dst, 0, hardDiskSize);
    dst[15] = mode;
    if (!g.cylinders) return;
    const uint16_t last = g.cylinders - 1;
    const uint32_t total = g.total();
    dst[0] = uint8_t(g.cylinders);
    dst[1] = uint8_t(g.cylinders >> 8);
    dst[2] = g.heads;
    dst[5] = dst[6] = 0xff;             // no write precompensation
    dst[8] = g.heads > 8 ? 8 : 0;
    dst[12] = uint8_t(last);
    dst[13] = uint8_t(last >> 8);
    dst[14] = g.sectors;
    for (unsigned i = 0; i < 4; ++i) dst[16+i] = uint8_t(total >> (8*i));
}

// Where the file lies on the card. FatFs follows the cluster chain from the
// start of the file on every step back, too slow for a large image.
class SectorMap {
    struct Run { uint32_t end, offset; }; // sectors below end are at LBA + offset
    static constexpr unsigned capacity = 128;
    Run runs[capacity];
    unsigned count = 0;

public:
    void clear() { count = 0; }
    uint32_t size() const { return count ? runs[count-1].end : 0; }

    // Append the next part of the file. Returns false if it has too many.
    bool add(uint32_t card, uint32_t sectors) {
        const uint32_t start = size(), offset = card - start;
        if (!count || runs[count-1].offset != offset) {
            if (count == capacity) return false;
            runs[count++].offset = offset;
        }
        runs[count-1].end = start + sectors;
        return true;
    }

    bool find(uint32_t lba, uint32_t &card) const {
        for (unsigned i = 0; i < count; ++i) {
            if (lba >= runs[i].end) continue;
            card = lba + runs[i].offset;
            return true;
        }
        return false;
    }
};
}
