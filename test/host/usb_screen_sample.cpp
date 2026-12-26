// usb_screen_sample: the USB disk screen (main/ui/usb_screen) in each state,
// and the way out it shows (main/app/usb_exit_hint) for several key
// settings (docs/ui-ja.md).
//
//   usb_screen_sample OUT_PREFIX
//
// Writes OUT_PREFIX_usb_<state>.pgm (one per state) and _usb_*_exit.pgm,
// and checks the exit text, the status area and its redraw.

#include "canvas.h"
#include "device_settings.h"
#include "usb_exit_hint.h"
#include "usb_screen.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace ds = device_settings;

namespace {

constexpr int kW = 684;
constexpr int kH = 1216;
int g_failures = 0;

void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct Frame {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(static_cast<size_t>(kH) / 2 * kW);
    ui::Canvas canvas{bytes.data(), kH, kW};
};

void WritePgm(const ui::Canvas& c, const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        Check(false, ("write " + path).c_str());
        return;
    }
    std::fprintf(f, "P5\n%d %d\n255\n", kW, kH);
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) std::fputc(c.GetPixel(x, y) * 17, f);
    std::fclose(f);
    std::printf("     wrote %s\n", path.c_str());
}

void SetRole(ds::Setting s, ds::ButtonRole r) {
    ds::Set(s, static_cast<uint8_t>(r));
}

ui::UsbScreenData Data(ui::UsbStatus status) {
    ui::UsbScreenData d;
    d.battery = 84;
    d.charging = true;
    d.status = status;
    const usb_exit_hint::Steps steps = usb_exit_hint::Build(2);
    d.exit_first = steps.first;
    d.exit_second = steps.second;
    return d;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: usb_screen_sample OUT_PREFIX\n");
        return 2;
    }
    const std::string out = argv[1];
    using R = ds::ButtonRole;

    // ---- The way out, from the key settings.
    ds::Reset();
    usb_exit_hint::Steps s = usb_exit_hint::Build(2);
    Check(s.first == "BOOT ボタンを長押しする（2 秒）" && s.second.empty(), "default: BOOT held 2 s, one way");
    SetRole(ds::Setting::LongBoot, R::None);
    SetRole(ds::Setting::LongVolumeUp, R::UsbDisk);
    s = usb_exit_hint::Build(2);
    Check(s.first == "音量＋を長押しする（2 秒）" && s.second.empty(), "moved to the VOL+ hold");
    SetRole(ds::Setting::DoubleTouchNext, R::UsbDisk);
    SetRole(ds::Setting::PowerShort, R::UsbDisk);
    s = usb_exit_hint::Build(2);
    Check(s.first == "電源ボタンを押す" && s.second == "または、音量＋を長押しする（2 秒）",
          "two or more: the settings screen's order, the first two (power key press, then VOL+ hold)");
    SetRole(ds::Setting::PowerShort, R::Redraw);
    SetRole(ds::Setting::LongVolumeUp, R::None);
    s = usb_exit_hint::Build(2);
    Check(s.first == "画面下の NEXT をダブルタップする" && s.second.empty(), "a touch key's double tap");
    SetRole(ds::Setting::DoubleTouchNext, R::None);
    SetRole(ds::Setting::RoleTouchHome, R::UsbDisk); // a single tap does nothing on the disk
    s = usb_exit_hint::Build(2);
    Check(s.first.empty() && s.second.empty(), "a touch key's single tap is not a way out: none");
    SetRole(ds::Setting::RoleTouchHome, R::Home);
    SetRole(ds::Setting::RoleBoot, R::UsbDisk);
    SetRole(ds::Setting::LongTouchHome, R::UsbDisk);
    s = usb_exit_hint::Build(2);
    Check(s.first == "BOOT ボタンを押す" && s.second == "または、画面下の HOME を長押しする（2 秒）",
          "BOOT press, then the HOME hold");

    // ---- Each state, with the default way out.
    ds::Reset();
    const char* names[] = {"preparing", "connected", "waiting", "stopping", "card_busy",
                           "start_failed", "stop_failed", "no_card", "format"};
    static_assert(sizeof(names) / sizeof(names[0]) == static_cast<size_t>(ui::UsbStatus::Count), "a name each");
    const ui::Rect area = ui::UsbStatusRect();
    for (int i = 0; i < static_cast<int>(ui::UsbStatus::Count); ++i) {
        const auto status = static_cast<ui::UsbStatus>(i);
        Frame f;
        ui::DrawUsbScreen(f.canvas, Data(status));
        WritePgm(f.canvas, out + "_usb_" + names[i] + ".pgm");
        // The label fits the screen.
        Check(ui_font::TextWidth(ui::UsbStatusLabel(status), ui_font::Size::Large) + 64 <= area.w,
              (std::string("label fits: ") + names[i]).c_str());
        Check(ui_font::TextWidth(ui::UsbStatusNote(status), ui_font::Size::Small) <= area.w,
              (std::string("note fits: ") + names[i]).c_str());
        // Redrawn from another state: the status part alone gives the same screen.
        Frame other;
        ui::DrawUsbScreen(other.canvas, Data(ui::UsbStatus::Preparing));
        ui::DrawUsbStatus(other.canvas, status);
        Check(other.bytes == f.bytes, (std::string("status redrawn alone: ") + names[i]).c_str());
    }
    Check(area.y > 64 + 300 && area.y + area.h < 700, "status area between the picture and the text");

    // ---- The way out in other settings.
    SetRole(ds::Setting::PowerShort, R::UsbDisk);
    {
        Frame f;
        ui::DrawUsbScreen(f.canvas, Data(ui::UsbStatus::Connected));
        WritePgm(f.canvas, out + "_usb_two_exit.pgm");
    }
    ds::Reset();
    SetRole(ds::Setting::LongBoot, R::None);
    {
        Frame f;
        ui::DrawUsbScreen(f.canvas, Data(ui::UsbStatus::Waiting));
        WritePgm(f.canvas, out + "_usb_no_exit.pgm");
    }

    std::printf(g_failures == 0 ? "ALL OK\n" : "FAILED: %d\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
