#pragma once

#include "lvgl/lvgl.h"
#include "DeviceFront.hpp"
#include "front/FrontGeometry.hpp"
#include "EmuJackPanel.hpp"
#include "EmuSdCardSlot.hpp"
#include "KeyboardCapture.hpp"
#include <cstdint>

/**
 * @brief The CrossPad seen from the front, with the LCD in its place.
 *
 * Assembles the device front (DeviceFront), the controls the simulator adds
 * around it (connectors, card slot, keyboard capture) and returns a 320x240
 * container where the LCD GUI should be rendered.
 */
class Stm32EmuWindow {
public:
    Stm32EmuWindow() = default;
    ~Stm32EmuWindow();

    static constexpr int32_t WIN_W = emu_front::WIN_W;
    static constexpr int32_t WIN_H = emu_front::WIN_H;

    /// Where the 320x240 panel sits inside the window, in LVGL coordinates.
    /// The one copy of this geometry: the layout below and the remote-control
    /// server (screenshot crop, click coordinate spaces) both read it here.
    static constexpr int32_t LCD_W = emu_front::LCD_W;
    static constexpr int32_t LCD_H = emu_front::LCD_H;
    static constexpr int32_t LCD_X = emu_front::LCD_X;
    static constexpr int32_t LCD_Y = emu_front::LCD_Y;

    /// Build device body on the active screen. Returns the 320x240 LCD container.
    /// Call after sdl_hal_init(WIN_W, WIN_H) and pc_platform_init(). The body is
    /// built on @p screen (default: the active one); a screen never loaded
    /// keeps it off the display while its parts (jacks, card slot) still work.
    lv_obj_t* init(lv_obj_t* screen = nullptr);

    /// Forward a MIDI CC value to the virtual encoder rotation.
    /// @param value       Current CC value
    /// @param ccRange     Total distinct CC values before wrap (default 31 for range 0-30)
    /// @param stepsPerRev Physical detents per revolution (default 18)
    void handleEncoderCC(uint8_t value, uint8_t ccRange = 31, uint8_t stepsPerRev = 18);

    /// Forward encoder button press/release state.
    void handleEncoderPress(bool pressed);

    /// Forward mouse wheel delta to the virtual encoder rotation.
    /// The knob in the picture turns by @p dy steps of the wheel.
    void turnKnob(int dy) { front_.handleWheelDelta(dy); }

    /// Access the jack panel for wiring device selection callbacks.
    EmuJackPanel& getJackPanel() { return jackPanel_; }

    /// Access keyboard capture for external configuration.
    KeyboardCapture& getKeyboardCapture() { return kbCapture_; }

    /// Access the SD card slot for mount/unmount callbacks.
    EmuSdCardSlot& getSdCardSlot() { return sdCardSlot_; }

private:
    lv_obj_t* screen_       = nullptr;
    lv_obj_t* lcdContainer_ = nullptr;

    DeviceFront    front_;
    EmuJackPanel   jackPanel_;
    EmuSdCardSlot  sdCardSlot_;
    KeyboardCapture kbCapture_;

    lv_obj_t* liveButton_   = nullptr;   ///< shows the connected CrossPad in this window
    lv_obj_t* kbButton_     = nullptr;   ///< 3-state keyboard toggle button
    lv_obj_t* kbIcon_       = nullptr;   ///< keyboard icon label (LV_SYMBOL)
    lv_obj_t* kbModeLabel_  = nullptr;   ///< mode text below icon

    lv_timer_t* updateTimer_ = nullptr;

    void buildLayout();
    lv_obj_t* buildLcdContainer(lv_obj_t* parent);
    void buildLiveButton(lv_obj_t* parent);
    void buildKeyboardButton(lv_obj_t* parent);
    void updateKeyboardButtonVisual();

    static void onUpdateTimer(lv_timer_t* t);
    static void onKbButtonClicked(lv_event_t* e);
};
