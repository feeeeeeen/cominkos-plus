/**
 * @file usb_screen.cc
 * @brief The USB disk screen (see usb_screen.h).
 */

#include "usb_screen.h"

#include "battery_icon.h"
#include "usb_exit_hint.h"

namespace ui {

namespace {

constexpr uint8_t kBlack = 0;
constexpr uint8_t kMuted = 4;  // notes (as the settings screen's)
constexpr uint8_t kLine = 11;  // the divider
constexpr uint8_t kPale = 13;  // the screens in the picture
constexpr uint8_t kWhite = 15;
constexpr auto kLarge = ui_font::Size::Large;
constexpr auto kSmall = ui_font::Size::Small;
constexpr auto kBold = ui_font::Weight::Bold;

constexpr int kHeaderH = 64; // as the bookshelf's
constexpr int kPad = 48;     // text block left and right
// The picture: the device (portrait), the arrows, a PC monitor; 450 px wide.
constexpr int kPicY = 150;
// The status: the label and the note under it.
constexpr int kStatusY = 500;
constexpr int kStatusH = 160;
constexpr int kLabelH = 76;
constexpr int kLabelPadX = 32;
constexpr int kLabelRadius = 18;
constexpr int kNoteY = kStatusY + kLabelH + 20;
constexpr int kNoteH = 40;
// The text below.
constexpr int kTextY = 700;
constexpr int kLineH = 50; // small font lines

struct StatusText {
    const char* label;
    const char* note;
    bool alert; // a failure: the label drawn black with white text
};

// The vendor worker's states (main/boards/common/storage/usb_virtual_disk.cc,
// read 2026-11-28) for starting, stopping and failures; while it is on, the
// link as TinyUSB sees it (app_main.cc: the vendor's "PC attached / detached"
// never changes on this board, no VBUS is watched). Leaving does not ask the
// PC: ejecting first is the user's part (step 1).
constexpr StatusText kTexts[] = {
    {"準備しています…", "", false},
    {"PC と接続しています", "", false},
    {"PC の接続を待っています", "USB ケーブルで PC につないでください", false},
    {"終了しています…", "", false},
    {"SD カードが使用中です", "少し待ってから、もう一度操作してください", true},
    {"開始できませんでした", "もう一度操作してください", true},
    {"終了できませんでした", "もう一度操作してください", true},
    {"SD カードがありません", "SD カードを入れてから、もう一度操作してください", true},
    {"SD カードを読めません", "PC でフォーマット（FAT32）が必要です", true},
};
static_assert(sizeof(kTexts) / sizeof(kTexts[0]) == static_cast<size_t>(UsbStatus::Count), "a text for each status");

const StatusText& TextOf(UsbStatus status) {
    const int i = static_cast<int>(status);
    return kTexts[i >= 0 && i < static_cast<int>(UsbStatus::Count) ? i : 0];
}

void DrawHeader(Canvas& canvas, const UsbScreenData& data) {
    const int w = canvas.Width();
    canvas.FillRect({0, 0, w, kHeaderH}, kWhite);
    DrawBatteryStatus(canvas, w - 16, 0, kHeaderH, data.battery, data.charging);
    const int title_right = w - 16 - BatteryStatusWidth(data.charging) - 16;
    canvas.DrawTextIn({16, 0, title_right - 16, kHeaderH}, "USB ドライブ", kBlack, Align::Left, kLarge, kBold);
    canvas.FillRect({0, kHeaderH - 2, w, 2}, kBlack);
}

// An arrow along y from x0 to x1 (the head at x1), 6 px thick.
void DrawArrow(Canvas& canvas, int x0, int x1, int y) {
    constexpr int kThick = 6;
    constexpr int kHeadLen = 22;
    constexpr int kHeadHalf = 14;
    const int dir = x1 > x0 ? 1 : -1;
    const int shaft_end = x1 - dir * kHeadLen;
    const int left = dir > 0 ? x0 : shaft_end;
    const int right = dir > 0 ? shaft_end : x0;
    canvas.FillRect({left, y - kThick / 2, right - left, kThick}, kBlack);
    canvas.FillTriangle({shaft_end, y - kHeadHalf}, {shaft_end, y + kHeadHalf}, {x1, y}, kBlack);
}

void DrawPicture(Canvas& canvas) {
    const int x0 = (canvas.Width() - 450) / 2;
    // The device: a portrait reader, its screen pale.
    const Rect device{x0, kPicY, 150, 240};
    canvas.FillRoundRect(device, 20, kWhite);
    canvas.StrokeRoundRect(device, 20, 5, kBlack);
    const Rect device_screen{device.x + 18, device.y + 22, device.w - 36, device.h - 66};
    canvas.FillRect(device_screen, kPale);
    canvas.StrokeRect(device_screen, 2, kBlack);
    canvas.FillRoundRect({device.x + device.w / 2 - 22, device.y + device.h - 30, 44, 8}, 4, kBlack);
    // The arrows: to the PC above, back below.
    const int ax0 = device.x + device.w + 14;
    const int ax1 = ax0 + 72;
    DrawArrow(canvas, ax0, ax1, kPicY + 100);
    DrawArrow(canvas, ax1, ax0, kPicY + 140);
    // The PC: a monitor on a stand.
    const Rect monitor{x0 + 250, kPicY + 30, 200, 140};
    canvas.FillRoundRect(monitor, 12, kWhite);
    canvas.StrokeRoundRect(monitor, 12, 5, kBlack);
    const Rect monitor_screen{monitor.x + 16, monitor.y + 16, monitor.w - 32, monitor.h - 32};
    canvas.FillRect(monitor_screen, kPale);
    canvas.StrokeRect(monitor_screen, 2, kBlack);
    canvas.FillRect({monitor.x + monitor.w / 2 - 12, monitor.y + monitor.h, 24, 36}, kBlack);
    canvas.FillRoundRect({monitor.x + monitor.w / 2 - 60, monitor.y + monitor.h + 36, 120, 12}, 6, kBlack);
}

void DrawSteps(Canvas& canvas, const UsbScreenData& data) {
    const int w = canvas.Width();
    const int text_w = w - 2 * kPad;
    int y = kTextY;
    canvas.DrawTextIn({kPad, y, text_w, kLineH}, "PC から SD カードを読み書きできます。", kBlack, Align::Left, kSmall);
    y += kLineH + 20;
    canvas.FillRect({kPad, y, text_w, 2}, kLine);
    y += 24;
    canvas.DrawTextIn({kPad, y, text_w, 56}, "終わるとき", kBlack, Align::Left, kLarge, kBold);
    y += 64;
    if (data.exit_first.empty()) {
        canvas.DrawTextIn({kPad, y, text_w, kLineH}, usb_exit_hint::kNoInput, kBlack, Align::Left, kSmall);
        return;
    }
    // Numbered; a second way out under the second step's text.
    const int num_w = ui_font::TextWidth("2. ", kSmall);
    canvas.DrawTextIn({kPad, y, num_w, kLineH}, "1.", kBlack, Align::Left, kSmall);
    canvas.DrawTextIn({kPad + num_w, y, text_w - num_w, kLineH}, "PC で「取り出し」をする", kBlack, Align::Left,
                      kSmall);
    y += kLineH;
    canvas.DrawTextIn({kPad, y, num_w, kLineH}, "2.", kBlack, Align::Left, kSmall);
    canvas.DrawTextIn({kPad + num_w, y, text_w - num_w, kLineH}, data.exit_first.c_str(), kBlack, Align::Left,
                      kSmall);
    if (!data.exit_second.empty()) {
        y += kLineH;
        canvas.DrawTextIn({kPad + num_w, y, text_w - num_w, kLineH}, data.exit_second.c_str(), kBlack,
                          Align::Left, kSmall);
    }
}

} // namespace

const char* UsbStatusLabel(UsbStatus status) {
    return TextOf(status).label;
}

const char* UsbStatusNote(UsbStatus status) {
    return TextOf(status).note;
}

bool UsbStatusIsStartFailure(UsbStatus status) {
    return status == UsbStatus::StartFailed || status == UsbStatus::NoCard || status == UsbStatus::FormatRequired ||
           status == UsbStatus::CardBusy;
}

Rect UsbStatusRect() {
    return {16, kStatusY, 684 - 32, kStatusH};
}

void DrawUsbStatus(Canvas& canvas, UsbStatus status) {
    const Rect area = UsbStatusRect();
    canvas.FillRect(area, kWhite);
    const StatusText& text = TextOf(status);
    const int label_w = ui_font::TextWidth(text.label, kLarge) + 2 * kLabelPadX;
    const Rect label{(canvas.Width() - label_w) / 2, kStatusY, label_w, kLabelH};
    if (text.alert) {
        canvas.FillRoundRect(label, kLabelRadius, kBlack);
        canvas.DrawTextIn(label, text.label, kWhite, Align::Center, kLarge);
    } else {
        canvas.FillRoundRect(label, kLabelRadius, kWhite);
        canvas.StrokeRoundRect(label, kLabelRadius, 3, kBlack);
        canvas.DrawTextIn(label, text.label, kBlack, Align::Center, kLarge);
    }
    if (text.note[0] != '\0') {
        canvas.DrawTextIn({area.x, kNoteY, area.w, kNoteH}, text.note, kMuted, Align::Center, kSmall);
    }
}

void DrawUsbScreen(Canvas& canvas, const UsbScreenData& data) {
    canvas.Fill(kWhite);
    DrawHeader(canvas, data);
    DrawPicture(canvas);
    DrawUsbStatus(canvas, data.status);
    DrawSteps(canvas, data);
}

} // namespace ui
