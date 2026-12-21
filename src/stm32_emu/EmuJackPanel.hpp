#pragma once

/**
 * @file EmuJackPanel.hpp
 * @brief The plugs in the CrossPad's audio, MIDI and USB sockets, for the PC emulator.
 *
 * A connected socket shows its cable, with the level in an audio plug's
 * barrel; an empty one the outline of the plug. The name of the socket and of
 * the device picked for it are on a flag round the cable. A click opens the
 * list of devices (for USB the serial ports: the board's UART).
 *
 * The second USB-C and the I2C socket have no devices to pick. The second USB
 * charges the board, so its cable is in while the computer is on mains; the
 * I2C socket has nothing behind it here and stays empty.
 */

#include "lvgl/lvgl.h"
#include <cstdint>
#include <string>
#include <vector>
#include <functional>

class EmuJackPanel {
public:
    enum JackId : int {
        AUDIO_OUT1 = 0,
        AUDIO_OUT2 = 1,
        AUDIO_IN1  = 2,
        AUDIO_IN2  = 3,
        MIDI_OUT   = 4,
        MIDI_IN    = 5,
        USB        = 6,
        USB2       = 7,
        I2C        = 8,
        JACK_COUNT = 9
    };

    /// Callback: (jackId, deviceIndex) where deviceIndex is index into the
    /// device list set via setDeviceList (0 = "(None)").
    using DeviceSelectedCb = std::function<void(int jackId, unsigned int deviceIndex)>;

    EmuJackPanel() = default;

    /// Build all jack visuals on the emulator screen.
    void create(lv_obj_t* parent);

    /// Update a jack's device-name label.
    void setDeviceName(JackId id, const std::string& name);

    /// Plug a jack's cable in or take it out.
    void setConnected(JackId id, bool connected);

    /// Set stereo audio levels for a jack (used when connected).
    /// Values are int16 amplitude (0-32767). Only meaningful for audio jacks.
    void setLevel(JackId id, int16_t left, int16_t right);

    /// Populate a jack's dropdown device list.
    /// @param devices  List of device names (index 0 should be "(None)")
    /// @param currentIndex  Currently selected index (-1 for none)
    void setDeviceList(JackId id,
                       const std::vector<std::string>& devices,
                       int currentIndex);

    /// Set callback for when user selects a device from a dropdown.
    void setOnDeviceSelected(DeviceSelectedCb cb);

    /// Periodic update (called from Stm32EmuWindow timer).
    void update();

private:
    struct Jack {
        lv_obj_t* cable      = nullptr;   // the plug and its cable, while connected
        lv_obj_t* ghost      = nullptr;   // the plug's outline, while not
        lv_obj_t* vuL        = nullptr;   // level, left and right (audio only)
        lv_obj_t* vuR        = nullptr;
        lv_obj_t* flag       = nullptr;   // the plate behind the text (top wall only)
        lv_obj_t* name       = nullptr;
        lv_obj_t* label      = nullptr;   // the device
        lv_obj_t* hit        = nullptr;   // what is clicked
        lv_obj_t* dropdown   = nullptr;
        bool      connected  = false;
        bool      side       = false;     // on the left wall
        JackId    id         = AUDIO_OUT1;
        int16_t   levelL     = 0;
        int16_t   levelR     = 0;
    };

    Jack jacks_[JACK_COUNT] = {};
    lv_obj_t* parent_ = nullptr;
    DeviceSelectedCb deviceSelectedCb_;

    /// @param at  the socket's middle along its wall, window pixels
    void createJack(lv_obj_t* parent, JackId id, int32_t at, const char* name,
                    const lv_draw_buf_t* cable, const lv_draw_buf_t* ghost);

    void applyConnected(Jack& jack);
    void updateVu(Jack& jack);
    void createDropdown(Jack& jack, lv_obj_t* parent, int32_t at);
    void closeAllDropdowns(int exceptJackId = -1);

    static void onJackClicked(lv_event_t* e);
    static void onDropdownChanged(lv_event_t* e);
    static void onScreenClicked(lv_event_t* e);
    static void onDropdownListCreated(lv_event_t* e);
};
