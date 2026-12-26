/**
 * @file lang_config.h
 * @brief Skeleton stand-in for the vendor assets/lang_config.h: only the
 *        USB disk hint strings UsbVirtualDisk::HintText() returns (log only).
 */

#pragma once

namespace Lang {
namespace Strings {
inline constexpr const char* SETTINGS_STORAGE_USB_DISABLED = "USB disk not supported";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_IDLE = "USB disk off";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_SWITCHING = "USB disk switching";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_ENABLING = "USB disk turning on";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_DISABLING = "USB disk turning off";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_HOST = "SD card in use by the PC";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_LOCAL = "USB disk on, waiting for the PC";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_ENABLE_FAIL = "USB disk could not be turned on";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_DISABLE_FAIL = "USB disk could not be turned off";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_NO_SD = "No SD card";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_FORMAT = "SD card needs FAT32";
inline constexpr const char* SETTINGS_STORAGE_USB_HINT_HOST_BUSY = "PC is still using the SD card";
} // namespace Strings
} // namespace Lang
