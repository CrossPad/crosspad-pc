#pragma once
/*
 * A native CrossPad app: a library that CrossPad loads while it runs, written
 * against the C++ API of the built-in apps (crosspad-core, crosspad-gui,
 * LVGL). docs/runtime-apps.md tells how to build and install one.
 *
 *     static lv_obj_t* create(lv_obj_t* parent, App* app) { ...; return root; }
 *     static void destroy(lv_obj_t* root) { ...; if (root) lv_obj_delete_async(root); }
 *     CROSSPAD_PLUGIN(create, destroy)
 *     CROSSPAD_PLUGIN(create, destroy, "my-app")     // with a pad logic of that name
 *
 * - Name, icon and place in the launcher come from manifest.json.
 * - create and destroy run on the LVGL thread. destroy gets nullptr when
 *   somebody else has deleted the screen: release what the app owns then.
 * - Any other thread hands its LVGL work over with lv_async_call(), which is
 *   safe there in CrossPad, or crosspad_gui::getGuiPlatform().postToGui().
 * - Everything but the macro is static or in an anonymous namespace: a global
 *   name CrossPad has too is CrossPad's.
 * - The library is never unloaded, so static data stays; a new version is
 *   loaded beside the old one.
 */
#include "lvgl.h"

#include "crosspad-gui/app/App.hpp"
#include "crosspad/app/AppEntry.hpp"
#include "crosspad_plugin_abi.h"

/// (create, destroy) or (create, destroy, pad logic name). Once in the library.
#define CROSSPAD_PLUGIN(...)                                                                 \
    extern "C" const char* crosspad_plugin_abi() { return CROSSPAD_PLUGIN_ABI; }             \
    extern "C" void crosspad_plugin_entry(crosspad::AppEntry* e) {                           \
        const struct {                                                                       \
            lv_obj_t* (*create)(lv_obj_t*, App*);                                            \
            void (*destroy)(lv_obj_t*);                                                      \
            const char* padLogic;                                                            \
        } own = {__VA_ARGS__};                                                               \
        e->createLVGL = own.create;                                                          \
        e->destroyLVGL = own.destroy;                                                        \
        e->padLogic = own.padLogic;                                                          \
    }
