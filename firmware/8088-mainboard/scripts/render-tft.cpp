// Replay capture-tft.py through the Smart IO firmware, including the CP437
// font, physical row heights, debugger and RGB565 palette. No ESP32 SDK needed.
#include <cstdio>
#include <vector>
#include <png.h>
#include "debugger.h"
#include "text_raster.h"

static bool draw(uint8_t *dest, int width, Debugger &debugger) {
    int lo = getchar(), hi = getchar();
    if (lo < 0 || hi < 0) return false;
    std::vector<uint8_t> data(lo + 256*hi);
    if (data.empty() || fread(data.data(), 1, data.size(), stdin) != data.size()) return false;
    TextScreen screen;
    if (data[0] == 0xFB) {
        if (data.size() != 135) return false;
        if (data[1]) debugger.keyLatched(data[1], screen);
        debugger.latched(0xFB, screen);
        for (size_t i = 2; i < data.size(); ++i) {
            debugger.latched(0x20 | (data[i] >> 4), screen);
            debugger.latched(0x30 | (data[i] & 15), screen);
        }
        debugger.latched(0xFA, screen);
    } else {
        if (data.size() % 2) return false;
        for (size_t i = 0; i < data.size(); i += 2)
            screen.accept(data[i], data[i+1], 0);
    }
    if (screen.cols != 40) return false;
    int start, length, cells = 0;
    while (screen.nextSpan(0, start, length)) {
        uint8_t pixels[320*8*2];
        const int row = start/40, h = screen.height(row);
        tft::rasterText(screen, pixels, start, length, h);
        auto p = pixels;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < length*8; ++x) {
                unsigned rgb = p[0]*256 + p[1];
                p += 2;
                int at = (screen.top(row)+y)*width + (start%40)*8 + x;
                for (int i : {0, 1, width, width+1}) {
                    auto out = dest + (at*2+i)*3;
                    out[0] = (rgb >> 11)*255/31;
                    out[1] = (rgb >> 5 & 63)*255/63;
                    out[2] = (rgb & 31)*255/31;
                }
            }
        }
        cells += length;
    }
    return cells == 40*25;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        int n = getchar();
        if (n <= 0 || (n > 1 && n%2)) return 1;
        // A standalone screen has no border. Sheets keep paired columns.
        const int columns = n == 1 ? 1 : 2;
        const int gap = n == 1 ? 0 : 8;
        const int width = columns * (640+gap) + gap;
        png_image img{};
        img.version = PNG_IMAGE_VERSION;
        img.format = PNG_FORMAT_RGB;
        img.width = width;
        img.height = n/columns * (480+gap) + gap;
        std::vector<uint8_t> pixels(PNG_IMAGE_SIZE(img), 26);
        Debugger debugger;
        for (int view = 0; view < n; ++view) {
            int x = gap + view%columns * (640+gap), y = gap + view/columns * (480+gap);
            if (!draw(pixels.data() + (y*width+x)*3, width, debugger)) {
                fprintf(stderr, "Incomplete display frame %d for %s\n", view, argv[i]);
                return 1;
            }
        }
        if (!png_image_write_to_file(&img, argv[i], 0, pixels.data(), 0, nullptr)) {
            fprintf(stderr, "%s\n", img.message);
            return 1;
        }
    }
    return getchar() == EOF ? 0 : 1;
}
