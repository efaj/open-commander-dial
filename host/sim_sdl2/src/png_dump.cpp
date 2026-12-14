#include "png_dump.hpp"

#include <cstdio>
#include <png.h>
#include <vector>

namespace sim {

bool write_rgb565_bezel_png(const char* path, const uint16_t* fb, uint16_t w, uint16_t h,
                            const SdlBoardHal& hal) {
    std::vector<uint32_t> argb(static_cast<size_t>(w) * h);
    for (size_t i = 0; i < argb.size(); ++i) {
        const uint16_t c = fb[i];
        const uint32_t r = ((c >> 11) & 0x1FU) * 255U / 31U;
        const uint32_t g = ((c >> 5) & 0x3FU) * 255U / 63U;
        const uint32_t b = (c & 0x1FU) * 255U / 31U;
        argb[i] = 0xFF000000U | (r << 16) | (g << 8) | b;
    }
    hal.apply_bezel_mask_argb(argb.data(), w, h);

    FILE* fp = std::fopen(path, "wb");
    if (fp == nullptr) {
        return false;
    }

    png_structp png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    if (png_ptr == nullptr) {
        std::fclose(fp);
        return false;
    }
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (info_ptr == nullptr) {
        png_destroy_write_struct(&png_ptr, nullptr);
        std::fclose(fp);
        return false;
    }
    if (setjmp(png_jmpbuf(png_ptr))) {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        std::fclose(fp);
        return false;
    }

    png_init_io(png_ptr, fp);
    png_set_IHDR(png_ptr, info_ptr, w, h, 8, PNG_COLOR_TYPE_RGB,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png_ptr, info_ptr);

    std::vector<uint8_t> row(static_cast<size_t>(w) * 3);
    for (uint16_t y = 0; y < h; ++y) {
        for (uint16_t x = 0; x < w; ++x) {
            const uint32_t px = argb[y * w + x];
            row[x * 3 + 0] = static_cast<uint8_t>((px >> 16) & 0xFFU);
            row[x * 3 + 1] = static_cast<uint8_t>((px >> 8) & 0xFFU);
            row[x * 3 + 2] = static_cast<uint8_t>(px & 0xFFU);
        }
        png_write_row(png_ptr, row.data());
    }

    png_write_end(png_ptr, nullptr);
    png_destroy_write_struct(&png_ptr, &info_ptr);
    std::fclose(fp);
    return true;
}

} // namespace sim
