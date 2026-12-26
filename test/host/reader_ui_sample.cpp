// reader_ui_sample.exe OUT_PREFIX: the reader's image quality panel
// (main/ui/quality_panel) and page slider (main/ui/page_slider) as the
// firmware draws them, over a stand-in page, full screen (684 x 1216), for
// looking at before writing to the device; and checks of their layout and
// taps.
//
// Writes OUT_PREFIX_<name>.pgm:
//   panel_common     the common settings (no book open)
//   panel_book       a book open, one field its own (thick tile)
//   panel_chips_many value chips of 全体の濃さ (7 values, one row)
//   panel_chips_long value chips of 残像の消去 (long values)
//   slider_first / slider_middle / slider_last
//   zoom             the knob, a tile corner and a chip enlarged 8x
#include "canvas.h"
#include "light_panel.h"
#include "sleep_badge.h"
#include "status_bar.h"
#include "page_slider.h"
#include "quality_panel.h"
#include "reading_settings.h"
#include "ui_font.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace ui {

// Friend of QualityPanel: its layout.
struct QualityPanelTest {
    using Kind = QualityPanel::ItemKind;
    static std::vector<std::pair<Kind, Rect>> Items(const QualityPanel& p) {
        QualityPanel::Layout layout;
        p.BuildLayout(layout);
        std::vector<std::pair<Kind, Rect>> items;
        for (int i = 0; i < layout.item_count; ++i) items.push_back({layout.items[i].kind, layout.items[i].rect});
        return items;
    }
    static Rect First(const QualityPanel& p, Kind kind, int nth = 0) {
        for (const auto& item : Items(p))
            if (item.first == kind && nth-- == 0) return item.second;
        return {};
    }
    static int Count(const QualityPanel& p, Kind kind) {
        int n = 0;
        for (const auto& item : Items(p)) n += item.first == kind;
        return n;
    }
    static bool InsideSheet(const QualityPanel& p) {
        const Rect sheet = p.SheetRect();
        for (const auto& item : Items(p)) {
            const Rect& r = item.second;
            if (r.x < 0 || r.y < sheet.y || r.x + r.w > 684 || r.y + r.h > sheet.y + sheet.h) return false;
        }
        return true;
    }
    static bool NoOverlap(const QualityPanel& p) {
        const auto items = Items(p);
        for (size_t i = 0; i < items.size(); ++i)
            for (size_t j = i + 1; j < items.size(); ++j) {
                const Rect& a = items[i].second;
                const Rect& b = items[j].second;
                if (items[i].first == Kind::Back || items[j].first == Kind::Back) continue; // the header row
                if (a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h) return false;
            }
        return true;
    }
};

}  // namespace ui

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr int kW = 684;
constexpr int kH = 1216;

struct Frame {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(static_cast<size_t>(kH) / 2 * kW);
    ui::Canvas canvas{bytes.data(), kH, kW};
};

// A stand-in comic page: panels with gray tones and lines.
void DrawPage(ui::Canvas& c) {
    c.Fill(15);
    const int cols[3] = {20, 240, 460};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 3; ++col) {
            const ui::Rect r{cols[col], 20 + row * 296, 204, 276};
            c.FillRect(r, static_cast<uint8_t>(4 + (row * 3 + col) % 10));
            for (int y = r.y + 10; y < r.y + r.h; y += 9) c.FillRect({r.x + 6, y, r.w - 12, 2}, 1);
            c.StrokeRect(r, 3, 0);
        }
    }
}

void WritePgm(const ui::Canvas& c, const std::string& path, int w = kW, int h = kH) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        Check(false, ("write " + path).c_str());
        return;
    }
    std::fprintf(f, "P5\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) std::fputc(c.GetPixel(x, y) * 17, f);
    std::fclose(f);
    std::printf("     wrote %s\n", path.c_str());
}

void Shot(const ui::QualityPanel& p, const std::string& path) {
    Frame f;
    DrawPage(f.canvas);
    p.Draw(f.canvas);
    WritePgm(f.canvas, path);
}

void Shot(const ui::PageSlider& s, const std::string& path, ui::Canvas* keep = nullptr) {
    Frame f;
    DrawPage(f.canvas);
    s.Draw(f.canvas);
    WritePgm(f.canvas, path);
    if (keep != nullptr) {
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) keep->SetPixel(x, y, f.canvas.GetPixel(x, y));
    }
}

// Copy the region `r` of `from` into `to` at (x, y), each pixel 8 x 8.
void Zoom(const ui::Canvas& from, const ui::Rect& r, ui::Canvas& to, int x, int y) {
    for (int py = 0; py < r.h; ++py)
        for (int px = 0; px < r.w; ++px) to.FillRect({x + px * 8, y + py * 8, 8, 8}, from.GetPixel(r.x + px, r.y + py));
}

}  // namespace

// ---- Frontlight panel and status bar (docs/ui-ja.md 4., 5.2).

// The light module (main/app/light.cc drives the hardware): values only.
namespace light {
namespace {
bool g_on = true;
int g_brightness = 40;
int g_warmth = 60;
}  // namespace
bool IsOn() { return g_on; }
int Brightness() { return g_brightness; }
int Warmth() { return g_warmth; }
void SetOn(bool on) { g_on = on; }
void SetBrightness(int percent) {
    g_brightness = std::clamp(percent, 1, 100);
    g_on = true;
}
void SetWarmth(int percent) { g_warmth = std::clamp(percent, 0, 100); }
}  // namespace light

namespace {

void LightShot(const ui::LightPanel& p, const std::string& path, Frame* keep = nullptr) {
    Frame f;
    DrawPage(f.canvas);
    p.Draw(f.canvas);
    WritePgm(f.canvas, path);
    if (keep != nullptr) std::copy(f.bytes.begin(), f.bytes.end(), keep->bytes.begin());
}

void StatusShot(const ui::ReadingStatus& s, const ui::StatusBarStyle& style, const std::string& path,
                Frame* keep = nullptr) {
    Frame f;
    DrawPage(f.canvas);
    ui::DrawStatusBar(f.canvas, s, style);
    WritePgm(f.canvas, path);
    if (keep != nullptr) std::copy(f.bytes.begin(), f.bytes.end(), keep->bytes.begin());
}

void LightAndStatus(const std::string& out) {
    using LA = ui::LightPanel::Action;
    ui::LightPanel lp;
    lp.Open({84, false});
    const ui::Rect sheet = lp.SheetRect();
    const ui::Rect controls = lp.ControlsRect();
    std::printf("     light panel: %d px, controls y %d..%d\n", sheet.h, controls.y, controls.y + controls.h);
    Check(sheet.y == 0 && sheet.h <= 345, "light panel about 340 px, from the top edge");
    Check(controls.y >= 64 && controls.y + controls.h <= sheet.h, "controls below the header, inside the sheet");
    Frame light_on;
    LightShot(lp, out + "_light_on.pgm", &light_on);

    // Touch, as before: - / + step by one and repeat while held, the capsule
    // follows the finger, the sun toggles, the refresh button closes cleanly.
    // Row 0 controls at y = 64 + 28 + 4 = 96 .. 176; row 1 at 224 .. 304.
    const int row0 = 136;
    const int row1 = 264;
    Check(lp.TouchDown(60, row0, 0) == LA::Changed && light::Brightness() == 39, "- : one down");
    Check(lp.TouchHeld(60, row0, 100 * 1000) == LA::None, "held: no repeat before 450 ms");
    Check(lp.TouchHeld(60, row0, 460 * 1000) == LA::Changed && light::Brightness() == 38, "held: repeats");
    Check(lp.TouchUp(60, row0, false) == LA::Settled, "lift after steps: settled");
    Check(lp.TouchDown(60, 80, 0) == LA::None, "above the touch band (the caption): nothing");
    lp.TouchUp(60, 80, false);
    Check(lp.TouchDown(60, 96 - 8, 0) == LA::Changed, "the touch band reaches 8 px above the buttons (as before)");
    lp.TouchUp(60, 96 - 8, false);
    // Capsule: x from 24 + 80 + 12 = 116, 352 wide (0 at its left end, 100 at its right end).
    Check(lp.TouchDown(116 + 2, row0, 0) == LA::Changed && light::Brightness() == 1, "capsule left end: 1%");
    Check(lp.TouchHeld(116 + 352 - 1, row0, 0) == LA::Changed && light::Brightness() == 100,
          "drag to the right end: 100%");
    lp.TouchUp(116 + 352 - 1, row0, false);
    Check(lp.TouchDown(116 + 176, row1, 0) == LA::Changed && light::Warmth() == 50, "warmth capsule middle: 50%");
    lp.TouchUp(116 + 176, row1, false);
    Check(lp.TouchDown(640, row0, 0) == LA::None && lp.TouchUp(640, row0, false) == LA::Settled && !light::IsOn(),
          "sun button: light off");
    Check(lp.TouchDown(640, row1, 0) == LA::None && lp.TouchUp(640, row1, false) == LA::Refresh,
          "refresh button: close with a clean redraw");
    Check(lp.TouchDown(342, 600, 0) == LA::None && lp.TouchUp(342, 600, false) == LA::Close, "below the sheet: close");

    // Pictures: off with 0% warmth and charging; 100% on.
    light::SetOn(false);
    light::SetWarmth(0);
    lp.Open({100, true});
    Frame light_off;
    LightShot(lp, out + "_light_off_charging.pgm", &light_off);
    light::SetBrightness(100);
    light::SetWarmth(100);
    lp.Open({5, false});
    LightShot(lp, out + "_light_100.pgm");
    light::SetBrightness(1);
    light::SetWarmth(0);
    lp.Open({-1, false});
    LightShot(lp, out + "_light_min.pgm");

    // Drawing only what moves (DrawControls(), L4): after a whole
    // sheet at one state, the same pixels as a whole sheet at the next, over
    // the whole screen; the light turned on or off by the move too.
    {
        struct State {
            bool on;
            int bright;
            int warm;
        };
        const State kStates[] = {{true, 40, 60}, {true, 41, 60},  {true, 100, 0}, {true, 0, 100}, {false, 0, 100},
                                 {true, 1, 99},  {false, 55, 3}, {false, 56, 3}, {true, 57, 3},  {true, 50, 50}};
        auto set = [](const State& s) {
            light::SetBrightness(s.bright);
            light::SetWarmth(s.warm);
            light::SetOn(s.on);
        };
        bool same = true;
        int checked = 0;
        lp.Open({84, false});
        for (const State& a : kStates) {
            for (const State& b : kStates) {
                Frame moved;
                Frame whole;
                DrawPage(moved.canvas);
                DrawPage(whole.canvas);
                set(a);
                lp.Draw(moved.canvas);
                set(b);
                lp.DrawControls(moved.canvas);
                lp.Draw(whole.canvas);
                ++checked;
                if (moved.bytes != whole.bytes) {
                    same = false;
                    std::printf("  differs: %d/%d/%d -> %d/%d/%d\n", a.on, a.bright, a.warm, b.on, b.bright, b.warm);
                }
            }
        }
        std::printf("     DrawControls checked against Draw: %d moves\n", checked);
        Check(same, "light panel: the moving parts drawn alone give the whole sheet's pixels");
        // Twice in a row (the drag goes on): still the same.
        Frame twice;
        Frame once;
        DrawPage(twice.canvas);
        DrawPage(once.canvas);
        set(kStates[0]);
        lp.Draw(twice.canvas);
        set(kStates[4]);
        lp.DrawControls(twice.canvas);
        set(kStates[5]);
        lp.DrawControls(twice.canvas);
        lp.Draw(once.canvas);
        Check(twice.bytes == once.bytes, "light panel: two moves in a row (off, then on again)");
        // On the PC, only to compare the two (the device is far slower).
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 50; ++i) lp.Draw(once.canvas);
        const auto t1 = std::chrono::steady_clock::now();
        for (int i = 0; i < 50; ++i) {
            set(kStates[i % 2]);
            lp.DrawControls(once.canvas);
        }
        const auto t2 = std::chrono::steady_clock::now();
        std::printf("     light panel on the PC: whole sheet %.2f ms, moving parts %.2f ms\n",
                    std::chrono::duration<double, std::milli>(t1 - t0).count() / 50,
                    std::chrono::duration<double, std::milli>(t2 - t1).count() / 50);
    }

    // ---- Status bar.
    ui::ReadingStatus st;
    st.page = 41;
    st.page_count = 180;
    st.title = "海辺の町の、とても長い題名の物語 特装版 第12巻";
    st.battery = 84;
    st.hour = 21;
    st.minute = 5;
    ui::StatusBarStyle all;
    all.title = true;
    all.clock = true;
    const ui::Rect bottom = ui::StatusBarRect(all);
    std::printf("     status bar: %d px (text 32 + bar)\n", bottom.h);
    Check(bottom.h == 32 + 4 + 4 && bottom.y + bottom.h == kH, "bottom band: 32 px line + medium bar");
    Frame status_all;
    StatusShot(st, all, out + "_status_bottom_all.pgm", &status_all);
    ui::StatusBarStyle top = all;
    top.position = ui::StatusBarStyle::Position::Top;
    top.thickness = 2;
    st.charging = true;
    StatusShot(st, top, out + "_status_top_charging.pgm");
    ui::StatusBarStyle some;
    some.percent = false;
    some.progress = false;
    some.title = false;
    st.charging = false;
    st.battery = -1;
    st.hour = -1; // clock on but never set: nothing
    st.minute = -1;
    some.clock = true;
    Check(ui::StatusBarRect(some).h == 32, "no progress bar: 32 px");
    StatusShot(st, some, out + "_status_bottom_some.pgm");

    // ---- The cover sleep screen's mark (docs/power-ja.md;
    // docs/ui-ja.md 7.: the
    // bottom right corner, the moon and "Sleep" / the power symbol and
    // "Power off", one rectangle for both).
    {
        Frame f;
        DrawPage(f.canvas);
        ui::DrawSleepBadge(f.canvas, ui::SleepMark::Sleep);
        const ui::Rect b = ui::SleepBadgeRect(f.canvas);
        Check(b.x > kW / 2 && b.x + b.w == kW - 28 && b.y + b.h == kH - 28 && b.h == 44,
              "sleep mark: the bottom right corner, 28 px in, 44 px high");
        Check(f.canvas.GetPixel(b.x + 6, b.y + b.h / 2) == 15 && f.canvas.GetPixel(b.x + b.w / 2, b.y + 1) == 0,
              "sleep mark: white inside, black outline");
        Check(b.w == 32 + std::max(ui::SleepMarkLineWidth(ui::SleepMark::Sleep),
                                   ui::SleepMarkLineWidth(ui::SleepMark::PowerOff)),
              "sleep mark: as wide as the wider of the two lines");
        WritePgm(f.canvas, out + "_sleep_cover.pgm");
        // The power-off screen's (docs/power-ja.md):
        // the same rectangle, its own symbol and word.
        Frame off;
        DrawPage(off.canvas);
        ui::DrawSleepBadge(off.canvas, ui::SleepMark::PowerOff);
        bool same_frame = true;
        bool inside_differs = false;
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                const bool differs = off.canvas.GetPixel(x, y) != f.canvas.GetPixel(x, y);
                if (differs && !b.Contains(x, y)) same_frame = false;
                if (differs && b.Contains(x, y)) inside_differs = true;
            }
        }
        Check(same_frame && inside_differs, "power-off mark: in the sleep mark's rectangle, its own symbol and word");
        WritePgm(off.canvas, out + "_poweroff_cover.pgm");

        // The power-off timer over the cover sleep screen:
        // the power-off mark in the sleep mark's own rectangle (the symbol
        // and the word both change). Light sleep: the
        // framebuffer still holds the sleep screen (f). Deep sleep: a new,
        // white framebuffer; the sleep mark drawn into the back buffer (what
        // the panel shows there), the power-off mark into the front one, and an area
        // update drives only the pixels that differ. Both must give the same
        // screen, the cover outside the label untouched.
        // What the panel shows after an area update: the pixels where front
        // and back differ take front's value, the others stay as they were.
        const auto updated = [&](const Frame& front, const Frame& back, int* driven) {
            Frame panel = f;
            panel.canvas = ui::Canvas{panel.bytes.data(), kH, kW};
            *driven = 0;
            for (int y = 0; y < kH; ++y) {
                for (int x = 0; x < kW; ++x) {
                    if (front.canvas.GetPixel(x, y) == back.canvas.GetPixel(x, y)) continue;
                    panel.canvas.SetPixel(x, y, front.canvas.GetPixel(x, y));
                    ++*driven;
                }
            }
            return panel;
        };
        Frame scratch;
        Frame light_front = f;
        light_front.canvas = ui::Canvas{light_front.bytes.data(), kH, kW};
        Frame light_back = f;
        light_back.canvas = ui::Canvas{light_back.bytes.data(), kH, kW};
        const ui::Rect lr = ui::RelabelSleepBadge(light_front.canvas, light_back.canvas, scratch.canvas, ui::SleepMark::PowerOff);
        Frame deep_front;
        Frame deep_back;
        deep_front.canvas.Fill(15);
        deep_back.canvas.Fill(15);
        const ui::Rect dr = ui::RelabelSleepBadge(deep_front.canvas, deep_back.canvas, scratch.canvas, ui::SleepMark::PowerOff);
        int light_driven = 0;
        int deep_driven = 0;
        const Frame light = updated(light_front, light_back, &light_driven);
        const Frame deep = updated(deep_front, deep_back, &deep_driven);
        bool outside_same = true;
        bool in_changed = false;
        for (int y = 0; y < kH; ++y) {
            for (int x = 0; x < kW; ++x) {
                const bool changed = light.canvas.GetPixel(x, y) != f.canvas.GetPixel(x, y);
                if (changed && !b.Contains(x, y)) outside_same = false;
                if (changed && b.Contains(x, y)) in_changed = true;
            }
        }
        Check(lr.x == b.x && lr.y == b.y && lr.w == b.w && lr.h == b.h && dr.x == b.x && dr.w == b.w,
              "timer power-off label: in the sleep label's rectangle");
        Check(outside_same && in_changed, "timer power-off label: only inside the label, the cover around unchanged");
        Check(light.bytes == deep.bytes && light_driven == deep_driven,
              "timer power-off label: after a deep sleep (new framebuffer) as after a light sleep");
        Check(light_driven > 0 && light_driven < b.w * b.h / 2,
              "timer power-off label: only the symbol's and the word's pixels driven");
        // The panel after the relabel is the power-off mark drawn afresh over
        // the same cover: the symbol changed as well as the word.
        Check(light.bytes == off.bytes, "timer power-off label: the panel then shows the power-off mark exactly");
        WritePgm(light.canvas, out + "_poweroff_over_sleep_cover.pgm");
    }

    // ---- Enlarged: the sun on and off, the refresh mark, a step button
    // corner, the capsule's ends, the status bar battery.
    Frame z;
    z.canvas.Fill(15);
    const auto zoom5 = [&z](const ui::Canvas& from, const ui::Rect& r, int x, int y) {
        for (int py = 0; py < r.h; ++py)
            for (int px = 0; px < r.w; ++px)
                z.canvas.FillRect({x + px * 5, y + py * 5, 5, 5}, from.GetPixel(r.x + px, r.y + py));
    };
    // Row 0 button: x = 116 + 352 + 12 + 80 + 20 = 580 .. 660, y 96 .. 176.
    zoom5(light_on.canvas, {590, 106, 60, 60}, 4, 4);            // sun, light on
    zoom5(light_off.canvas, {590, 106, 60, 60}, 344, 4);         // sun, light off
    zoom5(light_on.canvas, {590, 234, 60, 60}, 4, 312);          // refresh mark
    zoom5(light_on.canvas, {22, 94, 30, 30}, 344, 312);          // step button corner
    zoom5(light_on.canvas, {114, 106, 26, 60}, 504, 312);        // capsule left end (lit)
    zoom5(light_off.canvas, {114, 106, 30, 60}, 4, 620);         // capsule left end (off)
    zoom5(light_on.canvas, {248, 106, 32, 60}, 170, 620);        // the value edge in the capsule
    zoom5(status_all.canvas, {kW - 16 - 34, kH - 40, 36, 34}, 344, 620); // status bar battery
    WritePgm(z.canvas, out + "_zoom_light.pgm", 684, 930);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: reader_ui_sample OUT_PREFIX\n");
        return 2;
    }
    const std::string out = argv[1];
    using reading_settings::Field;
    using T = ui::QualityPanelTest;
    using K = T::Kind;
    using A = ui::QualityPanel::Action;
    reading_settings::ResetGlobal();
    reading_settings::ClearOverrides();

    // ---- Quality panel, common settings.
    ui::QualityPanel panel;
    panel.Open({false});
    const ui::Rect sheet = panel.SheetRect();
    std::printf("     panel: %d px (y %d..%d)\n", sheet.h, sheet.y, sheet.y + sheet.h);
    Check(sheet.h <= 240 && sheet.y + sheet.h == kH, "panel about 230 px, on the bottom edge");
    Check(T::Count(panel, K::Tile) == 10 && T::Count(panel, K::Reset) == 0, "10 tiles, no book buttons");
    Check(T::InsideSheet(panel) && T::NoOverlap(panel), "tiles inside the sheet, apart");
    // Every field name and value fits its tile in the small font (no cutting).
    bool fits = true;
    for (int i = 0; i < 10; ++i) {
        const ui::Rect r = T::First(panel, K::Tile, i);
        // Which field: the order of kImageFields, kScreenFields, then kPageFields (見開き分割, the last place).
        const Field f = i < 7   ? reading_settings::kImageFields[i]
                        : i < 9 ? reading_settings::kScreenFields[i - 7]
                                : reading_settings::kPageFields[i - 9];
        if (ui_font::TextWidth(reading_settings::FieldLabel(f), ui_font::Size::Small) + 8 > r.w) fits = false;
        for (int v = 0; v < reading_settings::ValueCount(f); ++v)
            if (ui_font::TextWidth(reading_settings::ValueLabel(f, static_cast<uint8_t>(v)), ui_font::Size::Small) + 8 >
                r.w)
                fits = false;
    }
    Check(fits, "every name and value fits its tile, 4 px from each side");
    Shot(panel, out + "_panel_common.pgm");

    // Tap a tile: chips in the same height; the current value filled.
    const ui::Rect darken_tile = T::First(panel, K::Tile, 4);  // 全体の濃さ
    Check(panel.HandleTap(darken_tile.x + 5, darken_tile.y + 5) == A::Redraw, "tap a tile: its values");
    Check(panel.SheetRect().h == sheet.h, "chips: the same height");
    Check(T::Count(panel, K::Value) == 7 && T::InsideSheet(panel) && T::NoOverlap(panel), "7 chips inside, apart");
    Check(T::First(panel, K::Value, 0).y == T::First(panel, K::Value, 6).y, "7 short values: one row");
    Shot(panel, out + "_panel_chips_many.pgm");
    const ui::Rect chip2 = T::First(panel, K::Value, 2);
    Check(panel.HandleTap(chip2.x + 5, chip2.y + 5) == A::ValueChanged && panel.ChangedValue() == 2,
          "tap another chip: value changed, chips stay");
    reading_settings::SetGlobal(Field::ImageDarken, 2);
    Check(panel.HandleTap(chip2.x + 5, chip2.y + 5) == A::Redraw && T::Count(panel, K::Tile) == 10,
          "tap the current chip: back to the tiles");
    reading_settings::SetGlobal(Field::ImageDarken, 0);
    const ui::Rect clean_tile = T::First(panel, K::Tile, 7);  // 残像の消去
    panel.HandleTap(clean_tile.x + 5, clean_tile.y + 5);
    Check(T::Count(panel, K::Value) == 5 && T::InsideSheet(panel) && T::NoOverlap(panel), "残像の消去: 5 chips");
    Shot(panel, out + "_panel_chips_long.pgm");
    const ui::Rect back = T::First(panel, K::Back);
    Check(panel.HandleTap(back.x + 20, back.y + 20) == A::Redraw && T::Count(panel, K::Tile) == 10, "header: back");
    Check(panel.HandleTap(342, 300) == A::Close && !panel.IsOpen(), "tap above the sheet: closes");

    // ---- A book open, one field its own.
    panel.Open({true});
    Check(panel.SheetRect().h == sheet.h, "book: the same height");
    Check(T::Count(panel, K::Reset) == 1 && T::Count(panel, K::ApplyCommon) == 1, "book: the two buttons");
    Check(T::InsideSheet(panel) && T::NoOverlap(panel), "book: items apart");
    const ui::Rect reset = T::First(panel, K::Reset);
    Check(panel.HandleTap(reset.x + 5, reset.y + 5) == A::None, "no own values: the buttons do nothing");
    for (int i = 0; i < reading_settings::kFieldCount; ++i)
        reading_settings::SetOverride(static_cast<Field>(i), reading_settings::GlobalValue(static_cast<Field>(i)));
    reading_settings::SetOverride(Field::ImageTone, 1);
    Check(reading_settings::DiffersFromGlobal(Field::ImageTone), "自動レベル differs from the common value");
    Shot(panel, out + "_panel_book.pgm");
    Check(panel.HandleTap(reset.x + 5, reset.y + 5) == A::Reset, "own values: 共通に戻す works");
    const ui::Rect close = T::First(panel, K::Close);
    Check(panel.HandleTap(close.x + close.w / 2, close.y + close.h / 2) == A::Close, "×: closes");
    reading_settings::ClearOverrides();

    // ---- Page slider.
    ui::PageSlider slider;
    Frame zoom_src_slider;
    slider.Open(0, 120);
    const ui::Rect band = slider.PanelRect();
    std::printf("     slider: %d px (y %d..%d)\n", band.h, band.y, band.y + band.h);
    Check(band.h == 144 && band.y + band.h == kH, "slider band 144 px on the bottom edge");
    Shot(slider, out + "_slider_first.pgm");
    // Dragging: the right end is page 1, the left end the last (as before).
    Check(slider.TouchDown(kW - 40, band.y + 96) == ui::PageSlider::Action::None && slider.Dragging(),
          "touch at the right end: page 1, dragging");
    Check(slider.TouchHeld(40, band.y + 96) == ui::PageSlider::Action::Moved && slider.Target() == 119,
          "drag to the left end: the last page");
    Check(slider.TouchHeld(342, band.y + 96) == ui::PageSlider::Action::Moved && slider.Target() == 60,
          "the middle: page 61 of 120 (as before)");
    Check(slider.TouchUp(342, band.y + 96, false) == ui::PageSlider::Action::Jump, "lift: jump");
    Shot(slider, out + "_slider_middle.pgm", &zoom_src_slider.canvas);
    slider.Open(119, 120);
    Shot(slider, out + "_slider_last.pgm");
    {
        // The bookshelf's: page 1 on the left, a name after the number.
        ui::PageSlider shelf;
        shelf.SetFirstOnLeft(true);
        shelf.SetCaption([](int page) {
            return page == 2 ? std::string("海辺の町の、とても長い題名の物語 特装版 第12巻") : std::string("題名");
        });
        shelf.Open(0, 20);
        Check(shelf.TouchDown(40, band.y + 96) == ui::PageSlider::Action::None && shelf.Target() == 0,
              "shelf slider: the left end is page 1");
        Check(shelf.TouchHeld(kW - 40, band.y + 96) == ui::PageSlider::Action::Moved && shelf.Target() == 19,
              "shelf slider: the right end is the last page");
        Check(shelf.TouchHeld(342, band.y + 96) == ui::PageSlider::Action::Moved && shelf.Target() == 10,
              "shelf slider: the middle");
        Check(shelf.TouchHeld(40 + (kW - 80) * 2 / 19, band.y + 96) == ui::PageSlider::Action::Moved &&
                  shelf.Target() == 2,
              "shelf slider: page 3");
        Frame f;
        shelf.Draw(f.canvas);
        WritePgm(f.canvas, out + "_slider_shelf.pgm");
        // The read part (black) from the left end to the knob; gray after it.
        const int line_y2 = band.y + 48 + 48;
        Check(f.canvas.GetPixel(40, line_y2) == 0 && f.canvas.GetPixel(kW - 40, line_y2) == 11,
              "shelf slider: black from the left, gray to the right");
        Check(shelf.TouchUp(40 + (kW - 80) * 2 / 19, band.y + 96, false) == ui::PageSlider::Action::Jump &&
                  shelf.IsOpen(),
              "shelf slider: lift: jump, stays open");
        Check(shelf.TouchUp(342, 300, false) == ui::PageSlider::Action::Close && !shelf.IsOpen(),
              "shelf slider: a tap outside closes");
        // The reader's (default) still has page 1 on the right.
        ui::PageSlider reader;
        reader.Open(0, 20);
        Check(reader.TouchDown(kW - 40, band.y + 96) == ui::PageSlider::Action::None && reader.Target() == 0,
              "reader slider: still page 1 on the right");
    }

    // ---- Enlarged details: the knob, a tile corner (thick), a chip.
    Frame z;
    z.canvas.Fill(15);
    const int line_y = band.y + 48 + 48;
    Zoom(zoom_src_slider.canvas, {342 - 30, line_y - 28, 60, 56}, z.canvas, 4, 4);
    panel.Open({true});
    for (int i = 0; i < reading_settings::kFieldCount; ++i)
        reading_settings::SetOverride(static_cast<Field>(i), reading_settings::GlobalValue(static_cast<Field>(i)));
    reading_settings::SetOverride(Field::ImageTrim, 1);
    Frame p;
    DrawPage(p.canvas);
    panel.Draw(p.canvas);
    const ui::Rect t0 = T::First(panel, K::Tile, 0);
    const ui::Rect t1 = T::First(panel, K::Tile, 1);
    Zoom(p.canvas, {t0.x - 2, t0.y - 2, 30, 30}, z.canvas, 4, 470);
    Zoom(p.canvas, {t1.x - 2, t1.y - 2, 30, 30}, z.canvas, 260, 470);
    const ui::Rect rb = T::First(panel, K::Reset);
    Zoom(p.canvas, {rb.x - 2, rb.y - 2, 30, rb.h + 4}, z.canvas, 4, 730);
    panel.HandleTap(t0.x + 5, t0.y + 5);
    Frame q;
    DrawPage(q.canvas);
    panel.Draw(q.canvas);
    const ui::Rect c0 = T::First(panel, K::Value, 0);
    Zoom(q.canvas, {c0.x - 2, c0.y - 2, 30, 30}, z.canvas, 260, 730);
    WritePgm(z.canvas, out + "_zoom.pgm", 520, 1060);

    LightAndStatus(out);

    std::printf(g_failures ? "FAILED: %d\n" : "ALL OK\n", g_failures);
    return g_failures ? 1 : 0;
}
