/**
 * @file VerbsUi.cpp
 * @brief The control port's commands about the window, the screen and the
 *        controls: pictures, clicks, pads, encoder, power button, keys.
 */

#include "Verbs.hpp"

#include "RemoteCursor.hpp"
#include "ScreenshotFile.hpp"
#include "crosspad_app.hpp"
#include "hal/hal.h"
#include "runtime/RuntimeApps.hpp"
#include "pc_stubs/GuiThread.hpp"
#include "pc_stubs/PcExePath.hpp"
#include "stm32_emu/Stm32EmuWindow.hpp"
#include "twin/Control.hpp"
#include "twin/Follow.hpp"
#include "twin/Lockstep.hpp"
#include "twin/SimBoard.hpp"

#include "crosspad-gui/components/app_orchestrator.h"
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/components/status_bar.h"
#include "crosspad-gui/components/touch_gesture.h"
#include "crosspad-gui/components/transport_bar.h"
#include "crosspad-gui/components/ui_probe.h"
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "crosspad-gui/twin/twin_mirror.h"
#include "crosspad/control/PadInput.hpp"
#include "crosspad/pad/PadManager.hpp"

#include "lvgl/src/core/lv_obj_class_private.h"
#include "lvgl/src/drivers/sdl/lv_sdl_window.h"
#include <SDL.h>

// stb_image_write for PNG encoding (single-header, public domain)
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using remote::Args;
using remote::Refused;
using remote::Reply;
using remote::s_disp;

/* ── The panel on the display, the display in the window ──────────────── */

/* Where the panel is on the display, in LVGL units: inside the device body,
 * or with --lcd / --fullscreen the whole display (480x270 in a 16:9
 * fullscreen). */
static int panel_x() { return crosspad_app_lcd_only() ? 0 : Stm32EmuWindow::LCD_X; }
static int panel_y() { return crosspad_app_lcd_only() ? 0 : Stm32EmuWindow::LCD_Y; }
static int panel_w() {
    return crosspad_app_lcd_only() ? (int)lv_display_get_horizontal_resolution(s_disp)
                                   : Stm32EmuWindow::LCD_W;
}
static int panel_h() {
    return crosspad_app_lcd_only() ? (int)lv_display_get_vertical_resolution(s_disp)
                                   : Stm32EmuWindow::LCD_H;
}

/* A display point as an SDL window point, the way a pushed mouse event must
 * carry it: times the zoom, or through the renderer's logical size when the
 * fullscreen letterboxes the display (its event watch maps it back). */
static bool logical_scaled(SDL_Renderer** ren) {
    *ren = (SDL_Renderer*)lv_sdl_window_get_renderer(s_disp);
    int lw = 0, lh = 0;
    if (*ren) SDL_RenderGetLogicalSize(*ren, &lw, &lh);
    return lw > 0;
}
static void display_to_window(int lx, int ly, int& wx, int& wy) {
    SDL_Renderer* ren;
    if (logical_scaled(&ren)) {
        SDL_RenderLogicalToWindow(ren, (float)lx, (float)ly, &wx, &wy);
        return;
    }
    const float zoom = lv_sdl_window_get_zoom(s_disp);
    wx = (int)(lx * zoom);
    wy = (int)(ly * zoom);
}
static void window_to_display(int wx, int wy, int& lx, int& ly) {
    SDL_Renderer* ren;
    if (logical_scaled(&ren)) {
        float fx, fy;
        SDL_RenderWindowToLogical(ren, wx, wy, &fx, &fy);
        lx = (int)fx;
        ly = (int)fy;
        return;
    }
    const float zoom = lv_sdl_window_get_zoom(s_disp);
    lx = (int)(wx / zoom);
    ly = (int)(wy / zoom);
}

/* The picture comes from LVGL's own framebuffer, not from the SDL renderer.
 * The simulator draws into a texture and presents it; what
 * SDL_RenderReadPixels returns after SDL_RenderPresent is the back buffer,
 * which is undefined once it has been swapped -- all black now and then, and
 * the crop made it likelier. LVGL's DIRECT-mode buffer always holds the whole
 * latest frame. The capture is in window pixels (the layout times the SDL
 * zoom), so the framebuffer is sampled nearest-neighbour at that scale. */
static bool read_framebuffer(float zoom, const SDL_Rect* rect, int w, int h, uint8_t* bgra) {
    if (zoom <= 0.f) return false;
    lv_refr_now(s_disp);
    const lv_draw_buf_t* buf = lv_display_get_buf_active(s_disp);
    const lv_color_format_t cf = lv_display_get_color_format(s_disp);
    if (!buf || !buf->data) return false;
    const int32_t hres = lv_display_get_horizontal_resolution(s_disp);
    const int32_t vres = lv_display_get_vertical_resolution(s_disp);
    if (cf != LV_COLOR_FORMAT_ARGB8888 && cf != LV_COLOR_FORMAT_XRGB8888 &&
        cf != LV_COLOR_FORMAT_RGB888 && cf != LV_COLOR_FORMAT_RGB565) return false;
    const uint32_t bpp = lv_color_format_get_size(cf);
    const uint32_t stride = lv_draw_buf_width_to_stride(hres, cf);
    if ((size_t)stride * vres > buf->data_size) return false;
    const int ox = rect ? rect->x : 0;
    const int oy = rect ? rect->y : 0;
    for (int y = 0; y < h; y++) {
        int sy = (int)((oy + y) / zoom);
        if (sy >= vres) sy = vres - 1;
        const uint8_t* row = buf->data + (size_t)sy * stride;
        for (int x = 0; x < w; x++) {
            int sx = (int)((ox + x) / zoom);
            if (sx >= hres) sx = hres - 1;
            const uint8_t* px = row + (size_t)sx * bpp;
            uint8_t* o = bgra + ((size_t)y * w + x) * 4;
            if (cf == LV_COLOR_FORMAT_RGB565) {
                const uint16_t v = (uint16_t)(px[0] | (px[1] << 8));
                o[2] = (uint8_t)(((v >> 11) & 0x1f) * 255 / 31);
                o[1] = (uint8_t)(((v >> 5) & 0x3f) * 255 / 63);
                o[0] = (uint8_t)((v & 0x1f) * 255 / 31);
            } else {
                o[0] = px[0]; o[1] = px[1]; o[2] = px[2];
            }
            o[3] = 255;
        }
    }
    return true;
}

/// Where the panel is in the coordinates of a reply that has @p scale of them
/// to a display pixel: a place there is lcd_origin + scale * the panel's.
static void set_panel(Reply& r, float scale, bool panelIsAll = false) {
    r["lcd_origin"][0] = panelIsAll ? 0 : (int)(panel_x() * scale);
    r["lcd_origin"][1] = panelIsAll ? 0 : (int)(panel_y() * scale);
    r["lcd_size"][0]   = (int)(panel_w() * scale);
    r["lcd_size"][1]   = (int)(panel_h() * scale);
    r["scale"]         = scale;
}

/// A point of the request: "space" lcd is what pictures of the panel, enc_group
/// and the UI code use, window the raw SDL window.
struct Point {
    int wx, wy;   ///< the window's
    int lx, ly;   ///< the display's
};
static Point point_of(int x, int y, const std::string& space) {
    Point p{x, y, x + panel_x(), y + panel_y()};
    if (space == "window") window_to_display(x, y, p.lx, p.ly);
    display_to_window(p.lx, p.ly, p.wx, p.wy);
    return p;
}
static std::string space_of(const Args& a, const char* dflt) {
    const std::string space = a.text("space", dflt);
    if (space != "lcd" && space != "window") throw Refused("space must be lcd or window");
    return space;
}

/* ── Pictures ─────────────────────────────────────────────────────────── */

static const char b64_table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static std::string base64_encode(const uint8_t* data, size_t len) {
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t n = (uint32_t)data[i] << 16;
        if (i + 1 < len) n |= (uint32_t)data[i + 1] << 8;
        if (i + 2 < len) n |= (uint32_t)data[i + 2];
        out.push_back(b64_table[(n >> 18) & 0x3F]);
        out.push_back(b64_table[(n >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? b64_table[(n >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? b64_table[n & 0x3F] : '=');
    }
    return out;
}

static void stbi_write_cb(void* context, void* data, int size) {
    auto* out = static_cast<std::vector<uint8_t>*>(context);
    auto* bytes = static_cast<const uint8_t*>(data);
    out->insert(out->end(), bytes, bytes + size);
}

/// Convert BGRA pixels (SDL_PIXELFORMAT_ARGB8888 on little-endian) to PNG.
static std::vector<uint8_t> pixels_to_png(const uint8_t* bgra, int w, int h) {
    // Convert BGRA → RGB for stb_image_write (which expects RGB)
    std::vector<uint8_t> rgb(w * h * 3);
    for (int i = 0; i < w * h; i++) {
        rgb[i * 3 + 0] = bgra[i * 4 + 2]; // R
        rgb[i * 3 + 1] = bgra[i * 4 + 1]; // G
        rgb[i * 3 + 2] = bgra[i * 4 + 0]; // B
    }

    std::vector<uint8_t> png;
    png.reserve(w * h); // rough estimate
    stbi_write_png_to_func(stbi_write_cb, &png, w, h, 3, rgb.data(), w * 3);
    return png;
}

/// Megabytes, so past the JSON document, behind what is in it.
static void append_data(Reply& r, const std::string& base64) {
    serializeJson(r.json, r.raw);
    r.raw.back() = ',';
    r.raw += "\"data\":\"" + base64 + "\"}";
}

/* PNG of the window, or of the panel: {file?, region: "lcd"?, cursor?}. The
 * picture is in window pixels, the layout in LVGL units, and they differ by
 * the SDL zoom (HiDPI): the reply says where the panel is in the picture, so
 * that a pixel seen there converts to an LCD coordinate. With --lcd and
 * --fullscreen the display is the panel, at its own resolution. */
static void screenshot(const Args& a, Reply& r) {
    const bool panelOnly = crosspad_app_lcd_only();
    const bool lcd = a.text("region") == "lcd";
    const float zoom = panelOnly ? 1.f : lv_sdl_window_get_zoom(s_disp);
    const SDL_Rect panel = {(int)(panel_x() * zoom), (int)(panel_y() * zoom), (int)(panel_w() * zoom),
                            (int)(panel_h() * zoom)};
    SDL_Rect rect = panel;
    if (!lcd && !panelOnly) {
        rect.x = rect.y = 0;
        SDL_GetWindowSize(sdl_hal_window(s_disp), &rect.w, &rect.h);
    }

    /* The pointer the control port's own clicks draw is for whoever watches:
     * out of the picture unless asked for, so that pictures compare. */
    const bool hidden = !a.flag("cursor") && remote::cursor_hide();
    std::vector<uint8_t> pixels((size_t)rect.w * rect.h * 4);   // BGRA
    bool ok = read_framebuffer(zoom, &rect, rect.w, rect.h, pixels.data());
    if (!ok && !panelOnly) {   // a format it does not read: from the window
        ok = SDL_RenderReadPixels((SDL_Renderer*)lv_sdl_window_get_renderer(s_disp), &rect, SDL_PIXELFORMAT_ARGB8888,
                                  pixels.data(), rect.w * 4) == 0;
    }
    if (hidden) {
        remote::cursor_unhide();
        lv_refr_now(s_disp);   // back on the window at once
    }
    if (!ok) throw Refused("display buffer not readable");

    // The bytes themselves (BGRA) of x, y, w, h of the picture: for a test that
    // compares two of them and has no PNG decoder.
    if (a.text("format") == "raw") {
        const int x0 = std::clamp(a.num("x"), 0, rect.w), y0 = std::clamp(a.num("y"), 0, rect.h);
        const int cw = std::clamp(a.num("w", rect.w), 0, rect.w - x0);
        const int ch = std::clamp(a.num("h", rect.h), 0, rect.h - y0);
        std::vector<uint8_t> cut;
        cut.reserve((size_t)cw * ch * 4);
        for (int y = y0; y < y0 + ch; ++y) {
            const uint8_t* row = &pixels[((size_t)y * rect.w + x0) * 4];
            cut.insert(cut.end(), row, row + (size_t)cw * 4);
        }
        r["width"]  = cw;
        r["height"] = ch;
        r["format"] = "raw";
        return append_data(r, base64_encode(cut.data(), cut.size()));
    }
    const std::vector<uint8_t> png = pixels_to_png(pixels.data(), rect.w, rect.h);

    r["width"]  = rect.w;
    r["height"] = rect.h;
    r["format"] = "png";
    const std::string file = a.text("file");
    if (!file.empty()) {
        // Only for crosspad-mcp up to 12, which asks for exactly this place; goes once 13 is released.
        if (!remote::screenshotFileAllowed(file, pc_exe_path()))
            throw Refused("no file is written there: take the picture from the reply's data (ask without \"file\")");
        FILE* f = fopen(file.c_str(), "wb");
        if (!f) throw Refused("cannot write file: " + file);
        fwrite(png.data(), 1, png.size(), f);
        fclose(f);
        r["file"] = file;
        r["size"] = png.size();
    } else {
        r["encoding"] = "base64";
    }
    set_panel(r, zoom, lcd);
    if (!file.empty()) return;
    append_data(r, base64_encode(png.data(), png.size()));
}

/* A picture of one moment, for comparing a CrossPad with its view: drawn once
 * the CrossPad's lv_tick is `tick`, in a view (src/twin/) exactly then. The
 * reply comes at once; `shot` has the picture when it is taken, with the tick
 * it was drawn at and the time of this computer. */
static struct { bool on = false; uint32_t tick = 0; std::string taken; } s_shot;
static uint32_t shot_tick() { return twin::locked() ? twin::boardTick() : lv_tick_get(); }

static void shot_at(const Args& a, Reply& r) {
    s_shot = {true, (uint32_t)a.num("tick"), {}};
    if (twin::locked()) twin::holdAt(s_shot.tick);
    r["now"] = shot_tick();
}

static void shot(const Args&, Reply& r) {
    r["ready"] = !s_shot.taken.empty();
    r.raw = s_shot.taken;
}

void remote::pollShot() {
    if (!s_shot.on) return;
    const int32_t wait = (int32_t)(s_shot.tick - shot_tick());
    if (twin::locked() ? !twin::held() : wait > 8) return pc_gui::wake();   // no pass may be missed
    /* What is due by then comes first: on the CrossPad before the moment, so
     * that a state it changes is on its way to the view in time. */
    lv_timer_handler();
    while (!twin::locked() && (int32_t)(s_shot.tick - lv_tick_get()) > 0) std::this_thread::yield();
    s_shot.on = false;
    const uint32_t tick = shot_tick();
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(s_disp);
    const auto at = std::chrono::steady_clock::now().time_since_epoch();
    JsonDocument none, doc;
    Reply r{doc.to<JsonObject>(), {}};
    r["ok"]    = true;
    r["ready"] = true;
    r["tick"]  = tick;
    r["us"]    = (long long)std::chrono::duration_cast<std::chrono::microseconds>(at).count();
    try {
        screenshot(Args(none.to<JsonObject>()), r);
        s_shot.taken = std::move(r.raw);
    } catch (const Refused& why) {
        printf("[Remote] shot_at: %s\n", why.what());
    }
    twin::resume();
}

/// The view of a CrossPad (src/twin/) and the lockstep it runs in.
static void twin_status(const Args&, Reply& r) {
    r["tick"]  = shot_tick();
    r["stats"] = serialized(twin::stats());
    r["state"] = twin::state();
    serializeJson(r.json, r.raw);
    r.raw.back() = ',';
    r.raw += twin_view::status() + "}";
}

/// The played CrossPad's question for a hand alone: raised with "up", then how it was answered.
static void twin_ask(const Args& a, Reply& r) {
    if (a.num("up")) sim_board::ask();
    r["asked"] = sim_board::asked();
}

/* ── Mouse ────────────────────────────────────────────────────────────── */

/// Move the control port's mouse, or its left button, as a real one's event.
static void push_mouse(Uint32 type, const Point& p) {
    SDL_Event ev = {};
    ev.type = type;
    const Uint32 window = SDL_GetWindowID(sdl_hal_window(s_disp));
    if (type == SDL_MOUSEMOTION) {
        ev.motion.windowID = window;
        ev.motion.which = CROSSPAD_REMOTE_MOUSE_ID;
        ev.motion.x = p.wx;
        ev.motion.y = p.wy;
    } else {
        ev.button.windowID = window;
        ev.button.which = CROSSPAD_REMOTE_MOUSE_ID;
        ev.button.button = SDL_BUTTON_LEFT;
        ev.button.state = type == SDL_MOUSEBUTTONDOWN ? SDL_PRESSED : SDL_RELEASED;
        ev.button.x = p.wx;
        ev.button.y = p.wy;
        ev.button.clicks = 1;
    }
    SDL_PushEvent(&ev);
    if (type == SDL_MOUSEBUTTONDOWN) remote::cursor_press(p.lx, p.ly);
    else if (type == SDL_MOUSEBUTTONUP) remote::cursor_release();
    else remote::cursor_move(p.lx, p.ly);
}

/// Let go at @p p after @p ms. The button is held so that LVGL sees it: a down
/// and an up pushed back to back are never a press.
static void release_after(const Point& p, int ms) {
    if (ms <= 0) return push_mouse(SDL_MOUSEBUTTONUP, p);
    lv_timer_t* t = lv_timer_create([](lv_timer_t* timer) {
        auto* at = static_cast<Point*>(lv_timer_get_user_data(timer));
        push_mouse(SDL_MOUSEBUTTONUP, *at);
        delete at;
    }, (uint32_t)ms, new Point(p));
    lv_timer_set_repeat_count(t, 1);
}

static void set_box(JsonObject to, const lv_obj_t* obj, int ox = 0, int oy = 0) {
    lv_area_t a = {0, 0, -1, -1};
    if (obj) lv_obj_get_coords(obj, &a);
    to["x"] = a.x1 - ox;
    to["y"] = a.y1 - oy;
    to["w"] = lv_area_get_width(&a);
    to["h"] = lv_area_get_height(&a);
}

static void click(const Args& a, Reply& r) {
    const int x = a.num("x", -1), y = a.num("y", -1);
    if (x < 0 || y < 0) throw Refused("missing x/y");
    const std::string space = space_of(a, "window");
    const int holdMs = std::clamp(a.num("hold_ms", 120), 0, 5000);
    const Point p = point_of(x, y, space);
    const int lcdX = p.lx - panel_x(), lcdY = p.ly - panel_y();

    r["x"] = x;
    r["y"] = y;
    r["space"] = space;
    r["window"]["x"] = p.wx;
    r["window"]["y"] = p.wy;
    r["lcd"]["x"] = lcdX;
    r["lcd"]["y"] = lcdY;
    r["in_lcd"] = lcdX >= 0 && lcdX < panel_w() && lcdY >= 0 && lcdY < panel_h();
    r["hold_ms"] = holdMs;
    // What LVGL will deliver the press to, by the search the indev does: a
    // click on empty background can be told from one on a widget.
    lv_point_t at = {p.lx, p.ly};
    r["hit"] = nullptr;
    if (lv_obj_t* hit = lv_indev_search_obj(lv_screen_active(), &at)) {
        const lv_obj_class_t* cls = lv_obj_get_class(hit);
        const JsonObject to = r["hit"].to<JsonObject>();
        to["class"] = cls && cls->name ? cls->name : "?";
        set_box(to, hit, panel_x(), panel_y());
    }

    push_mouse(SDL_MOUSEMOTION, p);
    push_mouse(SDL_MOUSEBUTTONDOWN, p);
    release_after(p, holdMs);
}

/* A drag, the board's finger: press at (x1,y1), move to (x2,y2) in `steps`
 * even steps over `ms`, rest there `rest_ms`, release. LVGL's scrolling, its
 * momentum and the swipe recogniser see an ordinary drag; a rest longer than
 * LVGL's momentum window lets go without a flick. The reply comes at once. */
static void drag(const Args& a, Reply& r) {
    struct Job { int x1, y1, x2, y2, steps, restMs, step; std::string space; };
    Job job{a.num("x1", -1), a.num("y1", -1), a.num("x2", -1), a.num("y2", -1), 0, 0, 0, {}};
    if (job.x1 < 0 || job.y1 < 0 || job.x2 < 0 || job.y2 < 0) throw Refused("missing x1/y1/x2/y2");
    job.space = space_of(a, "lcd");
    const int ms = std::clamp(a.num("ms", 200), 10, 5000);
    const int asked = a.num("steps");
    job.steps  = std::clamp(asked > 0 ? asked : ms / 15, 1, 200);   // the board's panel reports every ~13 ms
    job.restMs = std::clamp(a.num("rest_ms"), 0, 5000);

    const Point from = point_of(job.x1, job.y1, job.space);
    push_mouse(SDL_MOUSEMOTION, from);
    push_mouse(SDL_MOUSEBUTTONDOWN, from);
    lv_timer_create([](lv_timer_t* t) {
        auto* j = static_cast<Job*>(lv_timer_get_user_data(t));
        j->step++;
        const Point p = point_of(j->x1 + (j->x2 - j->x1) * j->step / j->steps,
                                 j->y1 + (j->y2 - j->y1) * j->step / j->steps, j->space);
        push_mouse(SDL_MOUSEMOTION, p);
        if (j->step < j->steps) return;
        release_after(p, j->restMs);
        lv_timer_delete(t);
        delete j;
    }, (uint32_t)std::max(1, ms / job.steps), new Job(job));

    r["space"]   = job.space;
    r["ms"]      = ms;
    r["steps"]   = job.steps;
    r["rest_ms"] = job.restMs;
}

/* ── What is on the screen ────────────────────────────────────────────── */

static lv_group_t* encoder_group() {
    lv_indev_t* nav = crosspad_gui::getGuiPlatform().getNavigationEncoder();
    return nav ? lv_indev_get_group(nav) : nullptr;
}

static const char* first_label_in(lv_obj_t* scope, int depth) {
    if (!scope) return nullptr;
    if (lv_obj_check_type(scope, &lv_label_class)) return lv_label_get_text(scope);
    if (depth == 0) return nullptr;
    const uint32_t cnt = lv_obj_get_child_count(scope);
    for (uint32_t i = 0; i < cnt; ++i) {
        if (const char* t = first_label_in(lv_obj_get_child(scope, i), depth - 1)) return t;
    }
    return nullptr;
}

/* The board's ENC_GROUP (hil_control.cpp): every widget the encoder reaches
 * on this screen, where it is, and the first caption on or above it. */
static void enc_group(const Args&, Reply& r) {
    lv_group_t* g = encoder_group();
    const uint32_t n = g ? lv_group_get_obj_count(g) : 0;
    set_panel(r, 1.0f);
    r["count"]   = n;
    r["focus"]   = -1;
    r["editing"] = g && lv_group_get_editing(g);
    r["pending"] = sdl_encoder_pending();   // turns and presses not read yet
    const JsonArray items = r["items"].to<JsonArray>();
    for (uint32_t i = 0; i < n; ++i) {
        lv_obj_t* o = lv_group_get_obj_by_index(g, i);
        if (o == lv_group_get_focused(g)) r["focus"] = i;
        // What LVGL's walk passes over: disabled, or something above it hidden.
        bool skipped = lv_obj_has_state(o, LV_STATE_DISABLED);
        for (lv_obj_t* p = o; p && !skipped; p = lv_obj_get_parent(p)) skipped = lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN);
        const char* label = first_label_in(o, 3);
        if (!label && o) label = first_label_in(lv_obj_get_parent(o), 1);
        const JsonObject item = items.add<JsonObject>();
        item["i"] = i;
        set_box(item, o);
        item["skipped"] = skipped;
#if __has_include("crosspad-gui/components/nav_group.h")   // a board's checkout may be older
        item["bar"] = crosspad_gui::transportbar_owns(o);
#endif
        item["label"] = std::string(label ? label : "");
    }
}

static std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

static void find_labels(lv_obj_t* obj, const std::string& want, JsonArray out) {
    if (!obj || lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const std::string text = lv_label_get_text(obj);
        if (!want.empty() && lower(text).find(want) != std::string::npos) {
            lv_obj_t* hit = obj;
            while (hit && !lv_obj_has_flag(hit, LV_OBJ_FLAG_CLICKABLE)) hit = lv_obj_get_parent(hit);
            const JsonObject item = out.add<JsonObject>();
            item["text"] = text;
            set_box(item, hit ? hit : obj);
            item["clickable"] = hit != nullptr;
        }
    }
    const uint32_t cnt = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < cnt; ++i) find_labels(lv_obj_get_child(obj, i), want, out);
}

/* Every label that holds "text", the case ignored, on the screen and the
 * layers above it, with the box of the nearest clickable widget around it: a
 * script taps a button by its name, encoder group or not. */
static void ui_find(const Args& a, Reply& r) {
    r["count"] = 0;
    const JsonArray items = r["items"].to<JsonArray>();
    for (lv_obj_t* root : {lv_screen_active(), lv_layer_top(), lv_layer_sys()})
        find_labels(root, lower(a.text("text")), items);
    r["count"] = items.size();
}

/* The board's UI_TREE: every visible widget, with what a finger and what the
 * encoder can do with it (crosspad-gui ui_probe.h). scripts/encoder_walk.py
 * lives on it. */
static void ui_tree(const Args&, Reply& r) {
    static std::vector<crosspad_gui::UiNode> nodes(4096);
    lv_obj_update_layout(lv_screen_active());
    lv_obj_update_layout(lv_layer_top());
    const uint16_t n = crosspad_gui::ui_tree_probe(nodes.data(), (uint16_t)nodes.size());
    auto* app = crosspad_gui::AppOrchestrator::getInstance().getForegroundApp();
    std::string tree;
    crosspad_gui::ui_tree_json(nodes.data(), n, app ? app->getName() : "-", tree);
    set_panel(r, 1.0f);
    serializeJson(r.json, r.raw);
    r.raw.back() = ',';
    r.raw += tree.substr(1);
}

/* The top row: which of the two bars is the page the encoder works on, where
 * the row rests, the drawer, the encoder's focus and the last swipe -- what a
 * drag test checks instead of reading pixels. */
static void top_bar(const Args&, Reply& r) {
    lv_group_t* g = encoder_group();
    lv_obj_t* focused = g ? lv_group_get_focused(g) : nullptr;
    lv_area_t at = {};
    if (focused) lv_obj_get_coords(focused, &at);
    r["focus_at"][0]     = at.x1 - panel_x();
    r["focus_at"][1]     = at.y1 - panel_y();
    r["transport_shown"] = crosspad_gui::transportbar_shown();
    r["row_scroll"]      = crosspad_gui::transportbar_row_scroll();
    r["drawer_open"]     = crosspad_gui::statusbar_drawer_is_open();
    r["focus"]           = !focused ? "none"
                         : focused == crosspad_gui::statusbar_get_arrow() ? "arrow"
                         : crosspad_gui::transportbar_has_focus() ? "transport" : "screen";
    r["swipe_last"]      = crosspad_gui::swipeDirName(crosspad_gui::touch_gesture_last());
    r["swipe_count"]     = crosspad_gui::touch_gesture_count();
}

/* ── Apps ─────────────────────────────────────────────────────────────── */

/// The board's APP_LIST: the registered apps and the one that runs.
static void app_list(const Args&, Reply& r) {
    auto& orch = crosspad_gui::AppOrchestrator::getInstance();
    const JsonArray apps = r["apps"].to<JsonArray>();
    for (const auto& app : orch.getApps())
        if (app) apps.add(std::string(app->getName() ? app->getName() : ""));
    auto* running = orch.getRunningApp();
    r["running"] = std::string(running && running->getName() ? running->getName() : "-");
}

/// The board's APP_START: an app by its launcher name, the case ignored, as a
/// tap on its tile (the kit-selector gate included).
static void app_start(const Args& a, Reply& r) {
    const std::string name = a.text("name");
    if (name.empty()) throw Refused("missing name");
    if (!crosspad_app_start(name.c_str())) throw Refused("unknown app");
    r["name"] = name;
}

/* ── Controls ─────────────────────────────────────────────────────────── */

/* The power button: crosspad-gui resolves both gestures, so these are the code
 * the hardware button reaches (the board's PWR_GESTURE CLICK|HOLD). */
static void power_click(const Args&, Reply& r) {
    r["gesture"] = "click";
    if (twin_view::active()) return twin_control::power(false);
    twin_mirror_power(false);
    r["context"] = crosspad_gui::backResultName(crosspad_gui::powerBack());
}

static void power_hold(const Args&, Reply& r) {
    r["gesture"]     = "hold";
    if (twin_view::active()) return twin_control::power(true);
    twin_mirror_power(true);
    r["toggled"]     = crosspad_gui::powerToggleQuickSettings();
    r["drawer_open"] = crosspad_gui::statusbar_drawer_is_open();
}

/// The halves, for a test of the real 0.5 s.
static void power_press(const Args&, Reply& r) {
    r["gesture"] = "press";
    if (twin_view::active()) return twin_control::powerButton(true);
    crosspad_gui::powerButtonPress();
}
static void power_release(const Args&, Reply& r) {
    r["gesture"] = "release";
    if (twin_view::active()) return twin_control::powerButton(false);
    crosspad_gui::powerButtonRelease();
}

using crosspad::control::PadInput;
static void pad_input(PadInput what, int pad, int value) {
    if (twin_view::active()) return twin_control::pad(what, (uint8_t)pad, (uint8_t)value);
    crosspad::control::applyPadInput(crosspad::getPadManager(), what, (uint8_t)pad, (uint8_t)value);
}

// The pads' verbs run beside the LVGL thread, as a note from MIDI does.
static void pad_press(const Args& a, Reply& r) {
    r["pad"]      = a.pad();
    r["velocity"] = a.num("velocity", 127);
    pad_input(PadInput::Press, a.pad(), a.num("velocity", 127));
}

static void pad_release(const Args& a, Reply& r) {
    r["pad"] = a.pad();
    pad_input(PadInput::Release, a.pad(), 0);
}

/// The board's PAD_PRESSURE: as the STM streams it, to the active pad logic.
static void pad_pressure(const Args& a, Reply& r) {
    r["pad"]      = a.pad();
    r["pressure"] = a.need("pressure", 0, 255);
    pad_input(PadInput::Pressure, a.pad(), a.num("pressure"));
}

/// The board's PAD_PAN: where on a held pad the press sits, the STM's 7-bit
/// value (0 left .. 64 centred .. 127 right). "pan" is what onPadPan() got.
static void pad_pan(const Args& a, Reply& r) {
    const int value = a.need("value", 0, 127);
    r["pad"]   = a.pad();
    r["value"] = value;
    r["pan"]   = crosspad::IPadLogicHandler::panFromWire((uint8_t)value);
    pad_input(PadInput::Pan, a.pad(), value);
}

static void encoder_rotate(const Args& a, Reply& r) {
    SDL_Event ev = {};
    ev.type = SDL_MOUSEWHEEL;
    ev.wheel.windowID = SDL_GetWindowID(sdl_hal_window(s_disp));
    ev.wheel.y = a.num("delta");
    ev.wheel.which = CROSSPAD_REMOTE_MOUSE_ID;   // exact: not sped up
    SDL_PushEvent(&ev);
    r["delta"] = a.num("delta");
}

static void push_encoder(bool down) {
    SDL_Event ev = {};
    ev.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.windowID = SDL_GetWindowID(sdl_hal_window(s_disp));
    ev.button.button = SDL_BUTTON_MIDDLE;
    ev.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    SDL_PushEvent(&ev);
}

/// An SDL key, down and up.
static void key(const Args& a, Reply& r) {
    const int code = a.num("keycode");
    if (code == 0) throw Refused("missing keycode");
    SDL_Event ev = {};
    ev.key.windowID = SDL_GetWindowID(sdl_hal_window(s_disp));
    ev.key.keysym.sym = (SDL_Keycode)code;
    for (const bool down : {true, false}) {
        ev.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        ev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
        SDL_PushEvent(&ev);
    }
    r["keycode"] = code;
}

/* The board's LVGL_INV: every area marked to be drawn again since the last
 * call (the first 256 of them; the first call starts it). A screen at rest has none. */
static void lvgl_inv(const Args&, Reply& r) {
    static std::vector<lv_area_t> areas;
    static size_t count = 0;
    static bool   on = false;
    if (!on) {
        on = true;
        lv_display_add_event_cb(s_disp, [](lv_event_t* e) {
            if (count++ < 256) areas.push_back(*static_cast<const lv_area_t*>(lv_event_get_param(e)));
        }, LV_EVENT_INVALIDATE_AREA, nullptr);
    }
    r["count"] = count;
    JsonArray list = r["areas"].to<JsonArray>();
    for (const lv_area_t& a : areas) {
        JsonArray one = list.add<JsonArray>();
        for (int32_t v : {a.x1, a.y1, a.x2, a.y2}) one.add(v);
    }
    areas.clear();
    count = 0;
}

remote::Verbs remote::uiVerbs() {
    static const Verb kVerbs[] = {
        {"screenshot", screenshot},
        {"shot_at", shot_at},
        {"shot", shot},
        {"twin_ask", twin_ask},
        {"twin", twin_status},
        {"click", click},
        {"drag", drag},
        {"top_bar", top_bar},
        {"enc_group", enc_group},
        {"ui_tree", ui_tree},
        {"ui_find", ui_find},
        {"lvgl_inv", lvgl_inv},
        {"app_list", app_list},
        {"app_start", app_start},
        {"runtime_apps", [](const Args&, Reply& r) { r.raw = pc_apps::statusJson(); }},
        {"power_click", power_click},
        {"power_hold", power_hold},
        {"power_press", power_press},
        {"power_release", power_release},
        {"pad_press", pad_press, true},
        {"pad_release", pad_release, true},
        {"pad_pressure", pad_pressure, true},
        {"pad_pan", pad_pan, true},
        {"encoder_rotate", encoder_rotate},
        {"encoder_press", [](const Args&, Reply&) { push_encoder(true); }},
        {"encoder_release", [](const Args&, Reply&) { push_encoder(false); }},
        {"key", key},
    };
    return {kVerbs, sizeof(kVerbs) / sizeof(kVerbs[0])};
}
