/**
 * @file usb_exit_hint.h
 * @brief How to leave the USB disk, as the USB screen says it
 *        (docs/ui-ja.md): from the inputs whose role is the USB
 *        disk (ButtonRole::UsbDisk) and that work while it is on, in the
 *        settings screen's order. No ESP-IDF (tested on the PC).
 *
 * Working on the USB disk (app_main.cc): the short press of the power key,
 * BOOT and the volume keys (DoRole()), the long press of BOOT, the volume
 * keys and the touch keys under the screen (DoGestureRole()), the touch
 * keys' double tap (HandleBezelKey()). A touch key's single tap does
 * nothing there, so it is left out.
 */

#pragma once

#include <string>

namespace usb_exit_hint {

struct Steps {
    std::string first;  // e.g. "BOOT ボタンを長押しする（2 秒）"; empty: no input leaves the disk
    std::string second; // e.g. "または、音量＋を押す"; empty when there is only one
};

/** @brief With no input for the USB disk: what is left (the power key's 3 s hold). */
inline constexpr const char* kNoInput = "電源ボタンを 3 秒押すと、電源が切れます";

/**
 * @brief The first two ways out from the current device settings.
 * @param hold_seconds The USB disk's long press (2 s, app_main.cc kUsbHoldUs)
 */
Steps Build(int hold_seconds);

} // namespace usb_exit_hint
