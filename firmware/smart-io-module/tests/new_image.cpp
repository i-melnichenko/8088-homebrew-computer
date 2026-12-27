#include "../src/new_image.h"
#include "../src/hard_disk.h"
#include <cassert>
#include <initializer_list>

using namespace floppy;

static uint8_t bytes[512];

static unsigned word(unsigned at) { return bytes[at] | bytes[at+1] << 8; }

static void read(const NewImage &image, uint32_t sector) {
    memset(bytes, 0x5a, sizeof bytes);
    image.sector(sector, bytes);
}

static void blank(const NewImage &image, uint32_t from, uint32_t to) {
    for (uint32_t n = from; n < to; ++n) {
        read(image, n);
        for (uint8_t b : bytes) assert(!b);
    }
}

// FATs and root directory after the boot sector in `bytes`.
static uint32_t volume(const NewImage &image, uint32_t start, uint32_t size, bool wide) {
    assert(bytes[0] == 0xeb && bytes[1] == 60 && bytes[2] == 0x90 && word(510) == 0xaa55);
    assert(word(11) == 512 && word(14) == 1 && bytes[16] == 2);
    assert(word(19) ? word(19) == size && !tableWord(bytes + 32) : size > 65535 && tableWord(bytes + 32) == size);
    assert(tableWord(bytes + 28) == start);
    const unsigned cluster = bytes[13], fat = word(22), root = word(17) / 16, media = bytes[21];
    const uint32_t data = 1 + 2 * fat + root, clusters = (size - data) / cluster;
    assert(cluster && !(cluster & (cluster - 1)));
    // Room for every cluster. A smaller FAT would leave more of them than it holds.
    const unsigned nibbles = wide ? 4 : 3;
    assert((clusters + 2) * nibbles <= fat * 1024);
    assert(((size - data + 2) / cluster + 2) * nibbles > (fat - 1) * 1024);
    assert(wide ? clusters >= 4087 && clusters < 65525 : clusters < 4085);
    for (unsigned n : {1u, 1 + fat}) {
        read(image, start + n);
        assert(bytes[0] == media && bytes[1] == 0xff && bytes[2] == 0xff && bytes[3] == (wide ? 0xff : 0));
        for (unsigned i = 4; i < sizeof bytes; ++i) assert(!bytes[i]);
        blank(image, start + n + 1, start + n + fat);
    }
    blank(image, start + 1 + 2 * fat, start + data);
    return data;
}

int main() {
    const struct { unsigned kb, cluster, root, media, fat, track; } floppies[] = {
        {360, 2, 112, 0xfd, 2, 9}, {720, 2, 112, 0xf9, 3, 9}, {1440, 1, 224, 0xf0, 9, 18}};
    for (auto &f : floppies) {
        const NewImage image(f.kb);
        assert(image.sectors() == 2 * f.kb && image.written() == image.sectors() && !image.hardDisk());
        read(image, 0);
        assert(bytes[13] == f.cluster && word(17) == f.root && bytes[21] == f.media);
        assert(word(22) == f.fat && word(24) == f.track && word(26) == 2 && !bytes[36]);
        const uint32_t data = volume(image, 0, 2 * f.kb, false);
        blank(image, data, image.sectors());
    }

    for (unsigned mb = 5; mb <= 256; ++mb) {
        const NewImage image(mb * 1024);
        const uint32_t total = image.sectors();
        assert(image.hardDisk() && total <= mb * 2048 && total + 1008 > mb * 2048);
        read(image, 0);
        Geometry g;
        bool certain;
        assert(readGeometry(bytes, total, g, certain) && certain);
        assert(g.heads == 16 && g.sectors == 63 && g.total() == total);
        const uint8_t *p = bytes + 446;
        const uint32_t size = tableWord(p + 12);
        const bool wide = size >= 32680;
        // As FDISK does, up to the cylinder before the last one.
        assert(p[0] == 0x80 && p[1] == 1 && tableWord(p + 8) == 63 && 63 + size == total - 1008);
        assert(p[4] == (!wide ? 1 : size < 65536 ? 4 : 6));
        for (unsigned i = 16; i < 64; ++i) assert(!p[i]);
        blank(image, 1, 63);
        read(image, 63);
        assert(word(24) == 63 && word(26) == 16 && bytes[21] == 0xf8 && bytes[36] == 0x80);
        assert(bytes[13] <= 16 && word(22) <= 128); // the limits of the DOS loader
        assert(image.written() == 63 + volume(image, 63, size, wide));
    }

    for (uint32_t kb : {0u, 1u, 359u, 361u, 1200u, 2880u, 5119u, 262145u, 516096u, 0xffffffffu})
        assert(!NewImage(kb).sectors());
}
