#pragma once

/**
 * @file FrontPicture.hpp
 * @brief The PNGs of src/stm32_emu/front/, embedded by CMake
 *        (cmake/embed_file.cmake; a new one goes into the list there).
 */

#include "lvgl/lvgl.h"
#include <cstddef>

#define CP_FRONT_PNG(name) \
    extern "C" const unsigned char cp_front_##name[]; \
    extern "C" const size_t cp_front_##name##_len;

#define CP_FRONT_DECODE(name, cf) emu_front_decode(cp_front_##name, cp_front_##name##_len, cf)

/// Unpack one: as XRGB8888/ARGB8888, or its red channel as an A8 mask. Decode
/// once and keep it: LVGL's image cache is far smaller than the window's
/// picture, which would be unpacked again on every redraw. nullptr on failure.
lv_draw_buf_t* emu_front_decode(const unsigned char* png, size_t len, lv_color_format_t cf);
