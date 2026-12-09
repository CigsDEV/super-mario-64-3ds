// Encode the composited LCD target. Portrait BGR8 is column-major, bottom to top.
#pragma once
#include <png.h>
#include <cstdint>
#include <cstdio>

namespace sm64ds::forge {
inline bool write_lcd_png(const char* path, const std::uint8_t* portrait, unsigned width) {
    if (!portrait || (width != 400 && width != 320)) return false;
    auto* file = std::fopen(path, "wb");
    if (!file) return false;
    auto png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    auto info = png ? png_create_info_struct(png) : nullptr;
    bool ok = false;
    if (info && !setjmp(png_jmpbuf(png))) {
        png_init_io(png, file);
        png_set_IHDR(png, info, width, 240, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
        png_set_compression_level(png, 1);
        png_set_compression_mem_level(png, 5);
        png_set_filter(png, PNG_FILTER_TYPE_BASE, PNG_FILTER_SUB);
        png_write_info(png, info);
        std::uint8_t row[400 * 3];
        for (unsigned y = 0; y < 240; ++y) {
            for (unsigned x = 0; x < width; ++x) {
                const auto* pixel = portrait + (x * 240 + 239 - y) * 3;
                row[3*x] = pixel[2];
                row[3*x+1] = pixel[1];
                row[3*x+2] = pixel[0];
            }
            png_write_row(png, row);
        }
        png_write_end(png, info);
        ok = true;
    }
    if (png) png_destroy_write_struct(&png, &info);
    return std::fclose(file) == 0 && ok;
}
}
