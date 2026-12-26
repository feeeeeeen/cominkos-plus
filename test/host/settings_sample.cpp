// settings_sample.exe OUT_PREFIX: the settings screen (main/ui/settings_screen)
// as the firmware draws it, for looking at before writing to the device, and
// checks of its layout and taps.
//
// Writes OUT_PREFIX_<name>.pgm: tab0..tab3 (with tab2p2 for the
// second page of 操作), quality, and the pop-ups choices, double (a double
// tap's 13 roles and its note), folders, confirm, info, datetime (the clock's
// pop-up), tab3_unset / tab3_set (the 日付と時刻 row's value).
#include "canvas.h"
#include "device_settings.h"
#include "gesture.h"
#include "reading_settings.h"
#include "settings_screen.h"

#include <cstdio>
#include <string>
#include <vector>

namespace ui {

// Friend of SettingsScreen: its page layout and rows.
struct SettingsScreenTest {
    static bool HeadingEndsAPage(const SettingsScreen& s) {
        for (const auto& page : s.Pages()) {
            if (!page.empty() && s.Rows()[page.back().row].kind == SettingsScreen::RowKind::Heading) return true;
        }
        return false;
    }
    static bool LinesFit(const SettingsScreen& s) {
        for (const auto& page : s.Pages()) {
            for (const auto& line : page) {
                if (line.y < 144 || line.y + line.h > 1216 - 8) return false;
            }
        }
        return true;
    }
    static int RowsShown(const SettingsScreen& s) {
        int n = 0;
        for (const auto& page : s.Pages()) n += static_cast<int>(page.size());
        return n;
    }
    static int RowCount(const SettingsScreen& s) { return static_cast<int>(s.Rows().size()); }
    // y of the first line of `page` holding a row (not a heading) whose label is `label`.
    static int RowY(const SettingsScreen& s, const char* label) {
        const auto pages = s.Pages();
        for (const auto& line : pages[s.page_]) {
            const auto& row = s.Rows()[line.row];
            const char* l = row.label != nullptr ? row.label
                            : row.kind == SettingsScreen::RowKind::Quality
                                ? reading_settings::FieldLabel(row.quality)
                                : device_settings::Label(row.setting);
            if (std::string(l) == label) return line.y + line.h / 2;
        }
        return -1;
    }
    static int HeadingY(const SettingsScreen& s) {
        const auto pages = s.Pages();  // kept: the loop reads one of its pages
        for (const auto& line : pages[s.page_])
            if (s.Rows()[line.row].kind == SettingsScreen::RowKind::Heading) return line.y + line.h / 2;
        return -1;
    }
    // y of the row labelled `label` after the heading `heading` on this page.
    static int RowYAfterHeading(const SettingsScreen& s, const char* heading, const char* label) {
        const auto pages = s.Pages();
        bool after = false;
        for (const auto& line : pages[s.page_]) {
            const auto& row = s.Rows()[line.row];
            if (row.kind == SettingsScreen::RowKind::Heading) {
                after = std::string(row.label) == heading;
            } else if (after && row.label != nullptr && std::string(row.label) == label) {
                return line.y + line.h / 2;
            }
        }
        return -1;
    }
    static const std::string& PopupTitle(const SettingsScreen& s) { return s.popup_title_; }
    static Rect Popup(const SettingsScreen& s) { return s.PopupRect(s.PopupLines()); }
    static int& Tab(SettingsScreen& s) { return s.tab_; }
    static int& Page(SettingsScreen& s) { return s.page_; }
    // The date and time pop-up's + / - button (step 10, 1, -1, -10) of a field.
    static Rect DtButton(const SettingsScreen& s, clock_fields::Field field, int step) {
        return s.DateTimeButton(Popup(s), field, step);
    }
    static const clock_fields::DateTime& DtEdit(const SettingsScreen& s) { return s.clock_edit_; }
};

} // namespace ui

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr int kW = 684;
constexpr int kH = 1216;

void Write(ui::SettingsScreen& s, const std::string& path) {
    std::vector<uint8_t> frame(static_cast<size_t>(kH) / 2 * kW);
    ui::Canvas c(frame.data(), kH, kW);
    s.Draw(c);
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

ui::Gesture Tap(int x, int y) {
    ui::Gesture g;
    g.kind = ui::GestureKind::Tap;
    g.start_x = g.end_x = x;
    g.start_y = g.end_y = y;
    return g;
}

ui::Gesture Swipe(ui::GestureKind kind) {
    ui::Gesture g;
    g.kind = kind;
    g.start_x = g.end_x = 342;
    g.start_y = 800;
    g.end_y = kind == ui::GestureKind::SwipeUp ? 500 : 1100;
    return g;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: settings_sample OUT_PREFIX\n");
        return 2;
    }
    const std::string out = argv[1];
    using T = ui::SettingsScreenTest;
    using A = ui::SettingsScreen::Action;
    device_settings::Reset();
    reading_settings::ResetGlobal();

    ui::SettingsScreen s;
    s.Open();
    for (int tab = 0; tab < 4; ++tab) {
        T::Tab(s) = tab;
        T::Page(s) = 0;
        char what[96];
        std::snprintf(what, sizeof(what), "tab %d: every row and heading on a page", tab);
        Check(T::RowsShown(s) == T::RowCount(s), what);
        std::snprintf(what, sizeof(what), "tab %d: no heading ends a page", tab);
        Check(!T::HeadingEndsAPage(s), what);
        std::snprintf(what, sizeof(what), "tab %d: lines inside the list area", tab);
        Check(T::LinesFit(s), what);
        Write(s, out + "_tab" + std::to_string(tab) + ".pgm");
        for (int p = 2; tab == 2 && s.Turn(+1); ++p) Write(s, out + "_tab2p" + std::to_string(p) + ".pgm");
    }

    // Taps: a heading does nothing; tabs switch; an on/off row flips.
    T::Tab(s) = 1;
    T::Page(s) = 0;
    const int heading_y = T::HeadingY(s);
    Check(heading_y > 0 && s.HandleStroke(Tap(342, heading_y)) == A::None, "tap a heading: nothing");
    const int store_y = T::RowY(s, "ページの保存");
    const uint8_t before = device_settings::Get(device_settings::Setting::PageStore);
    Check(store_y > 0 && s.HandleStroke(Tap(342, store_y)) == A::ValueChanged &&
              device_settings::Get(device_settings::Setting::PageStore) != before,
          "tap an on/off row: flips");
    s.HandleStroke(Tap(342, store_y));  // back
    Check(s.HandleStroke(Tap(600, 100)) == A::Redraw && T::Tab(s) == 3, "tap the システム tab");
    Check(s.HandleStroke(Tap(100, 100)) == A::Redraw && T::Tab(s) == 0, "tap the 表示 tab");

    // Paging by swipes (操作 has two pages since the settings were merged).
    T::Tab(s) = 2;
    T::Page(s) = 0;
    Check(s.HandleStroke(Swipe(ui::GestureKind::SwipeUp)) == A::Redraw && T::Page(s) == 1, "swipe up: next page");
    while (s.HandleStroke(Swipe(ui::GestureKind::SwipeUp)) == A::Redraw) {
    }
    Check(T::Page(s) == 1, "操作: two pages");
    Check(s.HandleStroke(Swipe(ui::GestureKind::SwipeUp)) == A::None, "no page after the last");
    Check(s.HandleStroke(Swipe(ui::GestureKind::SwipeDown)) == A::Redraw && T::Page(s) == 0, "swipe down: back");

    // A double tap's pop-up: 13 roles and a one-line note, inside the screen;
    // its title says which key and what (the row says the key only).
    {
        namespace ds = device_settings;
        T::Page(s) = 0;
        int y = T::RowYAfterHeading(s, "タッチボタンのダブルタップ", "画面下の PREV");
        while (y < 0 && s.Turn(+1)) y = T::RowYAfterHeading(s, "タッチボタンのダブルタップ", "画面下の PREV");
        Check(y > 0 && s.HandleStroke(Tap(342, y)) == A::Redraw, "double tap row opens its choices");
        Check(T::PopupTitle(s) == "画面下の PREV のダブルタップ", "double tap pop-up title");
        const ui::Rect box = T::Popup(s);
        Check(box.y >= 72 && box.y + box.h <= 1216, "double tap pop-up inside the screen");
        Write(s, out + "_double.pgm");
        Check(s.HandleStroke(Tap(342, box.y + 76 + 12 * 76 + 30)) == A::ValueChanged &&
                  ds::Role(ds::Setting::DoubleTouchPrev) == ds::ButtonRole::Sleep,
              "double tap: the 13th choice is スリープ");
        // "なし" on the first row (its number is 7): a tap there sets None, a tap on the second 戻る.
        Check(s.HandleStroke(Tap(342, y)) == A::Redraw &&
                  s.HandleStroke(Tap(342, box.y + 76 + 1 * 76 + 30)) == A::ValueChanged &&
                  ds::Role(ds::Setting::DoubleTouchPrev) == ds::ButtonRole::Back,
              "double tap: the second choice is 戻る");
        Check(s.HandleStroke(Tap(342, y)) == A::Redraw, "double tap row opens its choices again");
        Check(s.HandleStroke(Tap(342, box.y + 76 + 30)) == A::ValueChanged &&
                  ds::Role(ds::Setting::DoubleTouchPrev) == ds::ButtonRole::None,
              "double tap: the first choice is なし");
        ds::Set(ds::Setting::DoubleTouchPrev, static_cast<uint8_t>(ds::ButtonRole::None));
    }

    // The quality page, and back by the header.
    T::Tab(s) = 1;
    T::Page(s) = 0;
    Check(s.HandleStroke(Tap(342, T::RowY(s, "画質の共通設定"))) == A::Redraw, "open 画質の共通設定");
    Check(!T::HeadingEndsAPage(s) && T::LinesFit(s), "quality page laid out");
    Write(s, out + "_quality.pgm");

    // Pop-ups: choices (quality field), back, folders, confirm, info.
    Check(s.HandleStroke(Tap(342, T::RowY(s, "自動レベル"))) == A::Redraw, "open a choices pop-up");
    Write(s, out + "_choices.pgm");
    Check(s.HandleStroke(Tap(10, 10)) == A::Redraw, "tap outside: closes");
    Check(s.HandleStroke(Tap(342, 30)) == A::Redraw, "header: back to the tabs");
    T::Tab(s) = 0;
    T::Page(s) = 0;
    Check(s.HandleStroke(Tap(342, T::RowY(s, "本棚のフォルダ"))) == A::PickFolder, "the folder row asks for folders");
    s.ShowFolders({"/comics", "/manga", "/[作者] シリーズ", "/とても長い名前のフォルダの例"}, "/comics");
    Write(s, out + "_folders.pgm");
    Check(T::Popup(s).h == 76 + 4 * 76 + 16, "few folders: one row each, no turning row (as before)");
    s.HandleStroke(Tap(10, 10));
    // Many folders: 13 fit as they are; more
    // are paged, 12 a page and a turning row; opened on the current one's page.
    {
        std::vector<std::string> many;
        for (int i = 1; i <= 13; ++i) many.push_back("/folder" + std::to_string(100 + i));
        s.ShowFolders(many, "/folder113");
        ui::Rect box = T::Popup(s);
        Check(box.h == 76 + 13 * 76 + 16 && box.y >= 72 && box.y + box.h <= 1216, "13 folders: all on the screen");
        Check(s.HandleStroke(Tap(342, box.y + 76 + 12 * 76 + 30)) == A::FolderPicked && s.PickedFolder() == "/folder113",
              "13 folders: the 13th picked");
        for (int i = 14; i <= 30; ++i) many.push_back("/folder" + std::to_string(100 + i));
        s.ShowFolders(many, "/folder127");  // the 27th: page 3 of 3
        box = T::Popup(s);
        Check(box.h == 76 + 13 * 76 + 16 && box.y >= 72 && box.y + box.h <= 1216, "30 folders: 12 a page and a turning row");
        Write(s, out + "_folders_paged.pgm");
        Check(s.HandleStroke(Tap(342, box.y + 76 + 2 * 76 + 30)) == A::FolderPicked && s.PickedFolder() == "/folder127",
              "opened on the current folder's page (3/3)");
        s.ShowFolders(many, "/nowhere");  // not in the list: page 1
        box = T::Popup(s);
        const int nav_y = box.y + 76 + 12 * 76 + 30;
        Check(s.HandleStroke(Tap(box.x + 40, nav_y)) == A::None, "前へ on the first page: nothing");
        Check(s.HandleStroke(Tap(342, nav_y)) == A::None, "the page number: nothing");
        Check(s.HandleStroke(Tap(box.x + box.w - 40, nav_y)) == A::Redraw, "次へ: page 2");
        Check(s.HandleStroke(Tap(342, box.y + 76 + 30)) == A::FolderPicked && s.PickedFolder() == "/folder113",
              "page 2 starts at the 13th folder");
        s.ShowFolders(many, "/nowhere");
        Check(s.HandleStroke(Swipe(ui::GestureKind::SwipeLeft)) == A::Redraw && s.Turn(+1) &&
                  !s.Turn(+1) && s.HandleStroke(Swipe(ui::GestureKind::SwipeUp)) == A::None,
              "swipes and the page keys turn it; none past the last");
        Write(s, out + "_folders_last.pgm");
        Check(s.HandleStroke(Tap(342, box.y + 76 + 6 * 76 + 30)) == A::None, "the last page's empty rows: nothing");
        Check(s.HandleStroke(Tap(342, box.y + 76 + 5 * 76 + 30)) == A::FolderPicked && s.PickedFolder() == "/folder130",
              "the last folder picked");
        s.ShowFolders(many, "/nowhere");
        Check(s.HandleStroke(Swipe(ui::GestureKind::SwipeRight)) == A::None &&
                  s.HandleStroke(Tap(10, 10)) == A::Redraw,
              "no page before the first; a tap outside closes");
    }
    // 画面の VCOM: seven choices and the note under them; a tap on the note does nothing.
    {
        const int vcom_y = T::RowY(s, "画面の VCOM");
        Check(vcom_y > 0 && s.HandleStroke(Tap(342, vcom_y)) == A::Redraw, "VCOM row opens its choices");
        Write(s, out + "_vcom.pgm");
        // Pop-up: centred, title 76 + 7 x 76 + note (8 + 2 x 36) + 16.
        const int h = 76 + 7 * 76 + 8 + 2 * 36 + 16;
        const int top = (1216 - h) / 2;
        Check(s.HandleStroke(Tap(342, top + h - 30)) == A::None, "VCOM note: no choice");
        Check(s.HandleStroke(Tap(342, top + 76 + 4 * 76 + 30)) == A::ValueChanged &&
                  device_settings::Get(device_settings::Setting::PanelVcom) == 4,
              "VCOM: the fifth choice is -1600 mV");
        device_settings::Set(device_settings::Setting::PanelVcom, 0);
    }
    T::Tab(s) = 3;
    T::Page(s) = 0;
    // The power rows are under システム, not under 操作.
    Check(T::RowY(s, "自動でスリープするまでの時間") > 0 && T::RowY(s, "自動で電源を切るまでの時間") > 0,
          "power rows in システム");
    Check(s.HandleStroke(Tap(342, T::RowY(s, "読書キャッシュの削除"))) == A::Redraw, "clear cache asks first");
    Write(s, out + "_confirm.pgm");
    s.HandleStroke(Tap(10, 10));
    s.ShowInfo("このデバイスについて", {{"ファームウェア", "ComInkOS Plus 0.1.0"},
                                         {"電池", "84%"},
                                         {"SD カード", "12.3 GB 空き / 29.7 GB"},
                                         {"画面の VCOM", "-1600 mV（設定。端末の値 -1200 mV）"}});
    Write(s, out + "_info.pgm");
    Check(s.HandleStroke(Tap(10, 10)) == A::Redraw, "info: a tap outside closes");

    // 日付と時刻 (docs/settings-ja.md): first under 管理; a
    // pop-up of + / - per field, inside the screen.
    {
        using F = clock_fields::Field;
        auto center = [](const ui::Rect& r) { return Tap(r.x + r.w / 2, r.y + r.h / 2); };
        const clock_fields::DateTime build{2026, 11, 25, 21, 5};
        s.SetClock(false, build);
        Write(s, out + "_tab3_unset.pgm");
        const int dt_y = T::RowYAfterHeading(s, "管理", "日付と時刻");
        Check(dt_y > 0 && dt_y < T::RowY(s, "読書キャッシュの削除"), "日付と時刻: first under 管理");
        Check(s.HandleStroke(Tap(342, dt_y)) == A::Redraw && T::PopupTitle(s) == "日付と時刻", "日付と時刻 opens");
        const ui::Rect box = T::Popup(s);
        Check(box.y >= 72 && box.y + box.h <= 1216, "date and time pop-up inside the screen");
        const clock_fields::DateTime& e = T::DtEdit(s);
        Check(e.year == 2026 && e.month == 11 && e.day == 25 && e.hour == 21 && e.minute == 5,
              "never set: starts at the given (build) time");
        Write(s, out + "_datetime.pgm");
        Check(T::DtButton(s, F::Year, 10).w == 0 && T::DtButton(s, F::Hour, -10).w == 0 &&
                  T::DtButton(s, F::Day, 10).w > 0 && T::DtButton(s, F::Minute, -10).w > 0,
              "±10 for the day and minute only");
        bool inside = true;
        for (int f = 0; f < 5; ++f) {
            for (int step : {10, 1, -1, -10}) {
                const ui::Rect r = T::DtButton(s, static_cast<F>(f), step);
                if (r.w > 0 && (r.x < box.x || r.y < box.y + 76 || r.x + r.w > box.x + box.w ||
                                r.y + r.h > box.y + box.h - 16 - 76)) {
                    inside = false;
                }
            }
        }
        Check(inside, "date and time buttons inside the pop-up, above its buttons");
        Check(s.HandleStroke(center(T::DtButton(s, F::Minute, 10))) == A::PopupChanged && e.minute == 15,
              "minute +10");
        Check(s.HandleStroke(center(T::DtButton(s, F::Hour, 1))) == A::PopupChanged && e.hour == 22, "hour +1");
        Check(s.HandleStroke(center(T::DtButton(s, F::Month, -1))) == A::PopupChanged && e.month == 10, "month -1");
        Check(s.HandleStroke(center(T::DtButton(s, F::Day, -10))) == A::PopupChanged && e.day == 15, "day -10");
        Check(s.HandleStroke(center(T::DtButton(s, F::Year, 1))) == A::PopupChanged && e.year == 2027, "year +1");
        Check(s.HandleStroke(Tap(box.x + 20, box.y + 100)) == A::None, "a tap on a label: nothing");
        // 設定する (left) hands the value over; やめる (right) does not.
        const int buttons_y = box.y + box.h - 16 - 38;
        Check(s.HandleStroke(Tap(box.x + box.w / 4, buttons_y)) == A::ClockSet && s.ClockValue().year == 2027 &&
                  s.ClockValue().minute == 15,
              "設定する: ClockSet with the value");
        s.SetClock(true, {2026, 2, 3, 4, 5});
        Write(s, out + "_tab3_set.pgm");
        Check(s.HandleStroke(Tap(342, dt_y)) == A::Redraw && T::DtEdit(s).month == 2 && T::DtEdit(s).minute == 5,
              "set: starts at the time now");
        Check(s.HandleStroke(Tap(box.x + box.w * 3 / 4, buttons_y)) == A::Redraw, "やめる: closes");
        Check(s.HandleStroke(Tap(342, dt_y)) == A::Redraw && s.HandleStroke(Tap(10, 10)) == A::Redraw,
              "a tap outside cancels");
    }

    std::printf(g_failures ? "FAILED: %d\n" : "ALL OK\n", g_failures);
    return g_failures ? 1 : 0;
}
