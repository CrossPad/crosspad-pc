// The symbols the UI names are defined here, so LVGL must not declare them
// (they are const there, and plain data here). See lv_conf.h.
#define CP_HIRES_FONT_DEFS 1
#define LV_FONT_MONTSERRAT_14 0   // LVGL turns the default font on unless told
#include "lvgl/lvgl.h"

#include "PcHiresFonts.hpp"

#include <cstddef>

#define CP_HIRES_SIZES(X) \
    X(10) X(12) X(14) X(16) X(18) X(20) X(22) X(24) X(26) X(28) \
    X(30) X(32) X(34) X(36) X(38) X(40) X(42) X(44) X(46) X(48)

extern "C" {
// What the UI uses...
#define CP_SLOT(n) lv_font_t lv_font_montserrat_##n;
CP_HIRES_SIZES(CP_SLOT)
// ...and the bitmap fonts, compiled under these names (CMakeLists.txt).
#define CP_PX(n) extern const lv_font_t cp_px_montserrat_##n;
CP_HIRES_SIZES(CP_PX)

// crosspad-gui's two pixel faces, the same way.
lv_font_t cp_font_pixel_8;
lv_font_t cp_font_body_8;
extern const lv_font_t cp_px_font_pixel_8;
extern const lv_font_t cp_px_font_body_8;

extern const unsigned char cp_ttf_montserrat[];
extern const size_t cp_ttf_montserrat_len;
extern const unsigned char cp_ttf_symbols[];
extern const size_t cp_ttf_symbols_len;
}

namespace {

struct Face {
    int size;
    lv_font_t* slot;
    const lv_font_t* bitmap;
    lv_font_t* text = nullptr;     // Montserrat from the TTF
    lv_font_t* symbols = nullptr;  // FontAwesome, the text's fallback
};

#define CP_FACE(n) Face{n, &lv_font_montserrat_##n, &cp_px_montserrat_##n},
Face s_faces[] = {CP_HIRES_SIZES(CP_FACE)};

// A screen built by a static initializer still finds working fonts.
const bool s_bitmaps_in_place = [] {
    for (Face& f : s_faces) *f.slot = *f.bitmap;
    cp_font_pixel_8 = cp_px_font_pixel_8;
    cp_font_body_8 = cp_px_font_body_8;
    return true;
}();

/* A pixel face at a whole multiple of its size: every pixel an n x n square,
 * which is what a pixel face is drawn to be. The scaled font's dsc is the
 * original; its glyphs are the original's, n times larger. */
struct Pixel {
    lv_font_t* slot;
    const lv_font_t* bitmap;
};
Pixel s_pixel[] = {{&cp_font_pixel_8, &cp_px_font_pixel_8}, {&cp_font_body_8, &cp_px_font_body_8}};
int s_pixel_n = 1;

bool pixel_glyph_dsc(const lv_font_t* font, lv_font_glyph_dsc_t* g, uint32_t letter, uint32_t next)
{
    const lv_font_t* base = (const lv_font_t*)font->dsc;
    if (!base->get_glyph_dsc(base, g, letter, next)) return false;
    const int n = s_pixel_n;
    g->adv_w = (uint16_t)(g->adv_w * n);
    g->box_w = (uint16_t)(g->box_w * n);
    g->box_h = (uint16_t)(g->box_h * n);
    g->ofs_x = (int16_t)(g->ofs_x * n);
    g->ofs_y = (int16_t)(g->ofs_y * n);
    return true;
}

const void* pixel_glyph_bitmap(lv_font_glyph_dsc_t* g, lv_draw_buf_t* out)
{
    const lv_font_t* base = (const lv_font_t*)g->resolved_font->dsc;
    const int n = s_pixel_n;
    if (g->req_raw_bitmap || n < 1) return nullptr;
    lv_font_glyph_dsc_t g0 = *g;
    g0.resolved_font = base;
    g0.box_w = (uint16_t)(g->box_w / n);
    g0.box_h = (uint16_t)(g->box_h / n);
    g0.ofs_x = (int16_t)(g->ofs_x / n);
    g0.ofs_y = (int16_t)(g->ofs_y / n);
    g0.adv_w = (uint16_t)(g->adv_w / n);
    if (g0.box_w == 0 || g0.box_h == 0) return nullptr;
    lv_draw_buf_t* tmp = lv_draw_buf_create(g0.box_w, g0.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    if (!tmp) return nullptr;
    const void* r = base->get_glyph_bitmap(&g0, tmp);
    if (r) {
        const uint32_t sin = tmp->header.stride;
        const uint32_t sout = lv_draw_buf_width_to_stride(g->box_w, LV_COLOR_FORMAT_A8);
        const uint8_t* src = tmp->data;
        uint8_t* dst = out->data;
        for (uint32_t y = 0; y < g->box_h; y++) {
            const uint8_t* row = src + (y / n) * sin;
            for (uint32_t x = 0; x < g->box_w; x++) dst[y * sout + x] = row[x / n];
        }
    }
    lv_draw_buf_destroy(tmp);
    return r ? out : nullptr;
}

void pixel_apply(float scale)
{
    s_pixel_n = scale < 1.5f ? 1 : (int)(scale + 0.5f);
    for (Pixel& p : s_pixel) {
        *p.slot = *p.bitmap;
        if (s_pixel_n == 1) continue;
        p.slot->dsc = p.bitmap;
        p.slot->get_glyph_dsc = pixel_glyph_dsc;
        p.slot->get_glyph_bitmap = pixel_glyph_bitmap;
        p.slot->release_glyph = nullptr;
        p.slot->line_height = p.bitmap->line_height * s_pixel_n;
        p.slot->base_line = p.bitmap->base_line * s_pixel_n;
        p.slot->underline_position = (int8_t)(p.bitmap->underline_position * s_pixel_n);
        p.slot->underline_thickness = (int8_t)(p.bitmap->underline_thickness * s_pixel_n);
    }
}

/* The icons are the fallback face's (FontAwesome, in the private use area).
 * tiny_ttf logs an error for every look-up of a glyph a face does not have,
 * so the text face is not asked for them. */
bool (*s_ttf_glyph_dsc)(const lv_font_t*, lv_font_glyph_dsc_t*, uint32_t, uint32_t) = nullptr;

bool text_glyph_dsc(const lv_font_t* font, lv_font_glyph_dsc_t* g, uint32_t letter, uint32_t next)
{
    if (letter >= 0xE000 && letter <= 0xF8FF) return false;
    return s_ttf_glyph_dsc(font, g, letter, next);
}

}  // namespace

void pc_hires_fonts_apply(float scale)
{
    (void)s_bitmaps_in_place;
    pixel_apply(scale);
    for (Face& f : s_faces) {
        if (scale == 1.0f) {
            *f.slot = *f.bitmap;
            continue;
        }
        const int px = (int)((float)f.size * scale + 0.5f);
        if (!f.text) {
            f.text = lv_tiny_ttf_create_data(cp_ttf_montserrat, cp_ttf_montserrat_len, px);
            f.symbols = lv_tiny_ttf_create_data(cp_ttf_symbols, cp_ttf_symbols_len, px);
        } else {
            lv_tiny_ttf_set_size(f.text, px);
            lv_tiny_ttf_set_size(f.symbols, px);
        }
        if (!f.text) {  // no TTF: the bitmap, small but readable
            *f.slot = *f.bitmap;
            continue;
        }
        if (f.text->get_glyph_dsc != text_glyph_dsc) {
            s_ttf_glyph_dsc = f.text->get_glyph_dsc;
            f.text->get_glyph_dsc = text_glyph_dsc;
        }
        f.text->fallback = f.symbols;
        *f.slot = *f.text;
    }
}
