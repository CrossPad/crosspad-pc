/**
 * @file    freertos_main.cpp
 * @brief   CrossPad PC — FreeRTOS entry point.
 *
 * Runs the same CrossPad GUI as main.cpp but under FreeRTOS scheduler.
 */

#ifdef _WIN32
  #include <Windows.h>
#elif !defined(__EMSCRIPTEN__)
  #include "freertos/posix/port_idle.h"
#endif
#include "crosspad_deps.hpp"
#include <SDL.h>
#include "lvgl/lvgl.h"

#include "FreeRTOS.h"
#include "task.h"

#include "hal/hal.h"
#include "stm32_emu/Stm32EmuWindow.hpp"
#include "crosspad_app.hpp"
#ifdef CROSSPAD_HIRES
#include "hires/PcHires.hpp"
#endif
#ifndef __EMSCRIPTEN__
#include "fw/PcFirmware.hpp"
#include "twin/Follow.hpp"
#include "twin/SimBoard.hpp"
#include "runtime/AppPackage.hpp"
#endif
#include "remote/RemoteControl.hpp"
#include "crosspad-gui/components/touch_gesture.h"
#include "pc_stubs/GuiThread.hpp"
#include "pc_stubs/CrashHandler.hpp"
#include "pc_stubs/ShutdownSignals.hpp"
#include "pc_stubs/pc_platform.h"
#ifdef __APPLE__
#include "freertos/posix_main_thread.h"
#endif

#include "crosspad/app/AppVersions.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <signal.h>
#endif

static TaskHandle_t s_lvglTask = nullptr;

/* ── FreeRTOS hooks (required by kernel config) ───────────────────────── */

extern "C" {

void vApplicationMallocFailedHook(void)
{
    printf("Malloc failed! Available heap: %ld bytes\n", xPortGetFreeHeapSize());
    for (;;);
}

#if defined(__EMSCRIPTEN__)
/* Every task is blocked: hand the CPU back to the page (src/freertos/wasm/port.c). */
void vApplicationIdleHook(void) { vPortWasmIdle(); }
#elif defined(_WIN32)
void vApplicationIdleHook(void) { Sleep(1); }
#else
void vApplicationIdleHook(void) { if (pc_idle_woken() && s_lvglTask) xTaskNotifyGive(s_lvglTask); }
#endif

void vApplicationStackOverflowHook(TaskHandle_t xTask, char* pcTaskName)
{
    printf("Stack overflow in task %s\n", pcTaskName);
    for (;;);
}

void vApplicationTickHook(void) {}

} // extern "C"

/* ── LVGL task ────────────────────────────────────────────────────────── */

// --fullscreen: --lcd, the panel scaled over the whole monitor (hal.h).
// Its display is 16:9, 480x270 unless CROSSPAD_FULLSCREEN_RES=<w>x<h> says
// otherwise: 4x on a 1920x1080 monitor, every pixel a 4x4 square. Settings'
// "force 4:3" makes it the board's 320x240 (4x, 1280x960, bars all round).
static void fullscreen_res(int32_t* w, int32_t* h)
{
    if (crosspad_app_fullscreen_4x3()) {
        *w = Stm32EmuWindow::LCD_W; *h = Stm32EmuWindow::LCD_H;
        return;
    }
    *w = 480; *h = 270;
    const char* env = getenv("CROSSPAD_FULLSCREEN_RES");
    int ew = 0, eh = 0;
    if (env && sscanf(env, "%dx%d", &ew, &eh) == 2 && ew >= 320 && eh >= 240) {
        *w = ew; *h = eh;
    }
}

/* How long the loop may sleep: until LVGL's next timer, and no longer than the
 * window's events may wait. With nobody at the controls and nothing moving
 * they may wait a little longer. */
constexpr uint32_t kEventsMs = 5, kRestEventsMs = 10, kRestAfterMs = 1000;
static uint32_t s_drawnAt = 0;

static uint32_t loop_wait_ms()
{
#ifndef __EMSCRIPTEN__
    if (twin_view::active()) return kEventsMs;   // LVGL's time is the CrossPad's
#endif
    if (lv_tick_elaps(s_drawnAt) > kRestAfterMs &&
        lv_display_get_inactive_time(nullptr) > kRestAfterMs) return kRestEventsMs;
    return LV_CLAMP(1u, lv_timer_get_time_until_next(), kEventsMs);
}

static void lvgl_task(void* pvParameters)
{
    (void)pvParameters;
    printf("Starting LVGL task\n");
#ifdef _WIN32
    // The FreeRTOS port asked for the realtime class, which starves the desktop
    // and, run by an administrator, gets it. Ahead of ordinary programs is
    // enough for the audio; and Windows 11 is not to coarsen the 1 ms timer of
    // a covered or minimised window, which the audio thread paces itself by.
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    PROCESS_POWER_THROTTLING_STATE timer = {PROCESS_POWER_THROTTLING_CURRENT_VERSION,
                                            PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0};
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &timer, sizeof(timer));
#endif
#ifdef __EMSCRIPTEN__
    // The page keeps its keyboard: SDL listens only on its own canvas.
    SDL_SetHint(SDL_HINT_EMSCRIPTEN_KEYBOARD_ELEMENT, "#cpsim-canvas");
#endif
    lv_init();
    pc_gui::bindThread();
    // --lcd: the display is the board's LCD and nothing else (crosspad_app.hpp).
    lv_display_t* disp;
#ifdef CROSSPAD_HIRES
    if (crosspad_app_hires()) {
        // The window's (or the monitor's) own pixels; 1280x720 to start with.
        // A view of a CrossPad starts in its shape.
        disp = sdl_hal_init(twin_view::active() ? 960 : 1280, 720);
        sdl_hal_hires(disp, crosspad_app_fullscreen(), twin_view::active() || crosspad_app_fullscreen_4x3());
        pc_hires_attach(disp);
    } else
#endif
    if (crosspad_app_fullscreen()) {
        int32_t fw, fh;
        fullscreen_res(&fw, &fh);
        disp = sdl_hal_init(fw, fh);
    } else {
        disp = crosspad_app_lcd_only()
            ? sdl_hal_init(Stm32EmuWindow::LCD_W, Stm32EmuWindow::LCD_H)
            : sdl_hal_init(Stm32EmuWindow::WIN_W, Stm32EmuWindow::WIN_H);
    }
    if (crosspad_app_fullscreen()) {
        if (!crosspad_app_hires()) sdl_hal_fullscreen(disp);
    } else if (!crosspad_app_hires()) {
        sdl_hal_fit_window(disp);
    }
    lv_display_add_event_cb(disp, [](lv_event_t*) { s_drawnAt = lv_tick_get(); }, LV_EVENT_RENDER_READY, nullptr);
    crosspad_app_init();
#ifdef __EMSCRIPTEN__
    // The page's side door (src/wasm/wasm_bridge.cpp): its clock, the board's
    // inputs and the LCD out, from the first frame -- the board's splash too.
    remote::start(disp);
#endif

    while (true) {
#ifdef __EMSCRIPTEN__
        crosspad_app_tick();   // the page's input and the board's are wasm_bridge.cpp's
#else
        if (crosspad_app_tick()) {
            sim_board::start();
            if (twin_view::active()) twin_view::attach(disp);

            /* The board's screen-wide swipes (display.h on the firmware), on
             * the mouse. Only inside the drawn panel: a drag across the drawn
             * pads below it is not a back gesture. With --lcd the panel is
             * the display, at its origin. */
            crosspad_gui::SwipeConfig swipe;
            const int32_t lx = crosspad_app_lcd_only() ? 0 : Stm32EmuWindow::LCD_X;
            const int32_t ly = crosspad_app_lcd_only() ? 0 : Stm32EmuWindow::LCD_Y;
            const int32_t lw = crosspad_app_lcd_only()
                ? lv_display_get_horizontal_resolution(disp) : Stm32EmuWindow::LCD_W;
            const int32_t lh = crosspad_app_lcd_only()
                ? lv_display_get_vertical_resolution(disp) : Stm32EmuWindow::LCD_H;
            swipe.area = { lx, ly, lx + lw - 1, ly + lh - 1 };
            crosspad_gui::touch_gesture_attach(sdl_hal_get_mouse(), swipe);

            // Remote control server (TCP localhost:19840, or
            // CROSSPAD_REMOTE_PORT) for MCP integration, once there is a
            // launcher to drive
            if (twin_view::controlPort() && !remote::start(disp)) {
                /* The window title and stderr already say so. A scripted run
                 * that cannot be driven is worth less than none:
                 * CROSSPAD_REMOTE_REQUIRED=1 turns the missing port into exit
                 * code 3. */
                const char* req = getenv("CROSSPAD_REMOTE_REQUIRED");
                if (req && req[0] == '1') {
                    crosspad_app_shutdown();
                    exit(3);
                }
            }
        }
#endif
#ifndef __EMSCRIPTEN__
        twin_view::poll();
#endif
        remote::process_pending();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(loop_wait_ms()));
    }
}

/* ── Main ─────────────────────────────────────────────────────────────── */

int main(int argc, char** argv)
{
#ifdef _WIN32
    // A windowed program starts with no console: run from one, it writes there
    // (output that is redirected or piped already goes where it was told).
    if (!GetStdHandle(STD_OUTPUT_HANDLE) && AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
        SetConsoleOutputCP(CP_UTF8);   // or a path with "Ł" prints as two signs
    }
#else
    // Line by line into a log file too: a hang or a kill keeps what was said.
    setvbuf(stdout, nullptr, _IOLBF, 0);
#endif
    // Report what this build was made of and exit — the simulator's equivalent
    // of the firmware's APP_VERSIONS over CDC, so the app manager can ask both
    // the same question.
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--versions") != 0) continue;
        for (std::size_t v = 0; v < crosspad::appVersionCount(); ++v) {
            const crosspad::AppVersion* av = crosspad::appVersionGet(v);
            if (!av) continue;
            printf("APPVER: %s id=%s commit=%s ref=%s dirty=%d\n",
                   av->component,
                   av->appId && av->appId[0] ? av->appId : "-",
                   av->commit,
                   av->ref && av->ref[0] ? av->ref : "-",
                   av->dirty ? 1 : 0);
        }
        printf("APPVER: end count=%zu\n", crosspad::appVersionCount());
        return 0;
    }

#ifndef __EMSCRIPTEN__
    const int appsDone = pc_apps::runCommandLine(argc, argv);
    if (appsDone >= 0) return appsDone;
#endif

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--lcd") == 0) crosspad_app_set_lcd_only(true);
#ifndef __EMSCRIPTEN__
        if (std::strcmp(argv[i], "--fullscreen") == 0) crosspad_app_set_fullscreen(true);
        if (std::strcmp(argv[i], "--hires") == 0) crosspad_app_set_hires(true);
#endif
    }

#ifndef __EMSCRIPTEN__
    // --follow [port]: a view of a connected CrossPad.
    twin_view::parseArgs(argc, argv);

#ifdef _WIN32
    // Held while running: the installer and the uninstaller see it and ask to
    // close CrossPad, whose files they could not replace (packaging/package.cmake).
    CreateMutexW(nullptr, FALSE, L"CrossPad.Running");
#endif

    // --fw-slot / --recovery: which firmware slot a switch started us in.
    // --boot: the power button -- start the slot that boots, and end here.
    pc_fw::parseArgs(argc, argv);
    if (pc_fw::runBootloader()) return 0;

    // Before the first thread: every thread inherits the mask it leaves.
    pc_install_shutdown_signals();
    pc_install_crash_handler((pc_platform_resolve_profile_dir() + "/crash.log").c_str());
#endif

#ifdef __APPLE__
    cp_main_thread_adopt_next_task();   // Cocoa wants the window on this thread
#endif
    if (xTaskCreate(lvgl_task, "LVGL", 8192, NULL, 1, &s_lvglTask) != pdPASS) {
        printf("Error creating LVGL task\n");
    }

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    // The port ticks by a signal to the running task's thread, 1000 a second,
    // and installs it (with the first task) without SA_RESTART: a read() such
    // a task waits in then fails with EINTR. Libraries are not written for it.
    // PipeWire took its wait for the audio thread as done, and that thread
    // wrote through a pointer on a stack already gone: a crash now and then
    // as the outputs opened.
    struct sigaction tick = {};
    if (sigaction(SIGALRM, nullptr, &tick) == 0) {
        tick.sa_flags |= SA_RESTART;
        sigaction(SIGALRM, &tick, nullptr);
    }
#endif
#ifdef __APPLE__
    cp_main_thread_run();
#else
    vTaskStartScheduler();
#endif
    return 0;
}
