#include "hal.h"
#ifndef __EMSCRIPTEN__
#include "app_icon.h"
#endif

#include <SDL.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef __APPLE__
#include <pthread.h>
#include <signal.h>
#endif

#include "lvgl/src/display/lv_display_private.h"   /* flush_cb */
#ifdef __APPLE__
#include "lvgl/src/misc/lv_timer_private.h"       /* timer_cb */
#endif

/* macOS: the LVGL task is the main thread (Cocoa's), and the FreeRTOS port
 * ticks by a SIGALRM to the running task's thread, 1000 a second, parking it
 * inside the handler when another task is due. AppKit waits in libdispatch
 * handshakes inside its event pump (an App Nap assertion as the window is
 * shown, a Space's transition for fullscreen); a tick landing in one of them
 * leaves the wait asleep for good: the window black or frozen at the splash,
 * the LVGL task never back. Everything that pumps Cocoa runs with the tick
 * held off; it is taken when the call returns. */
#ifdef __APPLE__
static sigset_t tick_hold(void)
{
  sigset_t tick, old;
  sigemptyset(&tick);
  sigaddset(&tick, SIGALRM);
  pthread_sigmask(SIG_BLOCK, &tick, &old);
  return old;
}
static void tick_release(sigset_t old) { pthread_sigmask(SIG_SETMASK, &old, NULL); }
#endif

static int set_fullscreen(SDL_Window * win, Uint32 flags)
{
#ifdef __APPLE__
  const sigset_t old = tick_hold();
  const int r = SDL_SetWindowFullscreen(win, flags);
  tick_release(old);
  return r;
#else
  return SDL_SetWindowFullscreen(win, flags);
#endif
}

#ifdef __APPLE__
/* LVGL's SDL driver pumps the events from a timer of its own. */
static lv_timer_cb_t s_sdl_events;

static void sdl_events_held(lv_timer_t * t)
{
  const sigset_t old = tick_hold();
  s_sdl_events(t);
  tick_release(old);
}

/* The driver's timer is the one lv_sdl_window_create() made that is not the
 * display's refresh timer. */
static void hold_tick_in_sdl_events(lv_display_t * disp, lv_timer_t * before)
{
  for (lv_timer_t * t = lv_timer_get_next(NULL); t && t != before; t = lv_timer_get_next(t)) {
    if (t == disp->refr_timer) continue;
    s_sdl_events = t->timer_cb;
    lv_timer_set_cb(t, sdl_events_held);
    return;
  }
}
#endif

static lv_indev_t * s_encoder = NULL;
static lv_indev_t * s_mouse = NULL;
static lv_display_t * s_disp = NULL;

#ifdef CROSSPAD_PLATFORM_START
/* Defined by one of CROSSPAD_EXTRA_SOURCES (CMakeLists.txt). */
extern void crosspad_platform_start(lv_display_t * disp);
#endif

#ifdef __APPLE__
/* A window of real pixels on a Retina screen: without the flag macOS draws it
 * at half of them and scales up. LVGL's SDL driver passes no flags, so it is
 * compiled with SDL_CreateWindow renamed to this (CMakeLists.txt). The window
 * and the mouse stay in points; the renderer's output is what has the pixels. */
SDL_Window * cp_sdl_create_window(const char * title, int x, int y, int w, int h, Uint32 flags)
{
  return SDL_CreateWindow(title, x, y, w, h, flags | SDL_WINDOW_ALLOW_HIGHDPI);
}
#endif

/* The mouse as the board's touch panel. Not LVGL's lv_sdl_mouse: its event
 * handler finds its indev by comparing read_cb against its own, so the
 * moment crosspad-gui's touch_gesture wraps read_cb -- as it does the panel's
 * on the board -- the mouse stops reaching LVGL at all. This one is fed from
 * an SDL event watch, which sees real mouse events when they are pumped and
 * the control port's SDL_PushEvent ones as they are pushed, and reads in
 * LVGL's event mode, one read per event, like the driver it replaces. */
static struct {
  int32_t x, y;
  bool down;
} s_touch;

static void touch_read(lv_indev_t * indev, lv_indev_data_t * data)
{
  (void)indev;
  data->point.x = s_touch.x;
  data->point.y = s_touch.y;
  data->state = s_touch.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

#ifdef _WIN32
/* Windows paths on every drive. LVGL takes the letter off a path and has one
 * driver, for 'C', which then opens the rest on the current drive: here every
 * letter but 'A' (LVGL's stdio driver) has one that puts it back. */
static void * (*s_open)(lv_fs_drv_t *, const char *, lv_fs_mode_t);

static void * open_on_drive(lv_fs_drv_t * drv, const char * path, lv_fs_mode_t mode)
{
  char full[1024];
  lv_snprintf(full, sizeof full, "%c:%s", drv->letter, path);
  return s_open(drv, full, mode);
}

static void every_drive(void)
{
  static lv_fs_drv_t drives[26];
  lv_fs_drv_t * c = lv_fs_get_drv('C');
  if (!c || s_open) return;
  s_open = c->open_cb;
  c->open_cb = open_on_drive;
  for (char letter = 'B'; letter <= 'Z'; letter++) {
    if (letter == 'C') continue;
    lv_fs_drv_t * d = &drives[letter - 'A'];
    *d = *c;
    d->letter = letter;
    lv_fs_drv_register(d);
  }
}
#endif

static bool s_ignore_pointer;
void sdl_hal_ignore_pointer(void) { s_ignore_pointer = true; }

static int touch_watch(void * user, SDL_Event * e)
{
  (void)user;
  if (!s_mouse || !s_disp || s_ignore_pointer) return 0;
  /* An event watch runs on whichever thread pushes the event -- SDL's own
   * signal and hotplug paths included -- so nothing of LVGL is touched for an
   * event this driver does not take. The ones it takes come from the LVGL
   * thread: SDL_PollEvent() in the SDL driver's timer, and the control
   * port's SDL_PushEvent() inside remote::process_pending(). */
  if (e->type != SDL_MOUSEBUTTONDOWN && e->type != SDL_MOUSEBUTTONUP &&
      e->type != SDL_MOUSEMOTION && e->type != SDL_WINDOWEVENT) return 0;
#ifdef __EMSCRIPTEN__
  /* In the browser the page's canvas is the one window, so every event is this one's. */
  const Uint32 win = e->type == SDL_WINDOWEVENT ? e->window.windowID
                   : e->type == SDL_MOUSEMOTION ? e->motion.windowID : e->button.windowID;
#else
  const Uint32 win = SDL_GetWindowID(sdl_hal_window(s_disp));
#endif
  const float zoom = lv_sdl_window_get_zoom(s_disp);
  switch (e->type) {
    case SDL_MOUSEBUTTONDOWN:
      if (e->button.windowID != win || e->button.button != SDL_BUTTON_LEFT) return 0;
      s_touch.x = (int32_t)(e->button.x / zoom);
      s_touch.y = (int32_t)(e->button.y / zoom);
      s_touch.down = true;
      break;
    case SDL_MOUSEBUTTONUP:
      if (e->button.windowID != win || e->button.button != SDL_BUTTON_LEFT) return 0;
      s_touch.down = false;
      break;
    case SDL_MOUSEMOTION:
      if (e->motion.windowID != win) return 0;
      s_touch.x = (int32_t)(e->motion.x / zoom);
      s_touch.y = (int32_t)(e->motion.y / zoom);
      break;
    case SDL_WINDOWEVENT:
      if (e->window.windowID != win || e->window.event != SDL_WINDOWEVENT_LEAVE) return 0;
      s_touch.down = false;
      break;
    default:
      return 0;
  }
  lv_indev_read(s_mouse);
  return 0;
}

lv_indev_t * sdl_hal_get_encoder(void)
{
  return s_encoder;
}

struct SDL_Window * sdl_hal_window(lv_display_t * disp)
{
#if LVGL_VERSION_MAJOR == 9 && LVGL_VERSION_MINOR < 4
  return SDL_RenderGetWindow((SDL_Renderer *)lv_sdl_window_get_renderer(disp));
#else
  return lv_sdl_window_get_window(disp);
#endif
}

lv_indev_t * sdl_hal_get_mouse(void)
{
  return s_mouse;
}

#ifndef __EMSCRIPTEN__
/* The pointer is the system's own. Over a fullscreen panel it leaves the
 * picture after a rest, and comes back with the first movement. */
#define CURSOR_REST_MS 3000
static Uint32 s_moved_at;

static int cursor_watch(void * user, SDL_Event * e)
{
  (void)user;
  if ((e->type == SDL_MOUSEMOTION && e->motion.which != CROSSPAD_REMOTE_MOUSE_ID &&
       (e->motion.xrel || e->motion.yrel)) ||
      (e->type == SDL_MOUSEBUTTONDOWN && e->button.which != CROSSPAD_REMOTE_MOUSE_ID)) {
    s_moved_at = SDL_GetTicks();
    if (SDL_ShowCursor(SDL_QUERY) == SDL_DISABLE) SDL_ShowCursor(SDL_ENABLE);
  }
  return 0;
}

static void cursor_rest_cb(lv_timer_t * t)
{
  SDL_Window * win = sdl_hal_window((lv_display_t *)lv_timer_get_user_data(t));
  /* A window's pointer stays; only a fullscreen panel's rests. */
  if (!win || !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)) return;
  if (SDL_GetTicks() - s_moved_at > CURSOR_REST_MS && SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE)
    SDL_ShowCursor(SDL_DISABLE);
}

static void cursor_auto_hide(lv_display_t * disp)
{
  s_moved_at = SDL_GetTicks();
  SDL_AddEventWatch(cursor_watch, NULL);
  lv_timer_create(cursor_rest_cb, 250, disp);
}
#else
static void cursor_auto_hide(lv_display_t * disp) { (void)disp; }
#endif

/* How many times its pixels a window holding a w x h picture is to be.
 * Windows with the process DPI aware (crosspad.manifest) sizes windows in real
 * pixels, so the monitor's scaling is applied here; the other desktops size in
 * the scaled units already. Never larger than the screen has room for, title
 * bar included (a 1080p laptop at 150 %, a 768-line screen, a 13" MacBook).
 * Only on a desktop: a test's dummy screen and a page's canvas stay as asked. */
static float window_zoom(SDL_Window * win, int32_t w, int32_t h)
{
  const char * driver = SDL_GetCurrentVideoDriver();
  const bool windows = driver && SDL_strcmp(driver, "windows") == 0;
  if (!driver || (!windows && SDL_strcmp(driver, "cocoa") != 0 && SDL_strcmp(driver, "x11") != 0
                  && SDL_strcmp(driver, "wayland") != 0))
    return 1.0f;
  const int display = SDL_GetWindowDisplayIndex(win);
  float zoom = 1.0f, dpi = 0.0f;
  if (windows && SDL_GetDisplayDPI(display, NULL, &dpi, NULL) == 0 && dpi > 96.0f) zoom = dpi / 96.0f;
  SDL_Rect room;
  if (SDL_GetDisplayUsableBounds(display, &room) == 0) {
    const float fit_w = (float)room.w / (float)w;
    const float fit_h = ((float)room.h - 32.0f * zoom) / (float)h;
    if (fit_w < zoom) zoom = fit_w;
    if (fit_h < zoom) zoom = fit_h;
  }
  return zoom < 0.5f ? 0.5f : zoom;
}

/* In the screen's free area: SDL's "centred" counts the taskbar's strip too,
 * and a window that fills the rest would reach under it. */
static void center(SDL_Window * win)
{
  SDL_Rect room;
  if (SDL_GetDisplayUsableBounds(SDL_GetWindowDisplayIndex(win), &room) != 0) return;
  int w = 0, h = 0, top = 0;
  SDL_GetWindowSize(win, &w, &h);
  SDL_GetWindowBordersSize(win, &top, NULL, NULL, NULL);
  const int y = room.y + top + (room.h - top - h) / 2;
  SDL_SetWindowPosition(win, room.x + (room.w - w) / 2, y > room.y + top ? y : room.y + top);
}

/* What LVGL's SDL driver is not to see. The window's close: it would take the
 * display and LVGL down under the screens. The window's RESIZED event, once
 * the size is ours: it takes that as a new display resolution (window size /
 * zoom), but fullscreen keeps the LCD's and lets the renderer's logical size
 * scale it, and a hi-res window follows its size itself (hires/PcHires.cpp).
 * Files dropped on the window (DropFiles.cpp), and the arrow keys and Enter,
 * which become the encoder's events (encoder.cpp). */
static void (*s_on_quit)(void) = NULL;
static bool s_size_is_ours = false;

static int driver_filter(void * user, SDL_Event * e)
{
  (void)user;
  if (e->type == SDL_QUIT || (e->type == SDL_WINDOWEVENT && e->window.event == SDL_WINDOWEVENT_CLOSE)) {
    if (s_on_quit) s_on_quit();
    return 0;
  }
  if (s_size_is_ours && e->type == SDL_WINDOWEVENT && e->window.event == SDL_WINDOWEVENT_RESIZED)
    return 0;
#ifndef __EMSCRIPTEN__
  if (!sdl_drop_filter(e)) return 0;
#endif
  return sdl_encoder_key_filter(e);
}

void sdl_hal_on_quit(void (*quit)(void))
{
  s_on_quit = quit;
  SDL_SetEventFilter(driver_filter, NULL);
}

static float s_fit_dpi;   /* the monitor's, as the window's zoom was chosen for */

static float monitor_dpi(SDL_Window * win)
{
  float dpi = 0.0f;
  SDL_GetDisplayDPI(SDL_GetWindowDisplayIndex(win), NULL, &dpi, NULL);
  return dpi;
}

static void zoom_to_monitor(lv_display_t * disp, SDL_Window * win)
{
  const float zoom = window_zoom(win, lv_display_get_horizontal_resolution(disp),
                                 lv_display_get_vertical_resolution(disp));
  s_fit_dpi = monitor_dpi(win);
  if (zoom == lv_sdl_window_get_zoom(disp)) return;
  /* Smooth between whole multiples; nearest keeps a whole one exact. */
  SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, zoom != (float)(int)zoom ? "linear" : "nearest");
  lv_sdl_window_set_zoom(disp, zoom);
  /* The zoom made new buffers and drew nothing in them: LVGL's driver goes on
   * showing the freed one at the next expose unless a frame is drawn now. */
  lv_obj_invalidate(lv_display_get_screen_active(disp));
  lv_refr_now(disp);
}

/* Dragged to a monitor of another scaling, or the scaling set anew: zoomed for
 * it once the button is up, where it was put but inside that screen. */
static void refit_cb(lv_timer_t * t)
{
  lv_display_t * disp = (lv_display_t *)lv_timer_get_user_data(t);
  SDL_Window * win = sdl_hal_window(disp);
  SDL_Rect room;
  if (!win || monitor_dpi(win) == s_fit_dpi || (SDL_GetGlobalMouseState(NULL, NULL) & SDL_BUTTON_LMASK)) return;
  zoom_to_monitor(disp, win);
  if (SDL_GetDisplayUsableBounds(SDL_GetWindowDisplayIndex(win), &room) != 0) return;
  int x = 0, y = 0, w = 0, h = 0, top = 0;
  SDL_GetWindowPosition(win, &x, &y);
  SDL_GetWindowSize(win, &w, &h);
  SDL_GetWindowBordersSize(win, &top, NULL, NULL, NULL);
  x = SDL_max(room.x, SDL_min(x, room.x + room.w - w));
  y = SDL_max(room.y + top, SDL_min(y, room.y + room.h - h));
  SDL_SetWindowPosition(win, x, y);
}

void sdl_hal_fit_window(lv_display_t * disp)
{
  SDL_Window * win = sdl_hal_window(disp);
  if (!win) return;
  zoom_to_monitor(disp, win);
  if (lv_sdl_window_get_zoom(disp) != 1.0f) center(win);
  const char * driver = SDL_GetCurrentVideoDriver();
  if (driver && SDL_strcmp(driver, "windows") == 0) lv_timer_create(refit_cb, 500, disp);
}

void sdl_hal_fullscreen(lv_display_t * disp)
{
  SDL_Window * win = sdl_hal_window(disp);
  SDL_Renderer * ren = (SDL_Renderer *)lv_sdl_window_get_renderer(disp);
  if (!win || !ren) return;
  s_size_is_ours = true;
  /* The renderer letterboxes the texture and maps mouse events back into
   * the display's coordinates (its own event watch runs before touch_watch). */
  SDL_RenderSetLogicalSize(ren, lv_display_get_horizontal_resolution(disp),
                           lv_display_get_vertical_resolution(disp));
  /* Whole multiples only: every LCD pixel the same square, no smearing. */
  SDL_RenderSetIntegerScale(ren, SDL_TRUE);
  set_fullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP);
  cursor_auto_hide(disp);
}

void sdl_hal_hires(lv_display_t * disp, bool fullscreen, bool force_4x3)
{
  SDL_Window * win = sdl_hal_window(disp);
  SDL_Renderer * ren = (SDL_Renderer *)lv_sdl_window_get_renderer(disp);
  if (!win || !ren) return;
  lv_sdl_window_set_resizeable(disp, true);
  SDL_SetWindowMinimumSize(win, 320, 240);   /* the UI is never drawn below scale 1 */
  s_size_is_ours = true;
  cursor_auto_hide(disp);
  if (!fullscreen) {
    const float zoom = window_zoom(win, lv_display_get_horizontal_resolution(disp),
                                   lv_display_get_vertical_resolution(disp));
    if (zoom != 1.0f) {
      /* The display follows the window's size (hires/PcHires.cpp). */
      SDL_SetWindowSize(win, (int)(lv_display_get_horizontal_resolution(disp) * zoom),
                        (int)(lv_display_get_vertical_resolution(disp) * zoom));
      center(win);
    }
    return;
  }
  SDL_DisplayMode mode;
  if (SDL_GetDesktopDisplayMode(SDL_GetWindowDisplayIndex(win), &mode) != 0) return;
  int32_t w = mode.w, h = mode.h;
  if (force_4x3 && w * 3 > h * 4) w = h * 4 / 3;
  SDL_RenderSetLogicalSize(ren, w, h);   /* one to one; it adds the 4:3 bars */
  set_fullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP);
  lv_display_set_resolution(disp, w, h);
}

void sdl_hal_hires_fullscreen(lv_display_t * disp, bool on)
{
  SDL_Window * win = sdl_hal_window(disp);
  if (!win) return;
  set_fullscreen(win, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
  if (!on) SDL_ShowCursor(SDL_ENABLE);
}

#ifndef __EMSCRIPTEN__
static void set_window_icon(lv_display_t * disp)
{
  SDL_Surface * icon = SDL_CreateRGBSurfaceWithFormatFrom(
      (void *)app_icon_argb, APP_ICON_SIZE, APP_ICON_SIZE, 32, APP_ICON_SIZE * 4,
      SDL_PIXELFORMAT_ARGB8888);
  if (!icon) return;
  SDL_SetWindowIcon(sdl_hal_window(disp), icon);
  SDL_FreeSurface(icon);
}
#endif

/* LVGL's SDL driver sends the whole window to the renderer for every frame,
 * and blends it: in a virtual machine or on a computer without a GPU that is
 * most of the simulator's CPU. This sends the areas that changed and copies.
 * The driver still draws the first frame of every buffer (the display's size
 * changed), which is how it learns what to show when the window is uncovered. */
#if !defined(__EMSCRIPTEN__) && !LV_USE_DRAW_SDL && !LV_SDL_USE_EGL
#define FLUSH_CHANGED_AREAS 1
static lv_display_flush_cb_t s_driver_flush;
static SDL_Texture * s_texture;
static uint8_t * s_shown;   /* the buffer the driver knows of */

static void flush(lv_display_t * disp, const lv_area_t * area, uint8_t * fb)
{
  SDL_Renderer * ren = (SDL_Renderer *)lv_sdl_window_get_renderer(disp);
  if (fb != s_shown) {
    if (s_texture) { SDL_DestroyTexture(s_texture); s_texture = NULL; }
    if (lv_display_flush_is_last(disp)) s_shown = fb;
    s_driver_flush(disp, area, fb);
    return;
  }
  const int32_t w = lv_display_get_horizontal_resolution(disp);
  const int32_t h = lv_display_get_vertical_resolution(disp);
  const int stride = (int)lv_draw_buf_width_to_stride((uint32_t)w, lv_display_get_color_format(disp));
  SDL_Rect r = { area->x1, area->y1, lv_area_get_width(area), lv_area_get_height(area) };
  if (!s_texture) {
    s_texture = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STATIC, w, h);
    SDL_SetTextureBlendMode(s_texture, SDL_BLENDMODE_NONE);
    r = (SDL_Rect){ 0, 0, w, h };
  }
  SDL_UpdateTexture(s_texture, &r, fb + r.y * stride + r.x * 4, stride);
  if (lv_display_flush_is_last(disp)) {
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, s_texture, NULL, NULL);
    SDL_RenderPresent(ren);
  }
  lv_display_flush_ready(disp);
}
#endif

lv_display_t * sdl_hal_init(int32_t w, int32_t h)
{
#ifdef _WIN32
  every_drive();
#endif

  lv_group_set_default(lv_group_create());

#ifndef __EMSCRIPTEN__
  /* What the desktop knows the program by, before SDL_Init() (in the window's
   * creation): the class CrossPad.desktop names, for every binary of a
   * firmware kit too. A person's own settings in the environment stay. */
  SDL_setenv("SDL_VIDEO_X11_WMCLASS", "CrossPad", 0);
  SDL_setenv("SDL_VIDEO_WAYLAND_WMCLASS", "CrossPad", 0);
  SDL_SetHint(SDL_HINT_APP_NAME, "CrossPad");
  /* The compositor keeps drawing under and over the fullscreen panel: the
   * overview, the switcher and the dock behave as with any other window. */
  SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");
  /* A fullscreen panel stays on its monitor when another window is used. */
  SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
#endif

#ifdef __APPLE__
  lv_timer_t * const before = lv_timer_get_next(NULL);
  const sigset_t held = tick_hold();   /* it shows the window and pumps once */
  lv_display_t * disp = lv_sdl_window_create(w, h);
  tick_release(held);
  if (disp) hold_tick_in_sdl_events(disp, before);
#else
  lv_display_t * disp = lv_sdl_window_create(w, h);
#endif
  if (!disp) {
    fprintf(stderr, "CrossPad has no window: %s\n", SDL_GetError());
    exit(1);
  }
#ifndef __EMSCRIPTEN__
  set_window_icon(disp);
#endif

#ifdef FLUSH_CHANGED_AREAS
  s_driver_flush = disp->flush_cb;
  lv_display_set_flush_cb(disp, flush);
#endif

  s_disp = disp;
  lv_indev_t * mouse = lv_indev_create();
  lv_indev_set_type(mouse, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(mouse, touch_read);
  lv_indev_set_mode(mouse, LV_INDEV_MODE_EVENT);
  s_mouse = mouse;
  SDL_AddEventWatch(touch_watch, NULL);
  lv_indev_set_group(mouse, lv_group_get_default());
  lv_indev_set_display(mouse, disp);
  lv_display_set_default(disp);
  /* The rotary encoder. Left without a group on purpose: crosspad-gui hands it
   * one per screen and window (components/nav_group.h). */
  s_encoder = sdl_encoder_create(disp);

  lv_indev_t * kb = lv_sdl_keyboard_create();
  lv_indev_set_display(kb, disp);
  lv_indev_set_group(kb, lv_group_get_default());

#ifdef CROSSPAD_PLATFORM_START
  crosspad_platform_start(disp);
#endif

  return disp;
}
