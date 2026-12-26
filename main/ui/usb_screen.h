/**
 * @file usb_screen.h
 * @brief The USB disk screen (docs/ui-ja.md): a header with the
 *        battery (as the bookshelf's, no clock), a picture (the device and a
 *        PC, a double arrow between), a status label with a note under it,
 *        what the disk is for, and how to leave it (from the key settings,
 *        app/usb_exit_hint). The status part is drawn again alone when the
 *        state changes (StatusRect(), a GL16 area update).
 */

#pragma once

#include <cstdint>
#include <string>

#include "canvas.h"

namespace ui {

/** @brief What the USB disk is doing, as the screen says it (app_main.cc maps the vendor's UiHint). */
enum class UsbStatus : uint8_t {
    Preparing,      // Switching, Enabling
    Connected,      // on, and a PC has set the disk up and the bus runs (tud_mounted(), not tud_suspended())
    Waiting,        // on, no PC using it (not set up yet, or the cable out: the bus suspended)
    Stopping,       // Disabling
    CardBusy,       // HostBusy: the card could not change hands (in use)
    StartFailed,    // EnableFailed
    StopFailed,     // DisableFailed
    NoCard,         // NoSdCard
    FormatRequired, // FormatRequired
    Count
};

/** @brief The label's text (large font). */
const char* UsbStatusLabel(UsbStatus status);

/** @brief The line under it (small font; "" when none). */
const char* UsbStatusNote(UsbStatus status);

/** @brief Whether the USB disk did not start for this (the screen stays a moment, then the bookshelf). */
bool UsbStatusIsStartFailure(UsbStatus status);

struct UsbScreenData {
    int battery = -1;       // level %, -1 unknown
    bool charging = false;
    UsbStatus status = UsbStatus::Preparing;
    std::string exit_first;  // usb_exit_hint::Steps; empty: no input leaves the disk
    std::string exit_second;
};

/** @brief The whole screen. */
void DrawUsbScreen(Canvas& canvas, const UsbScreenData& data);

/** @brief The status label and its note (for an area update). */
Rect UsbStatusRect();

/** @brief Only the status part, inside UsbStatusRect(). */
void DrawUsbStatus(Canvas& canvas, UsbStatus status);

} // namespace ui
