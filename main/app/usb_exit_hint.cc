/**
 * @file usb_exit_hint.cc
 * @brief How to leave the USB disk (see usb_exit_hint.h).
 */

#include "usb_exit_hint.h"

#include "device_settings.h"

#include <cstdio>

namespace usb_exit_hint {

namespace {

namespace ds = device_settings;

enum class Kind : uint8_t { Press, Hold, DoubleTap };

struct Input {
    ds::Setting setting;
    const char* name; // as the settings screen calls the key
    Kind kind;
};

// The settings screen's order (ui/settings_screen.cc, the 操作 tab), the
// inputs that work on the USB disk only.
constexpr Input kInputs[] = {
    {ds::Setting::RoleBoot, "BOOT ボタン", Kind::Press},
    {ds::Setting::RoleVolumeUp, "音量＋", Kind::Press},
    {ds::Setting::RoleVolumeDown, "音量－", Kind::Press},
    {ds::Setting::PowerShort, "電源ボタン", Kind::Press},
    {ds::Setting::LongBoot, "BOOT ボタン", Kind::Hold},
    {ds::Setting::LongVolumeUp, "音量＋", Kind::Hold},
    {ds::Setting::LongVolumeDown, "音量－", Kind::Hold},
    {ds::Setting::LongTouchHome, "画面下の HOME", Kind::Hold},
    {ds::Setting::LongTouchPrev, "画面下の PREV", Kind::Hold},
    {ds::Setting::LongTouchNext, "画面下の NEXT", Kind::Hold},
    {ds::Setting::DoubleTouchHome, "画面下の HOME", Kind::DoubleTap},
    {ds::Setting::DoubleTouchPrev, "画面下の PREV", Kind::DoubleTap},
    {ds::Setting::DoubleTouchNext, "画面下の NEXT", Kind::DoubleTap},
};

std::string Text(const Input& input, int hold_seconds) {
    // A name ending in Latin letters takes a space before を ("画面下の HOME を").
    const std::string name = input.name;
    const char last = name.empty() ? '\0' : name.back();
    const char* gap = (last >= 'A' && last <= 'Z') || (last >= 'a' && last <= 'z') ? " " : "";
    char text[96];
    switch (input.kind) {
        case Kind::Press:
            std::snprintf(text, sizeof(text), "%s%sを押す", input.name, gap);
            break;
        case Kind::Hold:
            std::snprintf(text, sizeof(text), "%s%sを長押しする（%d 秒）", input.name, gap, hold_seconds);
            break;
        default:
            std::snprintf(text, sizeof(text), "%s%sをダブルタップする", input.name, gap);
            break;
    }
    return text;
}

} // namespace

Steps Build(int hold_seconds) {
    Steps steps;
    for (const Input& input : kInputs) {
        if (ds::Role(input.setting) != ds::ButtonRole::UsbDisk) continue;
        if (steps.first.empty()) {
            steps.first = Text(input, hold_seconds);
        } else {
            steps.second = "または、" + Text(input, hold_seconds);
            break;
        }
    }
    return steps;
}

} // namespace usb_exit_hint
