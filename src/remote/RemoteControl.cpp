/**
 * @file RemoteControl.cpp
 * @brief TCP server for external simulator control (screenshot, input injection).
 */

#include "RemoteControl.hpp"
#include "RemoteCursor.hpp"
#include "ControlJson.hpp"
#include "JsonText.hpp"
#include "crosspad/control/PadInput.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <queue>
#include <mutex>
#include <thread>
#include <atomic>
#include <functional>
#include <memory>
#include <condition_variable>
#include <chrono>
#include <cerrno>

// SDL2 for framebuffer capture and event injection
#include <SDL2/SDL.h>

// stb_image_write for PNG encoding (single-header, public domain)
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

// LVGL SDL driver internals — window/renderer access; object class names for
// the click hit report
#include "lvgl/src/drivers/sdl/lv_sdl_window.h"
#include "hal/hal.h"
#include "lvgl/src/core/lv_obj_class_private.h"

// Where the LCD sits inside the window — one copy, shared with the layout
#include "stm32_emu/Stm32EmuWindow.hpp"
#include "twin/Follow.hpp"
#include "twin/Lockstep.hpp"
#include "crosspad_app.hpp"

// crosspad-core
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/pad/PadLedController.hpp"   // getPadLedController() — led_state
#include "crosspad/settings/CrosspadSettings.hpp"
#include "crosspad/platform/PlatformCapabilities.hpp"
#include "crosspad/app/AppRegistry.hpp"
#include "crosspad/kit/IKitManager.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/kit/KitInfo.hpp"
#include "crosspad/audio/IAudioModule.hpp"
#include "crosspad/synth/ISynthEngine.hpp"
#include "apps/citest/CITestApi.hpp"
#if __has_include("crosspad-mixer/AudioMixerEngine.hpp")
#include "crosspad-mixer/AudioMixerEngine.hpp"   // getMixerEngine() — mixer app present
#define REMOTE_HAS_MIXER 1
#endif
#if __has_include("audio/sampler/PcPitchedPort.hpp")
#include "audio/sampler/PcPitchedPort.hpp"
#include <crosspad/instrument/PitchedInstrument.hpp>
#include <crosspad/instrument/SampleBank.hpp>
#define REMOTE_HAS_PITCHED 1
#endif
#if __has_include(<crosspad-sampler/waveform/waveform_loader.hpp>)
#include <crosspad-sampler/waveform/waveform_loader.hpp>
#define REMOTE_HAS_WAVE 1
#endif
#if defined(USE_AUDIO) && __has_include("sequencer/PcSequencer.hpp")
#include "sequencer/PcSequencer.hpp"
#include <crosspad/sequencer/MetronomeNode.hpp>
#include <crosspad/sequencer/PatternSequencer.hpp>
#define REMOTE_HAS_SEQ 1
#endif
#if defined(USE_AUDIO) && __has_include("audio/sampler/PcSamplerEngine.hpp")
#include "audio/sampler/PcSamplerEngine.hpp"
#define REMOTE_HAS_SMPL 1
#endif
#include "crosspad-gui/components/power_gesture.h"
#include "crosspad-gui/twin/twin_mirror.h"
#include "crosspad-gui/components/status_bar.h"
#include "crosspad-gui/components/touch_gesture.h"
#include "crosspad-gui/components/transport_bar.h"
#include "crosspad-gui/components/ui_probe.h"
#include "crosspad-gui/platform/IGuiPlatform.h"
#include "crosspad-gui/components/app_orchestrator.h"   // AppOrchestrator — app_list
#include "crosspad_app.hpp"                              // crosspad_app_start() — app_start
#include "runtime/RuntimeApps.hpp"

// PC platform
#include "pc_stubs/pc_platform.h"
#include "crosspad-gui/platform/IGuiPlatform.h"

// Winsock for TCP server
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  pragma comment(lib, "ws2_32.lib")
   typedef SOCKET socket_t;
#  define CLOSE_SOCKET closesocket
#  define SOCKET_INVALID INVALID_SOCKET
#else
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <unistd.h>
   typedef int socket_t;
#  define CLOSE_SOCKET close
#  define SOCKET_INVALID (-1)
#endif

using namespace remote::json;

/* ── Base64 encoder ──────────────────────────────────────────────────── */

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

/* ── Simple JSON readers (the writers are in JsonText.hpp) ──────────── */

/// Extract a string value for a key from a JSON-like string (very simple parser)
static std::string json_get_string(const std::string& json, const std::string& key) {
    std::string search = "\"" + key + "\"";
    auto pos = json.find(search);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + search.size());
    if (pos == std::string::npos) return "";
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return "";
    auto end = json.find('"', pos + 1);
    if (end == std::string::npos) return "";
    return json.substr(pos + 1, end - pos - 1);
}

/// Extract an int value for a key from a JSON-like string
static int json_get_int(const std::string& json, const std::string& key, int dflt = 0) {
    std::string search = "\"" + key + "\"";
    auto pos = json.find(search);
    if (pos == std::string::npos) return dflt;
    pos = json.find(':', pos + search.size());
    if (pos == std::string::npos) return dflt;
    // Skip whitespace
    pos++;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) pos++;
    try { return std::stoi(json.substr(pos)); } catch (...) { return dflt; }
}

/* ── PNG writer (via stb_image_write) ─────────────────────────────────── */

static bool json_is_true(const std::string& json, const std::string& key) {
    size_t pos = json.find("\"" + key + "\"");
    if (pos == std::string::npos) return false;
    pos = json.find_first_not_of(" \t:", pos + key.size() + 2);
    return pos != std::string::npos && json.compare(pos, 4, "true") == 0;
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

/* ── State ───────────────────────────────────────────────────────────── */

/* 19840 unless CROSSPAD_REMOTE_PORT says otherwise: two simulators -- a test
 * run beside the one somebody is playing -- cannot share a port, and the
 * second one used to come up with no control port at all and say so only in
 * its log. */
static uint16_t remote_port() {
    const char* v = getenv("CROSSPAD_REMOTE_PORT");
    const long p = v ? strtol(v, nullptr, 10) : 0;
    return (p > 0 && p < 65536) ? (uint16_t)p : (uint16_t)19840;
}
static const uint16_t PORT = remote_port();

static lv_display_t* s_disp = nullptr;
static std::thread s_serverThread;
static std::atomic<bool> s_running{false};
static socket_t s_listenSocket = SOCKET_INVALID;

/* Commands are read on a client's thread and executed on the LVGL thread.
 * Each carries its own reply slot, signalled through its condition variable.
 * There used to be one slot for all of them: a command that outlived the
 * wait got "timeout", and the reply it produced afterwards was taken as the
 * reply to the next command -- every reply after that one was the previous
 * command's. A client that gave up leaves a request the LVGL thread skips. */
struct Request {
    std::string line;
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool abandoned = false;
    std::string response;
};

static std::mutex s_queueMutex;
static std::queue<std::shared_ptr<Request>> s_commandQueue;

static std::atomic<int> s_clients{0};

/* ── Command handlers (run on LVGL thread) ───────────────────────────── */

/* The picture comes from LVGL's own framebuffer, not from the SDL renderer.
 * The simulator draws into a texture and presents it; what
 * SDL_RenderReadPixels returns after SDL_RenderPresent is the back buffer,
 * which is undefined once it has been swapped -- all black now and then, and
 * the crop made it likelier. LVGL's DIRECT-mode buffer always holds the whole
 * latest frame. The capture is in window pixels (the layout times the SDL
 * zoom), so the framebuffer is sampled nearest-neighbour at that scale. */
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

static std::string handle_screenshot(const std::string& json = "") {
    if (!s_disp) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "no display") + "}";
    }

    SDL_Window* window = sdl_hal_window(s_disp);
    SDL_Renderer* renderer = (SDL_Renderer*)lv_sdl_window_get_renderer(s_disp);
    if (!window || !renderer) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "no SDL window/renderer") + "}";
    }

    // Check if "lcd_only" region requested
    std::string region = json_get_string(json, "region");
    bool lcdOnly = (region == "lcd");

    int w, h;
    SDL_Rect* captureRect = nullptr;
    SDL_Rect lcdRect;

    // The capture is in window pixels; the layout is in LVGL units. They differ
    // by the SDL zoom (HiDPI), so the panel rectangle is scaled, and the reply
    // says where the panel is in the returned image so a caller can convert a
    // pixel it sees into an LCD coordinate without knowing the layout.
    /* With --lcd / --fullscreen the display is the panel: the capture is the
     * display at its own resolution, whatever the window is scaled to. */
    const bool panelOnly = crosspad_app_lcd_only();
    const float zoom = panelOnly ? 1.f : lv_sdl_window_get_zoom(s_disp);
    lcdRect = { (int)(panel_x() * zoom), (int)(panel_y() * zoom),
                (int)(panel_w() * zoom), (int)(panel_h() * zoom) };

    if (lcdOnly || panelOnly) {
        captureRect = &lcdRect;
        w = lcdRect.w;
        h = lcdRect.h;
    } else {
        SDL_GetWindowSize(window, &w, &h);
    }

    const std::string geometry =
        "\"lcd_origin\":[" + std::to_string(lcdOnly ? 0 : lcdRect.x) + "," +
                            std::to_string(lcdOnly ? 0 : lcdRect.y) + "]," +
        "\"lcd_size\":[" + std::to_string(lcdRect.w) + "," + std::to_string(lcdRect.h) + "]," +
        json_float("scale", zoom);

    /* The pointer the control port's own clicks draw is for whoever watches:
     * out of the picture unless asked for, so that pictures compare. */
    const bool hideCursor = !json_is_true(json, "cursor") && remote::cursor_hide();

    // BGRA, the byte order the PNG conversion below expects.
    std::vector<uint8_t> pixels((size_t)w * h * 4);
    if (!read_framebuffer(zoom, captureRect, w, h, pixels.data())) {
        if (panelOnly) {
            if (hideCursor) remote::cursor_unhide();
            return "{" + json_bool("ok", false) + "," +
                   json_string("error", "display buffer not readable") + "}";
        }
        // The LVGL buffer is not in a format we read; fall back to the window.
        if (SDL_RenderReadPixels(renderer, captureRect, SDL_PIXELFORMAT_ARGB8888,
                                 pixels.data(), w * 4) != 0) {
            if (hideCursor) remote::cursor_unhide();
            return "{" + json_bool("ok", false) + "," +
                   json_string("error", SDL_GetError()) + "}";
        }
    }

    if (hideCursor) {
        remote::cursor_unhide();
        lv_refr_now(s_disp);   // back on the window at once
    }

    // The bytes themselves (BGRA) of x, y, w, h of the picture: for a test that
    // compares two of them and has no PNG decoder.
    if (json_get_string(json, "format") == "raw") {
        const int x0 = std::clamp(json_get_int(json, "x", 0), 0, w), y0 = std::clamp(json_get_int(json, "y", 0), 0, h);
        const int cw = std::clamp(json_get_int(json, "w", w), 0, w - x0);
        const int ch = std::clamp(json_get_int(json, "h", h), 0, h - y0);
        std::vector<uint8_t> cut;
        cut.reserve((size_t)cw * ch * 4);
        for (int y = y0; y < y0 + ch; ++y) {
            const uint8_t* row = &pixels[((size_t)y * w + x0) * 4];
            cut.insert(cut.end(), row, row + (size_t)cw * 4);
        }
        return "{" + json_bool("ok", true) + "," + json_int("width", cw) + "," + json_int("height", ch) + "," +
               json_string("format", "raw") + "," +
               json_string("data", base64_encode(cut.data(), cut.size())) + "}";
    }

    // Encode to PNG
    auto png = pixels_to_png(pixels.data(), w, h);

    // Check if caller wants to save to file
    std::string filePath = json_get_string(json, "file");
    if (!filePath.empty()) {
        FILE* f = fopen(filePath.c_str(), "wb");
        if (f) {
            fwrite(png.data(), 1, png.size(), f);
            fclose(f);
            return "{" + json_bool("ok", true) + "," +
                   json_int("width", w) + "," +
                   json_int("height", h) + "," +
                   json_string("format", "png") + "," +
                   json_string("file", filePath) + "," +
                   json_int("size", (int)png.size()) + "," +
                   geometry + "}";
        } else {
            return "{" + json_bool("ok", false) + "," +
                   json_string("error", "cannot write file: " + filePath) + "}";
        }
    }

    // Return inline base64 PNG (much smaller than BMP)
    std::string b64 = base64_encode(png.data(), png.size());

    return "{" + json_bool("ok", true) + "," +
           json_int("width", w) + "," +
           json_int("height", h) + "," +
           json_string("format", "png") + "," +
           json_string("encoding", "base64") + "," +
           geometry + "," +
           json_string("data", b64) + "}";
}

/* A picture of one moment, for comparing a CrossPad with its view: drawn once
 * the CrossPad's lv_tick is `tick`, in a view (src/twin/) exactly then. The
 * reply comes at once; the file carries the picture, <file>.json the tick it
 * was drawn at and the time of this computer. */
static struct { bool on = false; uint32_t tick = 0; std::string json, file; } s_shot;
static uint32_t shot_tick() { return twin::locked() ? twin::boardTick() : lv_tick_get(); }

static std::string handle_shot_at(const std::string& json) {
    const std::string file = json_get_string(json, "file");
    if (file.empty()) return "{" + json_bool("ok", false) + "," + json_string("error", "missing file") + "}";
    s_shot = {true, (uint32_t)json_get_int(json, "tick", 0), json, file};
    if (twin::locked()) twin::holdAt(s_shot.tick);
    return "{" + json_bool("ok", true) + "," + json_int("now", shot_tick()) + "}";
}
static void shot_poll() {
    if (!s_shot.on) return;
    const int32_t wait = (int32_t)(s_shot.tick - shot_tick());
    if (twin::locked() ? !twin::held() : wait > 8) return;
    /* What is due by then comes first: on the CrossPad before the moment, so
     * that a state it changes is on its way to the view in time. */
    lv_timer_handler();
    while (!twin::locked() && (int32_t)(s_shot.tick - lv_tick_get()) > 0) std::this_thread::yield();
    s_shot.on = false;
    const uint32_t tick = shot_tick();
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(s_disp);
    const auto at = std::chrono::steady_clock::now().time_since_epoch();
    handle_screenshot(s_shot.json);
    twin::resume();
    if (FILE* f = fopen((s_shot.file + ".json").c_str(), "wb")) {
        fprintf(f, "{\"tick\":%u,\"us\":%lld}\n", (unsigned)tick,
                (long long)std::chrono::duration_cast<std::chrono::microseconds>(at).count());
        fclose(f);
    }
}

/// Deferred half of a click: the button-up pushed once hold_ms have passed.
/// The mouse indev is polled every ~30 ms and only samples the button state,
/// so a down and an up pushed back to back are never seen as a press at all.
static void click_release_cb(lv_timer_t* t) {
    auto* ev = static_cast<SDL_Event*>(lv_timer_get_user_data(t));
    SDL_PushEvent(ev);
    remote::cursor_release();
    delete ev;
}

static std::string handle_click(const std::string& json) {
    int x = json_get_int(json, "x", -1);
    int y = json_get_int(json, "y", -1);
    if (x < 0 || y < 0) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "missing x/y") + "}";
    }

    // Which space the caller measured in. "lcd" is what screenshots of the
    // panel, ENC_GROUP labels and the UI code use; "window" is the raw SDL
    // window (the old behaviour, and the default on the wire so older
    // clients keep clicking where they always did).
    std::string space = json_get_string(json, "space");
    if (space.empty()) space = "window";
    if (space != "lcd" && space != "window") {
        return "{" + json_bool("ok", false) + "," +
               json_string("error", "space must be lcd or window") + "}";
    }

    int holdMs = json_get_int(json, "hold_ms", 120);
    if (holdMs < 0) holdMs = 0;
    if (holdMs > 5000) holdMs = 5000;

    // LVGL coordinates are the layout's; SDL event coordinates are those times
    // the window zoom, which is what the mouse driver in hal.c divides by.
    int lx, ly;
    if (space == "lcd") {
        lx = x + panel_x();
        ly = y + panel_y();
    } else {
        window_to_display(x, y, lx, ly);
    }
    int wx, wy;
    display_to_window(lx, ly, wx, wy);
    const int lcdX = lx - panel_x();
    const int lcdY = ly - panel_y();
    const bool inLcd = lcdX >= 0 && lcdX < panel_w() &&
                       lcdY >= 0 && lcdY < panel_h();

    // What LVGL will deliver the press to — the same search the indev does —
    // so a click on empty background is distinguishable from one on a widget.
    lv_point_t p = { (lv_coord_t)lx, (lv_coord_t)ly };
    lv_obj_t* hit = lv_indev_search_obj(lv_screen_active(), &p);
    std::string hitJson = "null";
    if (hit) {
        const lv_obj_class_t* cls = lv_obj_get_class(hit);
        lv_area_t a;
        lv_obj_get_coords(hit, &a);
        hitJson = "{" + json_string("class", (cls && cls->name) ? cls->name : "?") + "," +
                  json_int("x", a.x1 - panel_x()) + "," +
                  json_int("y", a.y1 - panel_y()) + "," +
                  json_int("w", lv_area_get_width(&a)) + "," +
                  json_int("h", lv_area_get_height(&a)) + "}";
    }

    SDL_Window* window = sdl_hal_window(s_disp);
    Uint32 windowId = SDL_GetWindowID(window);

    SDL_Event ev = {};
    ev.type = SDL_MOUSEMOTION;
    ev.motion.windowID = windowId;
    ev.motion.which = CROSSPAD_REMOTE_MOUSE_ID;
    ev.motion.x = wx;
    ev.motion.y = wy;
    SDL_PushEvent(&ev);

    ev = {};
    ev.type = SDL_MOUSEBUTTONDOWN;
    ev.button.windowID = windowId;
    ev.button.which = CROSSPAD_REMOTE_MOUSE_ID;
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.state = SDL_PRESSED;
    ev.button.x = wx;
    ev.button.y = wy;
    ev.button.clicks = 1;
    SDL_PushEvent(&ev);
    remote::cursor_press(lx, ly);

    auto* up = new SDL_Event{};
    up->type = SDL_MOUSEBUTTONUP;
    up->button.windowID = windowId;
    up->button.which = CROSSPAD_REMOTE_MOUSE_ID;
    up->button.button = SDL_BUTTON_LEFT;
    up->button.state = SDL_RELEASED;
    up->button.x = wx;
    up->button.y = wy;
    up->button.clicks = 1;
    if (holdMs == 0) {
        SDL_PushEvent(up);
        remote::cursor_release();
        delete up;
    } else {
        // We are on the LVGL thread (process_pending), so a timer is safe here.
        lv_timer_t* t = lv_timer_create(click_release_cb, (uint32_t)holdMs, up);
        lv_timer_set_repeat_count(t, 1);
    }

    return "{" + json_bool("ok", true) + "," +
           json_int("x", x) + "," + json_int("y", y) + "," +
           json_string("space", space) + "," +
           "\"window\":{" + json_int("x", wx) + "," + json_int("y", wy) + "}," +
           "\"lcd\":{" + json_int("x", lcdX) + "," + json_int("y", lcdY) + "}," +
           json_bool("in_lcd", inLcd) + "," +
           json_int("hold_ms", holdMs) + "," +
           "\"hit\":" + hitJson + "}";
}

/* A drag with the mouse, the board's finger: press at (x1,y1), move to
 * (x2,y2) in `steps` even steps over `ms`, rest there `rest_ms`, release.
 * The same SDL events a real mouse makes, so LVGL's scrolling, its momentum
 * and the swipe recogniser on the indev all see an ordinary drag. A rest
 * longer than LVGL's momentum window lets go without a flick. The reply comes
 * at once; the drag takes ms + rest_ms after it. */
struct DragJob {
    Uint32 windowId;
    int x1, y1, x2, y2;   // window pixels
    int steps, step = 0;
    uint32_t restMs;
};

static void drag_push(Uint32 type, Uint32 windowId, int x, int y) {
    SDL_Event ev = {};
    ev.type = type;
    if (type == SDL_MOUSEMOTION) {
        ev.motion.windowID = windowId;
        ev.motion.which = CROSSPAD_REMOTE_MOUSE_ID;
        ev.motion.state = SDL_BUTTON_LMASK;
        ev.motion.x = x;
        ev.motion.y = y;
    } else {
        ev.button.windowID = windowId;
        ev.button.which = CROSSPAD_REMOTE_MOUSE_ID;
        ev.button.button = SDL_BUTTON_LEFT;
        ev.button.state = type == SDL_MOUSEBUTTONDOWN ? SDL_PRESSED : SDL_RELEASED;
        ev.button.x = x;
        ev.button.y = y;
        ev.button.clicks = 1;
    }
    SDL_PushEvent(&ev);
    int lx, ly;
    window_to_display(x, y, lx, ly);
    if (type == SDL_MOUSEBUTTONDOWN) remote::cursor_press(lx, ly);
    else if (type == SDL_MOUSEBUTTONUP) remote::cursor_release();
    else remote::cursor_move(lx, ly);
}

static void drag_release_cb(lv_timer_t* t) {
    auto* job = static_cast<DragJob*>(lv_timer_get_user_data(t));
    drag_push(SDL_MOUSEBUTTONUP, job->windowId, job->x2, job->y2);
    delete job;
}

static void drag_step_cb(lv_timer_t* t) {
    auto* job = static_cast<DragJob*>(lv_timer_get_user_data(t));
    job->step++;
    const int x = job->x1 + (job->x2 - job->x1) * job->step / job->steps;
    const int y = job->y1 + (job->y2 - job->y1) * job->step / job->steps;
    drag_push(SDL_MOUSEMOTION, job->windowId, x, y);
    if (job->step < job->steps) return;
    lv_timer_delete(t);
    if (job->restMs == 0) {
        drag_push(SDL_MOUSEBUTTONUP, job->windowId, job->x2, job->y2);
        delete job;
        return;
    }
    lv_timer_t* up = lv_timer_create(drag_release_cb, job->restMs, job);
    lv_timer_set_repeat_count(up, 1);
}

static std::string handle_drag(const std::string& json) {
    const int x1 = json_get_int(json, "x1", -1), y1 = json_get_int(json, "y1", -1);
    const int x2 = json_get_int(json, "x2", -1), y2 = json_get_int(json, "y2", -1);
    if (x1 < 0 || y1 < 0 || x2 < 0 || y2 < 0) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "missing x1/y1/x2/y2") + "}";
    }
    std::string space = json_get_string(json, "space");
    if (space.empty()) space = "lcd";
    if (space != "lcd" && space != "window") {
        return "{" + json_bool("ok", false) + "," +
               json_string("error", "space must be lcd or window") + "}";
    }
    int ms = json_get_int(json, "ms", 200);
    if (ms < 10) ms = 10;
    if (ms > 5000) ms = 5000;
    int steps = json_get_int(json, "steps", 0);
    if (steps <= 0) steps = ms / 15;   // the board's panel reports every ~13 ms
    if (steps < 1) steps = 1;
    if (steps > 200) steps = 200;
    int restMs = json_get_int(json, "rest_ms", 0);
    if (restMs < 0) restMs = 0;
    if (restMs > 5000) restMs = 5000;

    auto toWindow = [&](int x, int y, int& wx, int& wy) {
        if (space == "lcd") {
            display_to_window(x + panel_x(), y + panel_y(), wx, wy);
        } else {
            wx = x;
            wy = y;
        }
    };
    auto* job = new DragJob{};
    job->windowId = SDL_GetWindowID(sdl_hal_window(s_disp));
    toWindow(x1, y1, job->x1, job->y1);
    toWindow(x2, y2, job->x2, job->y2);
    job->steps = steps;
    job->restMs = (uint32_t)restMs;

    drag_push(SDL_MOUSEMOTION, job->windowId, job->x1, job->y1);
    drag_push(SDL_MOUSEBUTTONDOWN, job->windowId, job->x1, job->y1);
    lv_timer_create(drag_step_cb, (uint32_t)(ms / steps > 0 ? ms / steps : 1), job);

    return "{" + json_bool("ok", true) + "," +
           json_string("space", space) + "," +
           json_int("ms", ms) + "," + json_int("steps", steps) + "," +
           json_int("rest_ms", restMs) + "}";
}

/* The top row: which of the two bars is the page the encoder works on, where
 * the row rests, the drawer, the encoder's focus and the last swipe -- what a
 * drag test checks instead of reading pixels. */
/* The board's ENC_GROUP (hil_control.cpp): every widget the encoder reaches
 * on this screen, where it is, and the first caption on or above it. */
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

static std::string handle_enc_group() {
    lv_indev_t* nav = crosspad_gui::getGuiPlatform().getNavigationEncoder();
    lv_group_t* g = nav ? lv_indev_get_group(nav) : nullptr;
    const uint32_t n = g ? lv_group_get_obj_count(g) : 0;
    lv_obj_t* focused = g ? lv_group_get_focused(g) : nullptr;
    int focus = -1;
    std::string items;
    for (uint32_t i = 0; i < n; ++i) {
        lv_obj_t* o = lv_group_get_obj_by_index(g, i);
        if (o == focused) focus = (int)i;
        lv_area_t a = {0, 0, -1, -1};
        if (o) lv_obj_get_coords(o, &a);
        const char* t = first_label_in(o, 3);
        if (!t && o) t = first_label_in(lv_obj_get_parent(o), 1);
        /* What LVGL's walk passes over: disabled, or something above it hidden. */
        bool skipped = lv_obj_has_state(o, LV_STATE_DISABLED);
        for (lv_obj_t* p = o; p && !skipped; p = lv_obj_get_parent(p)) skipped = lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN);
        items += std::string(i ? "," : "") + "{" + json_int("i", (int)i) + "," + json_int("x", a.x1) + "," +
                 json_int("y", a.y1) + "," + json_int("w", a.x2 - a.x1 + 1) + "," +
                 json_int("h", a.y2 - a.y1 + 1) + "," + json_bool("skipped", skipped) + "," +
#if __has_include("crosspad-gui/components/nav_group.h")   // a board's checkout may be older
                 json_bool("bar", crosspad_gui::transportbar_owns(o)) + "," +
#endif
                 json_string("label", t ? t : "") + "}";
    }
    return "{" + json_bool("ok", true) + "," + json_int("count", (int)n) + "," + json_int("focus", focus) + "," +
           json_int("pending", sdl_encoder_pending()) + "," +
           json_bool("editing", g && lv_group_get_editing(g)) + ",\"items\":[" + items + "]}";
}

/* Every label on screen whose text holds "text" (case-insensitive), on the
 * active screen and the layers above it, with the box of the nearest
 * clickable widget around it -- a journey taps a button by its name. */
static void find_labels(lv_obj_t* obj, const std::string& want, std::string& out, int& n) {
    if (!obj || lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(obj, &lv_label_class)) {
        const char* t = lv_label_get_text(obj);
        std::string low = t ? t : "";
        for (auto& c : low) c = (char)std::tolower((unsigned char)c);
        if (!want.empty() && low.find(want) != std::string::npos) {
            lv_obj_t* hit = obj;
            while (hit && !lv_obj_has_flag(hit, LV_OBJ_FLAG_CLICKABLE)) hit = lv_obj_get_parent(hit);
            lv_area_t a;
            lv_obj_get_coords(hit ? hit : obj, &a);
            out += std::string(n++ ? "," : "") + "{" + json_string("text", t ? t : "") + "," +
                   json_int("x", a.x1) + "," + json_int("y", a.y1) + "," + json_int("w", a.x2 - a.x1 + 1) + "," +
                   json_int("h", a.y2 - a.y1 + 1) + "," + json_bool("clickable", hit != nullptr) + "}";
        }
    }
    const uint32_t cnt = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < cnt; ++i) find_labels(lv_obj_get_child(obj, i), want, out, n);
}

static std::string handle_ui_find(const std::string& json) {
    std::string want = json_get_string(json, "text");
    for (auto& c : want) c = (char)std::tolower((unsigned char)c);
    std::string out;
    int n = 0;
    for (lv_obj_t* root : {lv_screen_active(), lv_layer_top(), lv_layer_sys()}) find_labels(root, want, out, n);
    return "{" + json_bool("ok", true) + "," + json_int("count", n) + ",\"items\":[" + out + "]}";
}

/* The board's UI_TREE: every visible widget, with what a finger and what the
 * encoder can do with it (crosspad-gui ui_probe.h). scripts/encoder_walk.py
 * lives on it. */
static std::string handle_ui_tree() {
    static std::vector<crosspad_gui::UiNode> nodes(4096);
    lv_obj_update_layout(lv_screen_active());
    lv_obj_update_layout(lv_layer_top());
    const uint16_t n = crosspad_gui::ui_tree_probe(nodes.data(), (uint16_t)nodes.size());
    auto* app = crosspad_gui::AppOrchestrator::getInstance().getForegroundApp();
    std::string out;
    crosspad_gui::ui_tree_json(nodes.data(), n, app ? app->getName() : "-", out);
    return "{" + json_bool("ok", true) + "," + out.substr(1);
}

static std::string handle_top_bar() {
    lv_indev_t* nav = crosspad_gui::getGuiPlatform().getNavigationEncoder();
    lv_group_t* g = nav ? lv_indev_get_group(nav) : nullptr;
    lv_obj_t* focused = g ? lv_group_get_focused(g) : nullptr;
    const char* focus = !focused ? "none"
                      : focused == crosspad_gui::statusbar_get_arrow() ? "arrow"
                      : crosspad_gui::transportbar_has_focus() ? "transport"
                      : "screen";
    lv_area_t fa = {};
    if (focused) lv_obj_get_coords(focused, &fa);
    return "{" + json_bool("ok", true) + "," +
           "\"focus_at\":[" + std::to_string(fa.x1 - panel_x()) + "," +
           std::to_string(fa.y1 - panel_y()) + "]," +
           json_bool("transport_shown", crosspad_gui::transportbar_shown()) + "," +
           json_int("row_scroll", crosspad_gui::transportbar_row_scroll()) + "," +
           json_bool("drawer_open", crosspad_gui::statusbar_drawer_is_open()) + "," +
           json_string("focus", focus) + "," +
           json_string("swipe_last", crosspad_gui::swipeDirName(crosspad_gui::touch_gesture_last())) + "," +
           json_int("swipe_count", (int)crosspad_gui::touch_gesture_count()) + "}";
}

/* The power button. The firmware resolves both gestures in crosspad-gui, so
 * these verbs exercise exactly the code the hardware button reaches — the
 * device-side equivalent is the CDC verb PWR_GESTURE CLICK|HOLD. */
static std::string handle_power_click() {
    twin_mirror_power(false);
    const crosspad_gui::BackResult r = crosspad_gui::powerBack();
    return "{" + json_bool("ok", true) + "," +
           json_string("gesture", "click") + "," +
           json_string("context", crosspad_gui::backResultName(r)) + "}";
}

static std::string handle_power_hold() {
    twin_mirror_power(true);
    const bool acted = crosspad_gui::powerToggleQuickSettings();
    return "{" + json_bool("ok", true) + "," +
           json_string("gesture", "hold") + "," +
           json_bool("toggled", acted) + "," +
           json_bool("drawer_open", crosspad_gui::statusbar_drawer_is_open()) + "}";
}

/* Press / release halves, for a test that wants the real 0.5 s timing rather
 * than the resolved action. */
static std::string handle_power_press(bool down) {
    if (down) crosspad_gui::powerButtonPress();
    else      crosspad_gui::powerButtonRelease();
    return "{" + json_bool("ok", true) + "," +
           json_string("gesture", down ? "press" : "release") + "}";
}

static std::string handle_pad_press(const std::string& json) {
    int pad = json_get_int(json, "pad", -1);
    int vel = json_get_int(json, "velocity", 127);
    if (pad < 0 || pad > 15) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "invalid pad (0-15)") + "}";
    }
    crosspad::control::applyPadInput(crosspad::getPadManager(), crosspad::control::PadInput::Press,
                                     (uint8_t)pad, (uint8_t)vel);
    return "{" + json_bool("ok", true) + "," + json_int("pad", pad) + "," + json_int("velocity", vel) + "}";
}

static std::string handle_pad_release(const std::string& json) {
    int pad = json_get_int(json, "pad", -1);
    if (pad < 0 || pad > 15) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "invalid pad (0-15)") + "}";
    }
    crosspad::control::applyPadInput(crosspad::getPadManager(), crosspad::control::PadInput::Release,
                                     (uint8_t)pad, 0);
    return "{" + json_bool("ok", true) + "," + json_int("pad", pad) + "}";
}

// The board's PAD_PRESSURE: pressure on a pad, as the STM streams it, to the
// active pad logic (or the LEDs' aftertouch without one).
static std::string handle_pad_pressure(const std::string& json) {
    int pad = json_get_int(json, "pad", -1);
    int pressure = json_get_int(json, "pressure", -1);
    if (pad < 0 || pad > 15) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "invalid pad (0-15)") + "}";
    }
    if (pressure < 0 || pressure > 255) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "invalid pressure (0-255)") + "}";
    }
    crosspad::control::applyPadInput(crosspad::getPadManager(), crosspad::control::PadInput::Pressure,
                                     (uint8_t)pad, (uint8_t)pressure);
    return "{" + json_bool("ok", true) + "," + json_int("pad", pad) + "," + json_int("pressure", pressure) + "}";
}

// The board's PAD_PAN: where on a held pad the press sits, as the STM's 7-bit
// value (0 left .. 64 centred .. 127 right), to the active pad logic's
// onPadPan() as value - 64. "pan" in the reply is what the logic got.
static std::string handle_pad_pan(const std::string& json) {
    int pad = json_get_int(json, "pad", -1);
    int value = json_get_int(json, "value", -1);
    if (pad < 0 || pad > 15) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "invalid pad (0-15)") + "}";
    }
    if (value < 0 || value > 127) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "invalid value (0-127)") + "}";
    }
    const int8_t pan = crosspad::IPadLogicHandler::panFromWire((uint8_t)value);
    crosspad::control::applyPadInput(crosspad::getPadManager(), crosspad::control::PadInput::Pan,
                                     (uint8_t)pad, (uint8_t)value);
    return "{" + json_bool("ok", true) + "," + json_int("pad", pad) + "," + json_int("value", value) +
           "," + json_int("pan", pan) + "}";
}

// The board's APP_START: open an app by its launcher name, case-insensitive,
// as a tap on its tile would (the kit-selector gate included).
static std::string handle_app_start(const std::string& json) {
    const std::string name = json_get_string(json, "name");
    if (name.empty()) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "missing name") + "}";
    }
    if (!crosspad_app_start(name.c_str())) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "unknown app") + "}";
    }
    return "{" + json_bool("ok", true) + "," + json_string("name", name) + "}";
}

static std::string handle_encoder_rotate(const std::string& json) {
    int delta = json_get_int(json, "delta", 0);
    SDL_Window* window = sdl_hal_window(s_disp);
    Uint32 windowId = SDL_GetWindowID(window);

    SDL_Event ev = {};
    ev.type = SDL_MOUSEWHEEL;
    ev.wheel.windowID = windowId;
    ev.wheel.y = delta;
    ev.wheel.which = CROSSPAD_REMOTE_MOUSE_ID;   // exact: not sped up
    SDL_PushEvent(&ev);

    return "{" + json_bool("ok", true) + "," + json_int("delta", delta) + "}";
}

static std::string handle_encoder_press(bool pressed) {
    SDL_Window* window = sdl_hal_window(s_disp);
    Uint32 windowId = SDL_GetWindowID(window);

    SDL_Event ev = {};
    ev.type = pressed ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.windowID = windowId;
    ev.button.button = SDL_BUTTON_MIDDLE;
    ev.button.state = pressed ? SDL_PRESSED : SDL_RELEASED;
    ev.button.x = 0;
    ev.button.y = 0;
    SDL_PushEvent(&ev);

    return "{" + json_bool("ok", true) + "}";
}

static std::string handle_key(const std::string& json) {
    int keycode = json_get_int(json, "keycode", 0);
    if (keycode == 0) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "missing keycode") + "}";
    }

    SDL_Window* window = sdl_hal_window(s_disp);
    Uint32 windowId = SDL_GetWindowID(window);

    SDL_Event ev = {};
    ev.type = SDL_KEYDOWN;
    ev.key.windowID = windowId;
    ev.key.keysym.sym = (SDL_Keycode)keycode;
    ev.key.state = SDL_PRESSED;
    SDL_PushEvent(&ev);

    ev.type = SDL_KEYUP;
    ev.key.state = SDL_RELEASED;
    SDL_PushEvent(&ev);

    return "{" + json_bool("ok", true) + "," + json_int("keycode", keycode) + "}";
}

/* ── Stats handler ────────────────────────────────────────────────────── */

static std::string handle_stats() {
    auto& pm = crosspad::getPadManager();
    auto* settings = crosspad::CrosspadSettings::getInstance();
    auto& guiPlatform = crosspad_gui::getGuiPlatform();

    std::string out = "{" + json_bool("ok", true);

    // Platform capabilities
    {
        uint32_t caps = (uint32_t)crosspad::getPlatformCapabilities();
        out += "," + json_int("capabilities_raw", (int)caps);

        // Readable list
        std::string capList = "[";
        const char* names[] = {"Midi","AudioOut","AudioIn","Synth","Pads","Leds",
                               "Encoder","Display","Persistence","Vibration","WiFi",
                               "Bluetooth","Usb","Imu","Stm32","Sequencer"};
        bool first = true;
        for (int i = 0; i < 16; i++) {
            if (caps & (1u << i)) {
                if (!first) capList += ",";
                capList += "\""; capList += names[i]; capList += "\"";
                first = false;
            }
        }
        capList += "]";
        out += ",\"capabilities\":" + capList;
    }

    // Pad state
    {
        std::string pads = "[";
        for (int i = 0; i < 16; i++) {
            if (i > 0) pads += ",";
            auto color = pm.getPadColor(i);
            pads += "{";
            pads += json_bool("pressed", pm.isPadPressed(i)) + ",";
            pads += json_bool("playing", pm.isPadPlaying(i)) + ",";
            pads += json_int("note", pm.getPadNote(i)) + ",";
            pads += json_int("channel", pm.getPadChannel(i)) + ",";
            pads += json_int("r", color.R) + ",";
            pads += json_int("g", color.G) + ",";
            pads += json_int("b", color.B);
            pads += "}";
        }
        pads += "]";
        out += ",\"pads\":" + pads;
    }

    // Active pad logic
    {
        std::string logic = pm.getActivePadLogic();
        out += "," + json_string("active_pad_logic", logic.empty() ? "none" : logic);

        auto registered = pm.getRegisteredPadLogics();
        std::string regList = "[";
        for (size_t i = 0; i < registered.size(); i++) {
            if (i > 0) regList += ",";
            regList += "\"" + registered[i] + "\"";
        }
        regList += "]";
        out += ",\"registered_pad_logics\":" + regList;
    }

    // Apps
    {
        auto& reg = crosspad::AppRegistry::getInstance();
        out += "," + json_int("app_count", (int)reg.getAppCount());

        std::string appList = "[";
        const auto* apps = reg.getApps();
        for (size_t i = 0; i < reg.getAppCount(); i++) {
            if (i > 0) appList += ",";
            appList += "\""; appList += apps[i].name; appList += "\"";
        }
        appList += "]";
        out += ",\"apps\":" + appList;
    }

    // Heap stats
    {
        auto heap = guiPlatform.getHeapStats();
        out += ",\"heap\":{";
        out += json_int("sram_free", (long long)heap.sram_free) + ",";
        out += json_int("sram_total", (long long)heap.sram_total) + ",";
        out += json_int("psram_free", (long long)heap.psram_free) + ",";
        out += json_int("psram_total", (long long)heap.psram_total);
        out += "}";
    }

    // Settings summary
    if (settings) {
        out += ",\"settings\":{";
        out += json_int("lcd_brightness", settings->LCDbrightness) + ",";
        out += json_int("rgb_brightness", settings->RGBbrightness) + ",";
        out += json_int("theme_color", settings->themeColorIndex) + ",";
        out += json_bool("audio_engine", settings->AudioEngineEnabled) + ",";
        out += json_int("kit", settings->Kit) + ",";
        out += json_int("perf_stats_flags", settings->perfStatsFlags);
        out += "}";
    }

    out += "}";
    return out;
}

/* ── Settings read handler ───────────────────────────────────────────── */

static std::string handle_settings_get(const std::string& json) {
    auto* settings = crosspad::CrosspadSettings::getInstance();
    if (!settings) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "settings not initialized") + "}";
    }

    std::string category = json_get_string(json, "category");

    std::string out = "{" + json_bool("ok", true);

    if (category.empty() || category == "all" || category == "display") {
        out += ",\"display\":{";
        out += json_int("lcd_brightness", settings->LCDbrightness) + ",";
        out += json_int("theme_color", settings->themeColorIndex) + ",";
        out += json_int("rgb_brightness", settings->RGBbrightness) + ",";
        out += json_int("perf_stats_flags", settings->perfStatsFlags);
        out += "}";
    }

    if (category.empty() || category == "all" || category == "keypad") {
        auto& kp = settings->keypad;
        out += ",\"keypad\":{";
        out += json_bool("enable", kp.enableKeypad) + ",";
        out += json_bool("note_off_release", kp.noteOffOnRelease) + ",";
        out += json_bool("inactive_lights", kp.inactiveLights) + ",";
        out += json_bool("lights_on_note_on", kp.lightsOnNoteOn) + ",";
        out += json_bool("lights_on_note_off", kp.lightsOnNoteOff) + ",";
        out += json_bool("upper_fn", kp.upperRowFunctions) + ",";
        out += json_bool("eco_mode", kp.ecoMode) + ",";
        out += json_bool("send_stm", kp.send2STM) + ",";
        out += json_bool("send_ble", kp.send2BLE) + ",";
        out += json_bool("send_usb", kp.send2USB) + ",";
        out += json_bool("send_cc", kp.sendCC);
        out += "}";
    }

    if (category.empty() || category == "all" || category == "vibration") {
        auto& vib = settings->vibration;
        out += ",\"vibration\":{";
        out += json_bool("enable", vib.enable) + ",";
        out += json_bool("on_touch", vib.enableVibrationOnTouch) + ",";
        out += json_bool("on_error", vib.enableVibrationOnError) + ",";
        out += json_bool("audio_reactive", vib.enableAudioToVibe) + ",";
        out += json_int("in_min", vib.inputMin) + ",";
        out += json_int("in_max", vib.inputMax) + ",";
        out += json_int("out_min", vib.outputMin) + ",";
        out += json_int("out_max", vib.outputMax);
        out += "}";
    }

    if (category.empty() || category == "all" || category == "wireless") {
        auto& w = settings->wireless;
        out += ",\"wireless\":{";
        out += json_bool("wifi", w.enableWiFi) + ",";
        out += json_bool("ble", w.enableBLE) + ",";
        out += json_bool("osc", w.enableOSC) + ",";
        out += json_bool("osc_server", w.enableOSCServer) + ",";
        out += json_bool("udp", w.enableUDP) + ",";
        out += json_bool("tcp", w.enableTCP) + ",";
        out += json_bool("web_server", w.enableWebServer);
        out += "}";
    }

    if (category.empty() || category == "all" || category == "audio") {
        auto& mfx = settings->masterFX;
        out += ",\"master_fx\":{";
        out += json_bool("mute", mfx.mute) + ",";
        out += json_int("in_volume", mfx.inVolume) + ",";
        out += json_int("out_volume", mfx.outVolume) + ",";
        out += json_bool("delay_bypass", mfx.delay.bypass) + ",";
        out += json_bool("reverb_bypass", mfx.reverb.bypass) + ",";
        out += json_bool("distortion_bypass", mfx.distortion.bypass) + ",";
        out += json_bool("chorus_bypass", mfx.chorus.bypass) + ",";
        out += json_bool("flanger_bypass", mfx.flanger.bypass);
        out += "}";
    }

    if (category.empty() || category == "all" || category == "system") {
        out += ",\"system\":{";
        out += json_int("kit", settings->Kit) + ",";
        out += json_bool("audio_engine", settings->AudioEngineEnabled);
        out += "}";
    }

    out += "}";
    return out;
}

/* ── Settings write handler ──────────────────────────────────────────── */

static std::string handle_settings_set(const std::string& json) {
    auto* settings = crosspad::CrosspadSettings::getInstance();
    if (!settings) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "settings not initialized") + "}";
    }

    std::string key = json_get_string(json, "key");
    int value = json_get_int(json, "value", -9999);

    if (key.empty()) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "missing key") + "}";
    }

    // Map key names to settings fields
    bool found = false;

    // Display
    if (key == "lcd_brightness") { settings->LCDbrightness = (uint8_t)value; found = true; }
    else if (key == "rgb_brightness") { settings->RGBbrightness = (uint8_t)value; found = true; }
    else if (key == "theme_color") { settings->themeColorIndex = (uint8_t)value; found = true; }
    else if (key == "perf_stats_flags") { settings->perfStatsFlags = (uint8_t)value; found = true; }
    // System
    else if (key == "kit") { settings->Kit = (uint8_t)value; found = true; }
    else if (key == "audio_engine") { settings->AudioEngineEnabled = (value != 0); found = true; }
    else if (key == "launcher_style") {   // home screen: 0 icon grid, 1 list, 2 pad map; built on the way home
        if (value < 0 || value > (int)crosspad::LauncherStyle::Pads) {
            return "{" + json_bool("ok", false) + "," + json_string("error", "launcher_style is 0..2") + "}";
        }
        settings->launcherStyle = (crosspad::LauncherStyle)value;
        found = true;
    }
    // Keypad
    else if (key == "keypad.enable") { settings->keypad.enableKeypad = (value != 0); found = true; }
    else if (key == "keypad.inactive_lights") { settings->keypad.inactiveLights = (value != 0); found = true; }
    else if (key == "keypad.eco_mode") { settings->keypad.ecoMode = (value != 0); found = true; }
    else if (key == "keypad.send_stm") { settings->keypad.send2STM = (value != 0); found = true; }
    else if (key == "keypad.send_ble") { settings->keypad.send2BLE = (value != 0); found = true; }
    else if (key == "keypad.send_usb") { settings->keypad.send2USB = (value != 0); found = true; }
    else if (key == "keypad.send_cc") { settings->keypad.sendCC = (value != 0); found = true; }
    // Vibration
    else if (key == "vibration.enable") { settings->vibration.enable = (value != 0); found = true; }
    else if (key == "vibration.on_touch") { settings->vibration.enableVibrationOnTouch = (value != 0); found = true; }
    else if (key == "vibration.in_min") { settings->vibration.inputMin = (uint8_t)value; found = true; }
    else if (key == "vibration.in_max") { settings->vibration.inputMax = (uint8_t)value; found = true; }
    else if (key == "vibration.out_min") { settings->vibration.outputMin = (uint8_t)value; found = true; }
    else if (key == "vibration.out_max") { settings->vibration.outputMax = (uint8_t)value; found = true; }
    // Audio master FX
    else if (key == "master_fx.mute") { settings->masterFX.mute = (value != 0); found = true; }
    else if (key == "master_fx.in_volume") { settings->masterFX.inVolume = (uint8_t)value; found = true; }
    else if (key == "master_fx.out_volume") { settings->masterFX.outVolume = (uint8_t)value; found = true; }

    if (!found) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "unknown key: " + key) + "}";
    }

    // Auto-save after setting change
    pc_platform_save_settings();

    return "{" + json_bool("ok", true) + "," + json_string("key", key) + "," + json_int("value", value) + "}";
}

// ── Audio integration helpers (Tier 3 in-app driver) ──────────────────────

static std::string handle_midi_note_on(const std::string& json) {
    (void)json_get_int(json, "channel", 0);
    int note     = json_get_int(json, "note",    -1);
    int velocity = json_get_int(json, "velocity", 100);
    if (note < 0 || note > 127) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "invalid note (0-127)") + "}";
    }
    // Drive the synth engine directly — the event bus path requires an active
    // app handler to route NoteOn → synth, which the launcher doesn't have.
    // Bypassing that gives a deterministic audio-pipeline smoke test.
    crosspad::ISynthEngine* synth = pc_platform_get_synth_engine();
    if (!synth) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "no synth engine") + "}";
    }
    synth->noteOn(static_cast<uint8_t>(note), static_cast<uint8_t>(velocity));
    return "{" + json_bool("ok", true) + "," + json_int("note", note) + "}";
}

static std::string handle_midi_note_off(const std::string& json) {
    (void)json_get_int(json, "channel", 0);
    int note = json_get_int(json, "note", -1);
    if (note < 0 || note > 127) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "invalid note (0-127)") + "}";
    }
    crosspad::ISynthEngine* synth = pc_platform_get_synth_engine();
    if (!synth) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "no synth engine") + "}";
    }
    synth->noteOff(static_cast<uint8_t>(note));
    return "{" + json_bool("ok", true) + "," + json_int("note", note) + "}";
}

static std::string handle_citest_run(const std::string& /*json*/) {
    if (citest::isRunning()) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "already running") + "}";
    }
    if (!citest::start()) {
        return "{" + json_bool("ok", false) + "," + json_string("error", "failed to start") + "}";
    }
    return "{" + json_bool("ok", true) + "}";
}

static std::string handle_citest_status(const std::string& /*json*/) {
    const size_t n = citest::stageCount();
    std::string body;
    body.reserve(512);
    body += "{";
    body += json_bool("ok", true);
    body += ",";
    body += json_bool("running", citest::isRunning());
    body += ",\"stages\":[";

    int passCount = 0, failCount = 0;
    for (size_t i = 0; i < n; ++i) {
        const char* name = "";
        const char* detail = "";
        citest::Result r = citest::Result::Pending;
        if (!citest::stageAt(i, name, r, detail)) continue;
        const char* rs = "pending";
        switch (r) {
            case citest::Result::Pending: rs = "pending"; break;
            case citest::Result::Running: rs = "running"; break;
            case citest::Result::Pass:    rs = "pass"; ++passCount; break;
            case citest::Result::Fail:    rs = "fail"; ++failCount; break;
        }
        if (i > 0) body += ",";
        body += "{";
        body += json_string("name",   name);
        body += ",";
        body += json_string("result", rs);
        body += ",";
        body += json_string("detail", detail);
        body += "}";
    }
    body += "],";
    body += json_int("pass", passCount);
    body += ",";
    body += json_int("fail", failCount);
    body += "}";
    return body;
}

static std::string handle_audio_level(const std::string& json) {
    int stream = json_get_int(json, "stream", 0);
    return remote::controlJsonAudioLevel(stream, crosspad::control::readAudioLevel(static_cast<uint8_t>(stream)));
}

/* ── Kit handlers ────────────────────────────────────────────────────── */
//
// The device answers KIT_LIST / KIT_LOAD / KIT_STATUS over CDC and the
// simulator answered nothing, so every test that needed a kit had to click its
// way through the browser — which is neither deterministic nor what the
// hardware tests do.

static void (*s_kitLoader)(int) = nullptr;
static bool (*s_kitBusy)()      = nullptr;
static remote::AudioDeviceCtl s_audioCtl;

static std::string audio_list_json(std::vector<std::string> (*fn)()) {
    if (!fn) {
        return "{" + json_bool("ok", false) + "," +
               json_string("error", "no audio device control") + "}";
    }
    auto names = fn();
    std::string out = "{" + json_bool("ok", true) + "," +
                      json_int("count", (int)names.size()) + ",\"devices\":[";
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) out += ",";
        out += json_quote(names[i]);
    }
    return out + "]}";
}

static std::string audio_set_json(const std::string& json,
                                  bool (*fn)(int, int, std::string&)) {
    if (!fn) {
        return "{" + json_bool("ok", false) + "," +
               json_string("error", "no audio device control") + "}";
    }
    const int slot  = json_get_int(json, "slot", 0);
    const int index = json_get_int(json, "index", -1);
    if (slot < 0 || slot > 1 || index < 0) {
        return "{" + json_bool("ok", false) + "," +
               json_string("error", "slot 0/1 and index >= 0 required") + "}";
    }
    std::string label;
    bool connected = fn(slot, index, label);
    // ok = the command was applied; connected = a device is live on the slot.
    // index 0 is "(None)", a deliberate disconnect, so ok stays true.
    return "{" + json_bool("ok", true) + "," + json_int("slot", slot) + "," +
           json_int("index", index) + "," + json_bool("connected", connected) +
           "," + json_string("name", label) + "}";
}

static std::string handle_audio_out_list() { return audio_list_json(s_audioCtl.outList); }
static std::string handle_audio_in_list()  { return audio_list_json(s_audioCtl.inList); }
static std::string handle_audio_out_set(const std::string& j) {
    return audio_set_json(j, s_audioCtl.outSelect);
}
static std::string handle_audio_in_set(const std::string& j) {
    return audio_set_json(j, s_audioCtl.inSelect);
}

// Per-channel and per-output mixer peaks + routing — the sim's parallel to the
// board's MIX_LVL CDC verb (shared crosspad-mixer AudioMixerEngine), so HIL can
// read the mixer the same way on both.
static std::string handle_mix_lvl() {
#ifdef REMOTE_HAS_MIXER
    auto& mx = getMixerEngine();
    std::string chans, outs;
    crosspad::control::MixerTapLevel tap;
    crosspad::control::readMixerLevels(mx,
        [&](const crosspad::control::MixerChannelLevel& row) {
            if (!chans.empty()) chans += ",";
            chans += remote::controlJsonMixChannel(row);
        },
        [&](const crosspad::control::MixerOutputLevel& row) {
            if (!outs.empty()) outs += ",";
            outs += remote::controlJsonMixOutput(row);
        },
        [&](const crosspad::control::MixerTapLevel& row) { tap = row; });
    return remote::controlJsonMixLevels(mx.numOutputs(), chans, outs, tap);
#else
    return "{" + json_bool("ok", false) + "," +
           json_string("error", "mixer not built") + "}";
#endif
}

// Pitched-engine status — the sim's parallel to the board's PITCHED_STATUS
// (shared crosspad-core PitchedInstrument): zones/roots, live voices, steals.
static std::string handle_pitched_status() {
#ifdef REMOTE_HAS_PITCHED
    auto& inst = crosspad_pc::pitched_port_instrument();
    crosspad::control::PitchedStatus st;
    st.active = crosspad_pc::pitched_port_active();
    crosspad::control::readPitchedBank(inst.bank(), st);
    crosspad::control::readPitchedEngine(inst, st);
    return remote::controlJsonPitchedStatus(st);
#else
    return "{" + json_bool("ok", false) + "," +
           json_string("error", "pitched not built") + "}";
#endif
}

// Waveform-cache loader counters — the sim's parallel to the board's
// WAVE_STATUS (shared crosspad-sampler waveform loader): how many waveform
// reads were requested, cached, retried, dropped or failed.
static std::string handle_wave_status() {
#ifdef REMOTE_HAS_WAVE
    crosspad_sampler::WaveformLoaderStats loader;
    crosspad_sampler::waveform_loader_get_stats(&loader);
    crosspad::control::WaveStatus st;
    crosspad::control::setWaveLoader(st, loader, crosspad_sampler::waveform_loader_is_running());
    return remote::controlJsonWaveStatus(st);
#else
    return "{" + json_bool("ok", false) + "," +
           json_string("error", "sampler not built") + "}";
#endif
}

// Registered apps + the one currently running — the sim's parallel to the
// board's APP_LIST (shared crosspad-gui AppOrchestrator).
static std::string handle_app_list() {
    auto& orch = crosspad_gui::AppOrchestrator::getInstance();
    std::string out = "{" + json_bool("ok", true) + ",\"apps\":[";
    bool first = true;
    for (const auto& app : orch.getApps()) {
        if (!app) continue;
        const char* nm = app->getName();
        if (!first) out += ",";
        first = false;
        out += json_quote(nm ? nm : "");
    }
    auto* running = orch.getRunningApp();
    const char* rn = running ? running->getName() : nullptr;
    out += "]," + json_string("running", rn ? rn : "-") + "}";
    return out;
}

// Pad LED state — the sim's parallel to the board's LED_STATE (shared core
// PadLedController): brightness, animation flags and the 16 pad colours.
static std::string handle_led_state() {
    std::string out = remote::controlJsonLedState(crosspad::control::readLedState(crosspad::getPadLedController()));
    // "colors" are the pads' own colours; "strip" is what the controller
    // last painted -- pressed, playing, a Loop pad dimmed -- which the
    // emulator's pad grid does not show (it paints the pads' own colours).
    std::string strip = "[";
    for (uint16_t i = 0; i < crosspad::control::LedState::kPads; ++i) {
        const crosspad::RgbColor c = pc_get_led_color(i);
        char b[10];
        snprintf(b, sizeof(b), "\"%02X%02X%02X\"", c.R, c.G, c.B);
        if (i) strip += ",";
        strip += b;
    }
    strip += "]";
    out.insert(out.size() - 1, ",\"strip\":" + strip);
    return out;
}

// Sample engine peak + free sample slots and load — the sim's parallel to the
// board's SMPL_PEAK (core's SamplerEngine on both). peak and load_main are
// the most since the last read.
static std::string handle_smpl_peak() {
#ifdef REMOTE_HAS_SMPL
    const auto st = crosspad_pc::native_sampler_stats();
    return "{" + json_bool("ok", true) + "," +
           json_float("peak", st.peak) + "," +
           json_int("free", st.freeSlots) + "," +
           json_int("active_voices", (int)st.activeVoices) + "," +
           json_int("underrun", (int)st.underruns) + "," +
           json_int("dropped_notes", (int)st.droppedNotes) + "," +
           json_float("load_main", st.renderLoad) + "}";
#else
    return "{" + json_bool("ok", false) + "," +
           json_string("error", "sampler not built") + "}";
#endif
}

// Each pad's Loop state ('.' idle, 'q' waiting for the bar, 'P' playing,
// 'm' muted), the launch counters and the bar clock — the board's SMPL_LOOPS.
static std::string handle_smpl_loops() {
#ifdef REMOTE_HAS_SMPL
    const auto lp = crosspad_pc::native_sampler_loops();
    return "{" + json_bool("ok", true) + "," +
           json_string("pads", lp.states) + "," +
           json_int("queued", (int)lp.queued) + "," +
           json_int("launched", (int)lp.launched) + "," +
           json_bool("clock", lp.clockRunning) + "," +
           json_int("to_bar", (int)lp.framesToBar) + "}";
#else
    return "{" + json_bool("ok", false) + "," +
           json_string("error", "sampler not built") + "}";
#endif
}

static std::string handle_kit_list() {
    auto* mgr = crosspad::getKitManager();
    if (!mgr) {
        return "{" + json_bool("ok", false) + "," +
               json_string("error", "no kit manager") + "}";
    }
    const int count = mgr->getKitCount();
    const int current = mgr->getCurrentKitId();
    std::string kits;
    crosspad::control::readKitList(*mgr, [&kits](const crosspad::control::KitListRow& row) {
        if (row.id) kits += ",";
        kits += remote::controlJsonKitRow(row);
    });
    return remote::controlJsonKitList(count, current, kits);
}

static std::string handle_kit_status() {
    return remote::controlJsonKitStatus(crosspad::control::readKitStatus(s_kitBusy ? s_kitBusy() : false, -1));
}

static std::string handle_kit_load(const std::string& json) {
    if (!s_kitLoader) {
        return "{" + json_bool("ok", false) + "," +
               json_string("error", "no sampler installed") + "}";
    }
    const int id = json_get_int(json, "kit", -1);
    if (!crosspad::control::kitIdLoadable(id)) {
        return "{" + json_bool("ok", false) + "," +
               json_string("error", "kit index out of range") + "}";
    }
    s_kitLoader(id);
    // "OK" here means the load *started*. It is not an acknowledgement that the
    // kit is playable — ask kit_status for that, exactly as on the device.
    return "{" + json_bool("ok", true) + "," + json_int("kit", id) + "," +
           json_bool("started", true) + "}";
}

// The pattern sequencer's transport — the board's SEQ PLAY / SEQ STOP / SEQ
// BPM: {action: "play"|"stop"|"state", bpm?, countin?}. Replies with the
// clock as the sampler's Loop pads see it.
static std::string handle_seq(const std::string& json) {
#ifdef REMOTE_HAS_SEQ
    crosspad::PatternSequencer& seq = getSequencer();
    const std::string action = json_get_string(json, "action");
    const int bpm = json_get_int(json, "bpm", 0);
    if (bpm > 0) seq.setClickBpm(static_cast<float>(bpm));
    const int countIn = json_get_int(json, "countin", -1);
    if (countIn >= 0) seq.setCountIn(countIn != 0);
    if (action == "play") {
        seq.playback();
    } else if (action == "stop") {
        seq.stop();
    } else if (!action.empty() && action != "state") {
        return "{" + json_bool("ok", false) + "," + json_string("error", "unknown action") + "}";
    }
    const crosspad::MetronomeNode& m = getMetronome();
    return "{" + json_bool("ok", true) + "," +
           json_bool("running", m.running()) + "," +
           json_float("bpm", m.bpm()) + "," +
           json_int("to_bar", (int)m.framesToBar()) + "," +
           json_string("line", crosspad_pc::sequencer_report()) + "}";
#else
    (void)json;
    return "{" + json_bool("ok", false) + "," +
           json_string("error", "sequencer not built") + "}";
#endif
}

static std::string dispatch_command(const std::string& json) {
    std::string cmd = json_get_string(json, "cmd");

    if (cmd == "twin") {
        return "{" + json_bool("ok", true) + "," + json_int("tick", twin::locked() ? twin::boardTick() : lv_tick_get()) +
               ",\"stats\":" + twin::stats() + ",\"state\":" + json_quote(twin::state()) + "," + twin_view::status() + "}";
    }
    if (cmd == "shot_at") return handle_shot_at(json);
    if (cmd == "ping") {
        return "{" + json_bool("ok", true) + "," + json_string("cmd", "ping") + "}";
    }
    if (cmd == "screenshot") {
        return handle_screenshot(json);
    }
    if (cmd == "click") {
        return handle_click(json);
    }
    if (cmd == "drag") {
        return handle_drag(json);
    }
    if (cmd == "top_bar") {
        return handle_top_bar();
    }
    if (cmd == "pad_press") {
        return handle_pad_press(json);
    }
    if (cmd == "pad_release") {
        return handle_pad_release(json);
    }
    if (cmd == "pad_pressure") {
        return handle_pad_pressure(json);
    }
    if (cmd == "pad_pan") {
        return handle_pad_pan(json);
    }
    if (cmd == "app_start") {
        return handle_app_start(json);
    }
    if (cmd == "power_click") {
        return handle_power_click();
    }
    if (cmd == "power_hold") {
        return handle_power_hold();
    }
    if (cmd == "power_press") {
        return handle_power_press(true);
    }
    if (cmd == "power_release") {
        return handle_power_press(false);
    }
    if (cmd == "encoder_rotate") {
        return handle_encoder_rotate(json);
    }
    if (cmd == "encoder_press") {
        return handle_encoder_press(true);
    }
    if (cmd == "encoder_release") {
        return handle_encoder_press(false);
    }
    if (cmd == "key") {
        return handle_key(json);
    }
    if (cmd == "stats") {
        return handle_stats();
    }
    if (cmd == "settings_get") {
        return handle_settings_get(json);
    }
    if (cmd == "settings_set") {
        return handle_settings_set(json);
    }
    if (cmd == "midi_note_on") {
        return handle_midi_note_on(json);
    }
    if (cmd == "midi_note_off") {
        return handle_midi_note_off(json);
    }
    if (cmd == "audio_level") {
        return handle_audio_level(json);
    }
    if (cmd == "kit_list") {
        return handle_kit_list();
    }
    if (cmd == "kit_load") {
        return handle_kit_load(json);
    }
    if (cmd == "kit_status") {
        return handle_kit_status();
    }
    if (cmd == "enc_group") {
        return handle_enc_group();
    }
    if (cmd == "ui_tree") {
        return handle_ui_tree();
    }
    if (cmd == "ui_find") {
        return handle_ui_find(json);
    }
    if (cmd == "audio_out_list") {
        return handle_audio_out_list();
    }
    if (cmd == "audio_in_list") {
        return handle_audio_in_list();
    }
    if (cmd == "audio_out_set") {
        return handle_audio_out_set(json);
    }
    if (cmd == "audio_in_set") {
        return handle_audio_in_set(json);
    }
    if (cmd == "mix_lvl") {
        return handle_mix_lvl();
    }
    if (cmd == "pitched_status") {
        return handle_pitched_status();
    }
    if (cmd == "wave_status") {
        return handle_wave_status();
    }
    if (cmd == "app_list") {
        return handle_app_list();
    }
    if (cmd == "runtime_apps") {
        return pc_apps::statusJson();
    }
    if (cmd == "smpl_peak") {
        return handle_smpl_peak();
    }
    if (cmd == "seq") {
        return handle_seq(json);
    }
    if (cmd == "smpl_loops") {
        return handle_smpl_loops();
    }
    if (cmd == "led_state") {
        return handle_led_state();
    }
    if (cmd == "citest_run") {
        return handle_citest_run(json);
    }
    if (cmd == "citest_status") {
        return handle_citest_status(json);
    }

    return "{" + json_bool("ok", false) + "," + json_string("error", "unknown command: " + cmd) + "}";
}

/* ── TCP server ──────────────────────────────────────────────────────── */

static constexpr size_t MAX_LINE_BYTES   = 1u << 20;   // a request is a line of JSON, never megabytes
static constexpr int    MAX_CLIENTS      = 8;
static constexpr int    COMMAND_WAIT_MS  = 10000;      // LVGL thread has this long to answer
static constexpr int    SEND_TIMEOUT_MS  = 10000;      // a reader that stalls longer is dropped
static constexpr int    IDLE_LIMIT_MS    = 10 * 60 * 1000;

static void set_socket_timeout(socket_t s, int optname, int ms) {
#ifdef _WIN32
    DWORD t = (DWORD)ms;
    setsockopt(s, SOL_SOCKET, optname, (const char*)&t, sizeof(t));
#else
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, optname, (const char*)&tv, sizeof(tv));
#endif
}

/// The call was interrupted by a signal and should simply be made again.
static bool interrupted() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEINTR;
#else
    return errno == EINTR;
#endif
}

/// SO_RCVTIMEO / SO_SNDTIMEO ran out.
static bool timed_out() {
#ifdef _WIN32
    return WSAGetLastError() == WSAETIMEDOUT;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

/// Whole buffer or false: send() may take part of it (a base64 screenshot is
/// hundreds of kB), and a dead peer must neither raise SIGPIPE nor hold the
/// thread past SEND_TIMEOUT_MS.
static bool send_all(socket_t s, const std::string& data) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    size_t off = 0;
    while (off < data.size()) {
        const int n = (int)send(s, data.data() + off, (int)(data.size() - off), flags);
        if (n < 0 && interrupted()) continue;
        if (n <= 0) return false;   // a peer gone, or stalled past SO_SNDTIMEO
        off += (size_t)n;
    }
    return true;
}

static std::string error_reply(const std::string& msg) {
    return "{" + json_bool("ok", false) + "," + json_string("error", msg) + "}";
}

/// Cheap shape check before the string-scanning readers see a line: they
/// answer a garbage line with defaults, which would run an unintended command.
static bool looks_like_request(const std::string& line) {
    const size_t first = line.find_first_not_of(" \t\r");
    const size_t last = line.find_last_not_of(" \t\r");
    if (first == std::string::npos || line[first] != '{' || line[last] != '}') return false;
    return !json_get_string(line, "cmd").empty();
}

/* The audio device verbs open and close sound-server streams (100-500 ms,
 * seconds for a pactl move) and are thread-safe by design -- the jack panel
 * runs the same functions on a worker thread under s_audioSelMutex. On the
 * LVGL thread they froze the UI for as long; they run on the client's thread
 * instead. ping needs no LVGL/SDL context at all. */
static bool runs_on_client_thread(const std::string& cmd) {
    return cmd == "ping" ||
           cmd == "audio_out_list" || cmd == "audio_in_list" ||
           cmd == "audio_out_set"  || cmd == "audio_in_set";
}

static std::string run_on_lvgl_thread(const std::string& line) {
    auto req = std::make_shared<Request>();
    req->line = line;
    {
        std::lock_guard<std::mutex> qlock(s_queueMutex);
        s_commandQueue.push(req);
    }
    std::unique_lock<std::mutex> lock(req->mutex);
    req->cv.wait_for(lock, std::chrono::milliseconds(COMMAND_WAIT_MS),
                     [&] { return req->done || !s_running; });
    if (req->done) return req->response;
    req->abandoned = true;
    return error_reply(s_running ? "timeout" : "stopping");
}

static void handle_client(socket_t client) {
    // A short receive timeout lets the thread see s_running; a client silent
    // for IDLE_LIMIT_MS is dropped so idle sockets do not pile up.
    set_socket_timeout(client, SO_RCVTIMEO, 1000);
    set_socket_timeout(client, SO_SNDTIMEO, SEND_TIMEOUT_MS);

    std::string buffer;
    char chunk[4096];
    int idleMs = 0;

    while (s_running) {
        const int n = (int)recv(client, chunk, sizeof(chunk), 0);
        if (n == 0) break;
        if (n < 0) {
            if (interrupted()) continue;
            if (timed_out() && (idleMs += 1000) < IDLE_LIMIT_MS) continue;
            break;
        }
        idleMs = 0;
        buffer.append(chunk, (size_t)n);

        size_t pos;
        while ((pos = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, pos);
            buffer.erase(0, pos + 1);
            if (line.find_first_not_of(" \t\r") == std::string::npos) continue;

            /* A web page can POST to this port: its body must not get to be a
             * command. */
            if (line.find(" HTTP/1.") != std::string::npos && line[0] != '{') {
                CLOSE_SOCKET(client);
                s_clients--;
                return;
            }

            std::string resp;
            if (!looks_like_request(line)) {
                resp = error_reply("malformed request: expected one JSON object with a cmd per line");
            } else {
                try {
                    resp = runs_on_client_thread(json_get_string(line, "cmd"))
                               ? dispatch_command(line)
                               : run_on_lvgl_thread(line);
                } catch (const std::exception& e) {
                    resp = error_reply(std::string("exception: ") + e.what());
                }
            }
            resp += "\n";
            if (!send_all(client, resp)) { CLOSE_SOCKET(client); s_clients--; return; }
        }

        if (buffer.size() > MAX_LINE_BYTES) {
            send_all(client, error_reply("request line longer than 1 MiB") + "\n");
            break;
        }
    }

    CLOSE_SOCKET(client);
    s_clients--;
}

static void accept_loop() {
    while (s_running) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(s_listenSocket, &readfds);
        struct timeval tv = {1, 0};   // wake once a second to see s_running

        const int sel = select((int)s_listenSocket + 1, &readfds, nullptr, nullptr, &tv);
        if (sel <= 0) continue;

#ifdef SOCK_CLOEXEC
        socket_t client = accept4(s_listenSocket, nullptr, nullptr, SOCK_CLOEXEC);
#else
        socket_t client = accept(s_listenSocket, nullptr, nullptr);
#endif
        if (client == SOCKET_INVALID) continue;

        // One thread per client: a connection that sits idle or reads slowly
        // never keeps another one (or the LVGL thread) waiting.
        if (s_clients.load() >= MAX_CLIENTS) {
            send_all(client, error_reply("too many control connections") + "\n");
            CLOSE_SOCKET(client);
            continue;
        }
        s_clients++;
        std::thread(handle_client, client).detach();
    }
}

/* ── Public API ──────────────────────────────────────────────────────── */

namespace remote {

bool start(lv_display_t* disp) {
    s_disp = disp;

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "[Remote] WSAStartup failed\n");
        return false;
    }
#endif

    // Bind here, not in the thread: the caller learns at once whether it has
    // a control port.
#ifdef SOCK_CLOEXEC
    // Not into a child: the updater's script and the app it restarts
    // inherited the bound port, and the new simulator could not bind it.
    s_listenSocket = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
#else
    s_listenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
    bool ok = s_listenSocket != SOCKET_INVALID;
    if (ok) {
#ifndef _WIN32
        /* To rebind a port in TIME_WAIT. On Windows the same option lets two
         * programs listen on it at once, and the busy port goes unnoticed. */
        int reuse = 1;
        setsockopt(s_listenSocket, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
#endif

        struct sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // localhost only
        addr.sin_port = htons(PORT);
        ok = bind(s_listenSocket, (struct sockaddr*)&addr, sizeof(addr)) == 0 &&
             listen(s_listenSocket, 8) == 0;
    }
    if (!ok) {
        const char* why = strerror(errno);
        fprintf(stderr, "[Remote] !!! NO CONTROL PORT: cannot listen on 127.0.0.1:%d (%s). "
                        "Another simulator owns it? Set CROSSPAD_REMOTE_PORT. "
                        "This instance cannot be driven.\n", PORT, why);
        printf("[Remote] !!! NO CONTROL PORT on %d (%s)\n", PORT, why);
        if (s_listenSocket != SOCKET_INVALID) CLOSE_SOCKET(s_listenSocket);
        s_listenSocket = SOCKET_INVALID;
        const std::string title = "CrossPad - NO CONTROL PORT (" + std::to_string(PORT) + " busy)";
        lv_sdl_window_set_title(disp, title.c_str());
        return false;
    }

    cursor_init(disp);
    s_running = true;
    s_serverThread = std::thread(accept_loop);
    printf("[Remote] Listening on 127.0.0.1:%d\n", PORT);
    return true;
}

void stop() {
    s_running = false;
    // A client waiting on a queued command answers "stopping" now, not after
    // the full COMMAND_WAIT_MS.
    {
        std::lock_guard<std::mutex> qlock(s_queueMutex);
        while (!s_commandQueue.empty()) {
            auto req = std::move(s_commandQueue.front());
            s_commandQueue.pop();
            { std::lock_guard<std::mutex> lock(req->mutex); }
            req->cv.notify_all();
        }
    }
    if (s_serverThread.joinable()) {
        s_serverThread.join();
    }
    if (s_listenSocket != SOCKET_INVALID) {
        CLOSE_SOCKET(s_listenSocket);
        s_listenSocket = SOCKET_INVALID;
    }
    // client threads see s_running within a second (receive timeout)
    for (int i = 0; i < 300 && s_clients.load() > 0; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    printf("[Remote] Control server stopped\n");
}

void set_kit_loader(void (*loader)(int), bool (*busy)()) {
    s_kitLoader = loader;
    s_kitBusy   = busy;
}

void set_audio_device_ctl(const AudioDeviceCtl& ctl) {
    s_audioCtl = ctl;
}

void process_pending() {
    shot_poll();
    // One request at a time, the queue unlocked while it runs, and a bounded
    // batch per call: a client flooding commands must not hold the LVGL task
    // out of lv_timer_handler.
    for (int handled = 0; handled < 16; handled++) {
        std::shared_ptr<Request> req;
        {
            std::lock_guard<std::mutex> lock(s_queueMutex);
            if (s_commandQueue.empty()) return;
            req = std::move(s_commandQueue.front());
            s_commandQueue.pop();
        }

        {
            std::lock_guard<std::mutex> lock(req->mutex);
            if (req->abandoned) continue;   // the client already got "timeout"
        }

        std::string response;
        try {
            response = dispatch_command(req->line);
        } catch (const std::exception& e) {
            response = error_reply(std::string("exception: ") + e.what());
        } catch (...) {
            response = error_reply("exception");
        }

        {
            std::lock_guard<std::mutex> lock(req->mutex);
            req->response = std::move(response);
            req->done = true;
        }
        req->cv.notify_all();
    }
}

} // namespace remote
