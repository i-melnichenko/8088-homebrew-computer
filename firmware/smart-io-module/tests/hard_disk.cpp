#include "../src/hard_disk.h"
#include <cassert>
#include <initializer_list>

using namespace floppy;

static uint8_t mbr[512];

static void partition(unsigned slot, uint8_t type, const uint8_t (&start)[3], const uint8_t (&end)[3],
                      uint32_t lba, uint32_t size) {
    uint8_t *p = mbr + 446 + 16 * slot;
    p[4] = type;
    memcpy(p + 1, start, 3);
    memcpy(p + 5, end, 3);
    for (unsigned i = 0; i < 4; ++i) {
        p[8+i] = uint8_t(lba >> (8*i));
        p[12+i] = uint8_t(size >> (8*i));
    }
    mbr[510] = 0x55;
    mbr[511] = 0xaa;
}

// The table that a disk with this geometry has, from start up to end.
static void written(unsigned slot, unsigned heads, unsigned perTrack, uint32_t start, uint32_t end) {
    uint8_t chs[2][3];
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t lba = i ? end - 1 : start;
        if (lba >= 1024 * heads * perTrack) lba = 1024 * heads * perTrack - 1;
        const unsigned cylinder = lba / perTrack / heads;
        chs[i][0] = lba / perTrack % heads;
        chs[i][1] = (lba % perTrack + 1) | (cylinder >> 8) << 6;
        chs[i][2] = uint8_t(cylinder);
    }
    partition(slot, 6, chs[0], chs[1], start, end - start);
}

static void expect(uint32_t sectors, unsigned cylinders, unsigned heads, unsigned perTrack,
                   bool sure = true) {
    Geometry g;
    bool certain;
    assert(readGeometry(mbr, sectors, g, certain));
    assert(g.cylinders == cylinders && g.heads == heads && g.sectors == perTrack);
    assert(certain == sure && g.total() < 1u << 24);
}

int main() {
    // A blank image, up to the 1024 cylinders of INT 13h.
    Geometry g;
    bool certain;
    assert(!readGeometry(mbr, 2880, g, certain) && !readGeometry(mbr, 3023, g, certain));
    expect(3024, 3, 16, 63);
    expect(65536, 65, 16, 63);
    expect(1024 * 1008, 1024, 16, 63);
    expect(8000000, 1024, 16, 63);

    // A 20 MB disk with four heads and 17 sectors, second slot, cylinder 300.
    partition(1, 4, {1, 0x41, 0x2c}, {3, 0x91, 0x66}, 300 * 68 + 17, 315 * 68 - 17);
    expect(615 * 68, 615, 4, 17);

    // Partitions that end on any head and sector, also where the file ends.
    const uint8_t geometries[][2] = {{16,63}, {4,17}, {2,17}, {5,17}, {8,26}, {15,63}, {16,32},
                                     {64,32}, {128,63}, {255,63}};
    for (auto &real : geometries) {
        const unsigned heads = real[0], perTrack = real[1], cylinder = heads * perTrack;
        for (uint32_t start : {uint32_t(perTrack), uint32_t(cylinder), uint32_t(2048)})
            for (unsigned rest : {0u, 1u, perTrack, 3 * perTrack / 2, cylinder - 1}) {
                // Between two addresses on head 0 only the cylinder size is known.
                if (start != perTrack && rest && rest <= perTrack) continue;
                memset(mbr, 0, sizeof mbr);
                const uint32_t end = (2048 / cylinder + 300) * cylinder + rest;
                written(0, heads, perTrack, start, end);
                expect(end, (end + cylinder - 1) / cylinder, heads, perTrack);
            }
    }
    // Partitions beyond cylinder 1023 end on the last address.
    memset(mbr, 0, sizeof mbr);
    written(0, 16, 63, 63, 4000000);
    expect(4000000, 1024, 16, 63);
    written(0, 64, 32, 32, 4000000);
    expect(4000000, 1024, 64, 32);

    // Tools that write no CHS addresses, then a partition table without sense.
    for (uint8_t head : {0xfe, 0xff}) {
        partition(0, 6, {head, 0xff, 0xff}, {head, 0xff, 0xff}, 2048, 63488);
        expect(65536, 66, 16, 63);
    }
    partition(0, 6, {0, 0, 0}, {0, 0, 0}, 2048, 60000);
    expect(65536, 65, 16, 63);
    partition(0, 6, {1, 1, 0}, {15, 63, 64}, 32, 65488);
    expect(65536, 65, 16, 63, false);
    // Both 10 heads with 63 sectors and 15 with 42 fit.
    written(0, 10, 63, 630, 100 * 630 + 34);
    expect(65536, 65, 16, 63, false);
    // Of these 16 heads and 63 sectors go first.
    written(0, 16, 63, 1008, 60 * 1008 + 1);
    expect(65536, 65, 16, 63);
    mbr[511] = 0;
    expect(65536, 65, 16, 63);

    uint8_t record[hardDiskSize + 1];
    record[hardDiskSize] = 0x5a;
    writeParameters(record, {615, 4, 17}, 2);
    const uint8_t table[] = {0x67,2, 4, 0,0, 0xff,0xff, 0, 0, 0,0,0, 0x66,2, 17, 2, 0x5c,0xa3,0,0, 0x5a};
    assert(!memcmp(record, table, sizeof table));
    writeParameters(record, {1024, 16, 63}, 1);
    assert(record[1] == 4 && record[8] == 8 && record[15] == 1 && record[17] == 0xc0 && record[18] == 0x0f);
    writeParameters(record, {}, 3);
    for (unsigned i = 0; i < hardDiskSize; ++i) assert(record[i] == (i == 15 ? 3 : 0));

    // Neighbouring clusters join, a file may also continue lower on the card.
    static SectorMap map;
    uint32_t card;
    assert(!map.size() && !map.find(0, card));
    assert(map.add(5000, 64) && map.add(5064, 64) && map.add(1000, 64) && map.add(9000, 10));
    assert(map.size() == 202);
    assert(map.find(0, card) && card == 5000);
    assert(map.find(127, card) && card == 5127);
    assert(map.find(128, card) && card == 1000);
    assert(map.find(191, card) && card == 1063);
    assert(map.find(201, card) && card == 9009);
    assert(!map.find(202, card) && !map.find(0xffffffff, card));
    map.clear();
    for (unsigned i = 0; i < 128; ++i) assert(map.add(i * 100, 8));
    assert(!map.add(50000, 8) && map.size() == 1024);
    assert(map.find(1023, card) && card == 12707);
    assert(map.add(12708, 8) && map.size() == 1032); // the last run may still grow
}
