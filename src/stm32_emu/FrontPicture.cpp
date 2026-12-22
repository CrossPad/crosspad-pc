/**
 * @file FrontPicture.cpp
 * @brief Unpacks the pictures of src/stm32_emu/front/.
 */

#include "FrontPicture.hpp"

#include <cstdio>

/* C only: the header puts its C++ wrappers inside extern "C". */
#define LODEPNG_NO_COMPILE_CPP
#include "lvgl/src/libs/lodepng/lodepng.h"

lv_draw_buf_t* emu_front_decode(const unsigned char* png, size_t len, lv_color_format_t cf)
{
    unsigned char* out = nullptr;
    unsigned w = 0, h = 0;
    /* LVGL's lodepng hands back a draw buffer: ARGB8888 sized, RGBA ordered. */
    if (lodepng_decode32(&out, &w, &h, png, len) != 0 || !out) {
        printf("[STM32 EMU] a picture of the device front does not decode\n");
        return nullptr;
    }
    lv_draw_buf_t* rgba = reinterpret_cast<lv_draw_buf_t*>(out);

    if (cf == LV_COLOR_FORMAT_A8) {
        lv_draw_buf_t* mask = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_A8, 0);
        if (mask) {
            for (unsigned y = 0; y < h; y++) {
                const uint8_t* src = rgba->data + y * rgba->header.stride;
                uint8_t* dst = mask->data + y * mask->header.stride;
                for (unsigned x = 0; x < w; x++) dst[x] = src[x * 4];
            }
        }
        lv_draw_buf_destroy(rgba);
        return mask;
    }

    for (unsigned y = 0; y < h; y++) {
        uint8_t* p = rgba->data + y * rgba->header.stride;
        for (unsigned x = 0; x < w; x++, p += 4) {
            const uint8_t r = p[0];
            p[0] = p[2];
            p[2] = r;
        }
    }
    rgba->header.cf = cf;
    return rgba;
}
