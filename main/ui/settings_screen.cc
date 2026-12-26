/**
 * @file settings_screen.cc
 * @brief Device settings screen (see settings_screen.h).
 */

#include "settings_screen.h"

#include "icons.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>

namespace ui {

namespace {

namespace ds = device_settings;
namespace rs = reading_settings;

// Portrait 684 x 1216 (docs/ui-ja.md):
//   header 72 (2 px line at its bottom)
//   tabs 64 (1 px line at their bottom; the chosen one underlined 4 px)
//   8 px, then the list: group headings 56, rows 84, down to 8 px above the bottom.
constexpr int kW = 684;
constexpr int kH = 1216;
constexpr int kHeaderH = 72;
constexpr int kTabsY = kHeaderH;
constexpr int kTabsH = 64;
constexpr int kListY = kTabsY + kTabsH + 8;
constexpr int kListBottom = kH - 8;
constexpr int kRowH = 84;
constexpr int kHeadingH = 56;
constexpr int kPad = 24;
constexpr int kUnderlineH = 4;
constexpr int kSwitchW = 56;
constexpr int kSwitchH = 30;
constexpr int kKnob = 22;          // switch knob diameter
constexpr int kChevronGap = 12;    // value -> chevron

constexpr int kPopupW = 620;
constexpr int kPopupRowH = 76;
constexpr int kPopupInfoH = 50;
// Rows a list pop-up holds on the screen: 76 (title) + 13 x 76 + 16 = 1,080 px
// from y 72 down. More folders than this: pages (popup_pages.h).
constexpr int kPopupMaxRows = 13;
constexpr int kPopupRadius = 16;
constexpr int kButtonRadius = 14;
constexpr int kRadio = 26;          // radio ring diameter
constexpr int kRadioDot = 12;       // its filled centre
constexpr int kNoteLineH = 36;      // a choices pop-up's note under the choices (small text)
// The date and time pop-up: under the title, the fields' names, then per
// field (a column each) +10, +, the value, -, -10 (the 10s for the day and
// minute only), then the buttons.
constexpr int kDtLabelH = 48;
constexpr int kDtButtonH = 64;
constexpr int kDtValueH = 76;
constexpr int kDtFields = static_cast<int>(clock_fields::Field::Count);
constexpr const char* kDtNames[] = {"年", "月", "日", "時", "分"};

constexpr uint8_t kBlack = 0;
constexpr uint8_t kMuted = 4;   // values, headings, other tabs, notes: dark gray (6 was too faint on the panel)
constexpr uint8_t kLine = 11;   // row dividers, the line under the tabs
constexpr uint8_t kShadow = 9;  // pop-up shadow
constexpr uint8_t kWhite = 15;

constexpr ui_font::Size kLarge = ui_font::Size::Large;
constexpr ui_font::Size kSmall = ui_font::Size::Small;
constexpr ui_font::Weight kBold = ui_font::Weight::Bold;

constexpr const char* kTabs[] = {"表示", "読書", "操作", "システム"};
constexpr int kTabCount = 4;

// Lines under the choices of a device setting (small gray text); none for most.
constexpr const char* kVcomNote[] = {"パネルに合わない値で長く使うと、",
                                     "焼き付きの元になりえます。"};

// A touch key with a double tap waits for the second tap (app_main.cc).
// One line: the 13 roles fill the pop-up.
constexpr const char* kDoubleTapNote[] = {"使うと、1 回のタップが 0.4 秒遅れます。"};

bool IsDoubleTap(ds::Setting setting) {
    return setting == ds::Setting::DoubleTouchHome || setting == ds::Setting::DoubleTouchPrev ||
           setting == ds::Setting::DoubleTouchNext;
}

// A long press or double tap setting (its row is labelled with the key's name).
bool IsKeyGesture(ds::Setting setting) {
    return setting >= ds::Setting::LongBoot && setting <= ds::Setting::DoubleTouchNext;
}

int NoteLines(ds::Setting setting) {
    if (setting == ds::Setting::PanelVcom) return static_cast<int>(std::size(kVcomNote));
    if (IsDoubleTap(setting)) return static_cast<int>(std::size(kDoubleTapNote));
    return 0;
}

const char* NoteLine(ds::Setting setting, int i) {
    return IsDoubleTap(setting) ? kDoubleTapNote[i] : kVcomNote[i];
}

// A switch: on = filled, white knob right; off = outline, black knob left.
void DrawSwitch(Canvas& canvas, int x, int y, bool on) {
    const Rect r{x, y, kSwitchW, kSwitchH};
    const int knob_y = y + (kSwitchH - kKnob) / 2;
    if (on) {
        canvas.FillRoundRect(r, kSwitchH / 2, kBlack);
        canvas.FillCircle(x + kSwitchW - 4 - kKnob, knob_y, kKnob, kWhite);
    } else {
        canvas.StrokeRoundRect(r, kSwitchH / 2, 2, kBlack);
        canvas.FillCircle(x + 4, knob_y, kKnob, kBlack);
    }
}

// "›" ending at x = right, centred on y = cy.
void DrawChevron(Canvas& canvas, int right, int cy) {
    canvas.DrawMask(right - icons::kChevronRightW, cy - icons::kChevronRightH / 2, icons::kChevronRightW,
                    icons::kChevronRightH, icons::kChevronRight, kMuted);
}

// A radio ring at (x, y), its centre filled when chosen.
void DrawRadio(Canvas& canvas, int x, int y, bool chosen) {
    canvas.StrokeCircle(x, y, kRadio, 2, kBlack);
    if (chosen) canvas.FillCircle(x + (kRadio - kRadioDot) / 2, y + (kRadio - kRadioDot) / 2, kRadioDot, kBlack);
}

} // namespace

const std::vector<SettingsScreen::Row>& SettingsScreen::Rows() const {
    using S = ds::Setting;
    constexpr RowKind H = RowKind::Heading;
    // Groups as docs/ui-ja.md (the rows themselves as before).
    static const std::vector<Row> kDisplay = {
        {H, S::Count, "本棚"},
        {RowKind::ShelfFolder, S::Count, "本棚のフォルダ"},
        {RowKind::Setting, S::ThumbAutoTone, nullptr},
        {RowKind::Setting, S::ThumbDarken, nullptr},
        {H, S::Count, "書籍"},
        {RowKind::EpubFolder, S::Count, "書籍のフォルダ"},
        {H, S::Count, "画面"},
        {RowKind::Setting, S::LightOnAtBoot, nullptr},
        {RowKind::Setting, S::SleepScreen, nullptr},
        {RowKind::Setting, S::PanelVcom, nullptr},
        // The home screen (docs/home-ja.md).
        {H, S::Count, "ホーム"},
        {RowKind::Setting, S::RecentBooks, nullptr},
        {RowKind::Setting, S::StartScreen, nullptr},
    };
    static const std::vector<Row> kReading = {
        {H, S::Count, "画質と保存"},
        {RowKind::QualityPage, S::Count, "画質の共通設定"},
        {RowKind::Setting, S::PageStore, nullptr},
        {RowKind::Setting, S::PageStoreLimit, nullptr},
        {H, S::Count, "ステータスバー"},
        {RowKind::Setting, S::StatusBar, "位置"},
        {RowKind::Setting, S::StatusPageCount, nullptr},
        {RowKind::Setting, S::StatusPercent, nullptr},
        {RowKind::Setting, S::StatusProgress, nullptr},
        {RowKind::Setting, S::StatusTitle, nullptr},
        {RowKind::Setting, S::StatusBattery, nullptr},
        {RowKind::Setting, S::StatusClock, nullptr},
    };
    // Long presses and double taps: the key's name under the
    // group's heading.
    static const std::vector<Row> kControls = {
        {H, S::Count, "ボタン"},
        {RowKind::Setting, S::RoleBoot, nullptr},
        {RowKind::Setting, S::RoleVolumeUp, nullptr},
        {RowKind::Setting, S::RoleVolumeDown, nullptr},
        {RowKind::Setting, S::PowerShort, nullptr},
        {H, S::Count, "ボタンの長押し"},
        {RowKind::Setting, S::LongBoot, "BOOT ボタン"},
        {RowKind::Setting, S::LongVolumeUp, "音量＋"},
        {RowKind::Setting, S::LongVolumeDown, "音量－"},
        {H, S::Count, "タッチボタン"},
        {RowKind::Setting, S::RoleTouchHome, nullptr},
        {RowKind::Setting, S::RoleTouchPrev, nullptr},
        {RowKind::Setting, S::RoleTouchNext, nullptr},
        {H, S::Count, "タッチボタンの長押し"},
        {RowKind::Setting, S::LongTouchHome, "画面下の HOME"},
        {RowKind::Setting, S::LongTouchPrev, "画面下の PREV"},
        {RowKind::Setting, S::LongTouchNext, "画面下の NEXT"},
        {H, S::Count, "タッチボタンのダブルタップ"},
        {RowKind::Setting, S::DoubleTouchHome, "画面下の HOME"},
        {RowKind::Setting, S::DoubleTouchPrev, "画面下の PREV"},
        {RowKind::Setting, S::DoubleTouchNext, "画面下の NEXT"},
        {H, S::Count, "読書中のタッチ"},
        {RowKind::Setting, S::TapTurn, nullptr},
        {RowKind::Setting, S::SwipeTurn, nullptr},
        {H, S::Count, "振動"},
        {RowKind::Setting, S::Vibration, nullptr},
    };
    static const std::vector<Row> kSystem = {
        {H, S::Count, "電源"},
        {RowKind::Setting, S::AutoSleep, nullptr},
        {RowKind::Setting, S::AutoPowerOff, nullptr},
        {H, S::Count, "管理"},
        {RowKind::DateTime, S::Count, "日付と時刻"},
        {RowKind::ClearCache, S::Count, "読書キャッシュの削除"},
        {RowKind::ClearHistory, S::Count, "履歴を消す"},
        {RowKind::Setting, S::DiagLog, nullptr},
        {RowKind::About, S::Count, "このデバイスについて"},
    };
    // The quality panel's fields, in its order and groups (画像, then 画面).
    static const std::vector<Row> kQuality = [] {
        std::vector<Row> rows;
        rows.push_back({RowKind::Heading, S::Count, "画像"});
        for (rs::Field f : rs::kImageFields) rows.push_back({RowKind::Quality, S::Count, nullptr, f});
        // 見開きの分割 with the image fields (a heading of its own would not fit the page).
        for (rs::Field f : rs::kPageFields) rows.push_back({RowKind::Quality, S::Count, nullptr, f});
        rows.push_back({RowKind::Heading, S::Count, "画面"});
        for (rs::Field f : rs::kScreenFields) rows.push_back({RowKind::Quality, S::Count, nullptr, f});
        rows.push_back({RowKind::QualityReset, S::Count, "初期値に戻す"});
        return rows;
    }();
    if (quality_page_) return kQuality;
    switch (tab_) {
        case 0: return kDisplay;
        case 1: return kReading;
        case 2: return kControls;
        default: return kSystem;
    }
}

std::vector<std::vector<SettingsScreen::Line>> SettingsScreen::Pages() const {
    const std::vector<Row>& rows = Rows();
    std::vector<std::vector<Line>> pages(1);
    int y = kListY;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const bool heading = rows[i].kind == RowKind::Heading;
        const int h = heading ? kHeadingH : kRowH;
        // A heading goes to the next page unless the row after it fits too.
        const bool next_is_row = i + 1 < static_cast<int>(rows.size()) && rows[i + 1].kind != RowKind::Heading;
        const int need = heading && next_is_row ? h + kRowH : h;
        if (y + need > kListBottom && !pages.back().empty()) {
            pages.emplace_back();
            y = kListY;
        }
        pages.back().push_back({i, y, h});
        y += h;
    }
    return pages;
}

int SettingsScreen::PageCount() const {
    return static_cast<int>(Pages().size());
}

bool SettingsScreen::IsSwitch(const Row& row) const {
    const char* on = nullptr;
    if (row.kind == RowKind::Setting && ds::ValueCount(row.setting) == 2) on = ds::ValueLabel(row.setting, 1);
    if (row.kind == RowKind::Quality && rs::ValueCount(row.quality) == 2) on = rs::ValueLabel(row.quality, 1);
    return on != nullptr && (std::strcmp(on, "オン") == 0 || std::strcmp(on, "あり") == 0);
}

void SettingsScreen::Open() {
    open_ = true;
    tab_ = 0;
    page_ = 0;
    quality_page_ = false;
    popup_ = Popup::None;
}

std::string SettingsScreen::ValueText(const Row& row) const {
    switch (row.kind) {
        case RowKind::Setting: return ds::ValueLabel(row.setting, ds::Get(row.setting));
        case RowKind::ShelfFolder: return ds::ShelfFolder();
        case RowKind::EpubFolder: return ds::EpubShelfFolder();
        case RowKind::DateTime: {
            if (!clock_valid_) return "未設定";
            char text[32];
            clock_fields::FormatDateTime(clock_now_, text, sizeof(text));
            return text;
        }
        case RowKind::Quality: return rs::ValueLabel(row.quality, rs::GlobalValue(row.quality));
        default: return "";
    }
}

bool SettingsScreen::Turn(int delta) {
    if (popup_ == Popup::Folders) return TurnFolders(delta); // the page keys page the folders
    const int next = std::clamp(page_ + delta, 0, PageCount() - 1);
    if (next == page_) return false;
    page_ = next;
    return true;
}

SettingsScreen::Action SettingsScreen::TapRow(const Row& row) {
    switch (row.kind) {
        case RowKind::Heading: return Action::None;
        case RowKind::Setting:
            if (ds::ValueCount(row.setting) == 2) {
                // Two values: flips at the tap.
                ds::Set(row.setting, ds::Get(row.setting) == 0 ? 1 : 0);
                changed_ = row.setting;
                return Action::ValueChanged;
            }
            popup_ = Popup::Choices;
            popup_setting_ = row.setting;
            popup_quality_ = rs::Field::Count;
            // A long press / double tap row shows the key's name only: the
            // pop-up says which (its full label, "… の長押し").
            popup_title_ = row.label != nullptr && !IsKeyGesture(row.setting) ? row.label : ds::Label(row.setting);
            return Action::Redraw;
        case RowKind::ShelfFolder: return Action::PickFolder;
        case RowKind::EpubFolder: return Action::PickEpubFolder;
        case RowKind::ClearCache:
            popup_ = Popup::Confirm;
            confirm_ = Confirm::ClearCache;
            popup_title_ = "読書キャッシュの削除";
            info_ = {{"変換したページとサムネイルを消します。", ""}, {"読んだ位置と本ごとの設定は残ります。", ""}};
            return Action::Redraw;
        case RowKind::ClearHistory:
            popup_ = Popup::Confirm;
            confirm_ = Confirm::ClearHistory;
            popup_title_ = "履歴を消す";
            info_ = {{"ホームの最近読んだ本の一覧を消します。", ""}, {"本と読んだ位置は残ります。", ""}};
            return Action::Redraw;
        case RowKind::About: return Action::About;
        case RowKind::DateTime:
            popup_ = Popup::DateTime;
            popup_title_ = "日付と時刻";
            clock_edit_ = clock_now_; // now, or the build time when never set
            return Action::Redraw;
        case RowKind::QualityPage:
            quality_page_ = true;
            page_ = 0;
            return Action::Redraw;
        case RowKind::Quality:
            if (rs::ValueCount(row.quality) == 2) {
                rs::SetGlobal(row.quality, rs::GlobalValue(row.quality) == 0 ? 1 : 0);
                changed_quality_ = row.quality;
                return Action::QualityChanged;
            }
            popup_ = Popup::Choices;
            popup_quality_ = row.quality;
            popup_title_ = rs::FieldLabel(row.quality);
            return Action::Redraw;
        case RowKind::QualityReset:
            popup_ = Popup::Confirm;
            confirm_ = Confirm::QualityReset;
            popup_title_ = "画質の共通設定を初期値に戻す";
            info_ = {{"本ごとの設定を持つ本は変わりません。", ""}};
            return Action::Redraw;
    }
    return Action::None;
}

void SettingsScreen::ShowInfo(const char* title, const std::vector<InfoLine>& lines) {
    popup_ = Popup::Info;
    popup_title_ = title;
    info_ = lines;
}

void SettingsScreen::ShowMessage(const char* title, const std::string& text) {
    popup_ = Popup::Info;
    popup_title_ = title;
    info_ = {{text, ""}};
}

void SettingsScreen::ShowFolders(const std::vector<std::string>& folders, const std::string& current, bool epub) {
    popup_ = Popup::Folders;
    popup_title_ = epub ? "書籍のフォルダ" : "本棚のフォルダ";
    folders_epub_ = epub;
    folders_ = folders;
    current_folder_ = current;
    // Opened on the page of the current folder.
    const auto it = std::find(folders_.begin(), folders_.end(), current_folder_);
    folder_page_ = it == folders_.end() ? 0 : FolderPages().PageOf(static_cast<int>(it - folders_.begin()));
}

ListPages SettingsScreen::FolderPages() const {
    return ListPages::Split(static_cast<int>(folders_.size()), kPopupMaxRows);
}

bool SettingsScreen::TurnFolders(int delta) {
    const int next = FolderPages().Clamp(folder_page_ + delta);
    if (next == folder_page_) return false;
    folder_page_ = next;
    return true;
}

// Pop-up rows below the title: choices / folders one row each; info and
// confirm: two lines per item (label, value) or one (text only), then a
// button row.
int SettingsScreen::ChoiceCount() const {
    return popup_quality_ != rs::Field::Count ? rs::ValueCount(popup_quality_) : ds::ValueCount(popup_setting_);
}

const char* SettingsScreen::ChoiceLabel(int index) const {
    // Quality fields have "なし" first already (settings_test checks it).
    if (popup_quality_ != rs::Field::Count) return rs::ValueLabel(popup_quality_, static_cast<uint8_t>(index));
    return ds::ValueLabel(popup_setting_, ds::ChoiceValue(popup_setting_, index));
}

// The row of the current value.
int SettingsScreen::ChoiceCurrent() const {
    return popup_quality_ != rs::Field::Count ? rs::GlobalValue(popup_quality_)
                                              : ds::ChoiceRow(popup_setting_, ds::Get(popup_setting_));
}

int SettingsScreen::PopupLines() const {
    switch (popup_) {
        case Popup::Choices: return ChoiceCount();
        case Popup::Folders: return FolderPages().Rows();
        default: return 0;
    }
}

Rect SettingsScreen::PopupRect(int lines) const {
    int h = kPopupRowH; // title
    if (popup_ == Popup::DateTime) {
        h += 8 + kDtLabelH + 4 * kDtButtonH + kDtValueH + 24 + kPopupRowH;
    } else if (popup_ == Popup::Choices || popup_ == Popup::Folders) {
        h += lines * kPopupRowH;
        const int notes = popup_ == Popup::Choices && popup_quality_ == rs::Field::Count ? NoteLines(popup_setting_) : 0;
        if (notes > 0) h += 8 + notes * kNoteLineH;
    } else {
        for (const InfoLine& l : info_) h += (l.value.empty() ? 1 : 2) * kPopupInfoH;
        h += 24 + kPopupRowH; // gap, buttons
    }
    h += 16;
    return {(kW - kPopupW) / 2, std::max(kHeaderH, (kH - h) / 2), kPopupW, h};
}

SettingsScreen::Action SettingsScreen::TapPopup(int x, int y) {
    const Rect box = PopupRect(PopupLines());
    if (!box.Contains(x, y)) {
        popup_ = Popup::None; // a tap outside cancels
        return Action::Redraw;
    }
    if (popup_ == Popup::DateTime) return TapDateTime(box, x, y);
    const int first = box.y + kPopupRowH;
    if (popup_ == Popup::Choices || popup_ == Popup::Folders) {
        if (y < first) return Action::None;
        const int index = (y - first) / kPopupRowH;
        if (index < 0 || index >= PopupLines()) return Action::None;
        if (popup_ == Popup::Folders) {
            const ListPages pages = FolderPages();
            if (pages.paged && index == pages.per_page) {
                // The turning row: its left third back, its right third on.
                const int third = box.w / 3;
                const int delta = x < box.x + third ? -1 : x >= box.x + box.w - third ? +1 : 0;
                return delta != 0 && TurnFolders(delta) ? Action::Redraw : Action::None;
            }
            if (index >= pages.Size(folder_page_)) return Action::None; // the last page's empty rows
            popup_ = Popup::None;
            picked_folder_ = folders_[pages.First(folder_page_) + index];
            picked_epub_ = folders_epub_;
            return Action::FolderPicked;
        }
        popup_ = Popup::None;
        if (popup_quality_ != rs::Field::Count) {
            rs::SetGlobal(popup_quality_, static_cast<uint8_t>(index));
            changed_quality_ = popup_quality_;
            return Action::QualityChanged;
        }
        ds::Set(popup_setting_, ds::ChoiceValue(popup_setting_, index)); // rows in shown order ("なし" first)
        changed_ = popup_setting_;
        return Action::ValueChanged;
    }
    // Info / confirm: the button row at the bottom.
    const Rect buttons{box.x, box.y + box.h - 16 - kPopupRowH, box.w, kPopupRowH};
    if (!buttons.Contains(x, y)) return Action::None;
    if (popup_ == Popup::Confirm) {
        const bool left = x < box.x + box.w / 2;
        popup_ = Popup::None;
        if (!left) return Action::Redraw;
        if (confirm_ == Confirm::QualityReset) {
            rs::ResetGlobal();
            changed_quality_ = rs::Field::Count;
            return Action::QualityChanged;
        }
        return confirm_ == Confirm::ClearHistory ? Action::ClearHistory : Action::ClearCache;
    }
    popup_ = Popup::None;
    return Action::Redraw;
}

// Row of a step's buttons: +10, +, (the value), -, -10.
Rect SettingsScreen::DateTimeButton(const Rect& box, clock_fields::Field field, int step) const {
    const bool tens = field == clock_fields::Field::Day || field == clock_fields::Field::Minute;
    if ((step == 10 || step == -10) && !tens) return {0, 0, 0, 0};
    const int col_w = (box.w - 2 * kPad) / kDtFields;
    const int x = box.x + kPad + static_cast<int>(field) * col_w;
    const int top = box.y + kPopupRowH + 8 + kDtLabelH;
    int y = top;
    switch (step) {
        case 10: y = top; break;
        case 1: y = top + kDtButtonH; break;
        case -1: y = top + 2 * kDtButtonH + kDtValueH; break;
        default: y = top + 3 * kDtButtonH + kDtValueH; break; // -10
    }
    return {x + 8, y + 4, col_w - 16, kDtButtonH - 8};
}

SettingsScreen::Action SettingsScreen::TapDateTime(const Rect& box, int x, int y) {
    static constexpr int kSteps[] = {10, 1, -1, -10};
    for (int f = 0; f < kDtFields; ++f) {
        const auto field = static_cast<clock_fields::Field>(f);
        for (int step : kSteps) {
            const Rect r = DateTimeButton(box, field, step);
            // The gaps between buttons count as the nearer one (fingers are wide).
            const Rect hit{r.x - 8, r.y - 4, r.w + 16, r.h + 8};
            if (r.w > 0 && hit.Contains(x, y)) {
                clock_edit_ = clock_fields::Step(clock_edit_, field, step);
                return Action::PopupChanged;
            }
        }
    }
    const Rect buttons{box.x, box.y + box.h - 16 - kPopupRowH, box.w, kPopupRowH};
    if (!buttons.Contains(x, y)) return Action::None;
    popup_ = Popup::None;
    return x < box.x + box.w / 2 ? Action::ClockSet : Action::Redraw; // 設定する / やめる
}

void SettingsScreen::DrawDateTime(Canvas& canvas, const Rect& box) const {
    const int col_w = (box.w - 2 * kPad) / kDtFields;
    const int top = box.y + kPopupRowH + 8;
    const int values[] = {clock_edit_.year, clock_edit_.month, clock_edit_.day, clock_edit_.hour,
                          clock_edit_.minute};
    for (int f = 0; f < kDtFields; ++f) {
        const auto field = static_cast<clock_fields::Field>(f);
        const int x = box.x + kPad + f * col_w;
        canvas.DrawTextIn({x, top, col_w, kDtLabelH}, kDtNames[f], kMuted, Align::Center, kSmall);
        char text[24];
        std::snprintf(text, sizeof(text), field == clock_fields::Field::Hour || field == clock_fields::Field::Minute
                                              ? "%02d"
                                              : "%d",
                      values[f]);
        canvas.DrawTextIn({x, top + kDtLabelH + 2 * kDtButtonH, col_w, kDtValueH}, text, kBlack, Align::Center, kLarge,
                          kBold);
        static constexpr int kSteps[] = {10, 1, -1, -10};
        for (int step : kSteps) {
            const Rect r = DateTimeButton(box, field, step);
            if (r.w == 0) continue;
            canvas.StrokeRoundRect(r, kButtonRadius, 2, kBlack);
            const char* label = step == 10 ? "＋10" : step == 1 ? "＋" : step == -1 ? "－" : "－10";
            canvas.DrawTextIn(r, label, kBlack, Align::Center, kLarge);
        }
    }
    const Rect buttons{box.x, box.y + box.h - 16 - kPopupRowH, box.w, kPopupRowH};
    const Rect yes{buttons.x + kPad, buttons.y + 6, buttons.w / 2 - kPad - 8, buttons.h - 12};
    const Rect no{buttons.x + buttons.w / 2 + 8, buttons.y + 6, buttons.w / 2 - kPad - 8, buttons.h - 12};
    canvas.FillRoundRect(yes, kButtonRadius, kBlack);
    canvas.DrawTextIn(yes, "設定する", kWhite);
    canvas.StrokeRoundRect(no, kButtonRadius, 2, kBlack);
    canvas.DrawTextIn(no, "やめる", kBlack);
}

SettingsScreen::Action SettingsScreen::HandleStroke(const Gesture& g) {
    if (!open_) return Action::None;
    if (popup_ != Popup::None) {
        if (popup_ == Popup::Folders && g.kind != GestureKind::Tap) {
            // Swipes page the folders as they page the rows (up / left: on).
            const bool on = g.kind == GestureKind::SwipeUp || g.kind == GestureKind::SwipeLeft;
            const bool back = g.kind == GestureKind::SwipeDown || g.kind == GestureKind::SwipeRight;
            return (on || back) && TurnFolders(on ? +1 : -1) ? Action::Redraw : Action::None;
        }
        if (g.kind != GestureKind::Tap) return Action::None;
        return TapPopup(g.start_x, g.start_y);
    }
    if (g.kind == GestureKind::SwipeUp) return Turn(+1) ? Action::Redraw : Action::None;
    if (g.kind == GestureKind::SwipeDown) return Turn(-1) ? Action::Redraw : Action::None;
    if (g.kind != GestureKind::Tap) return Action::None;
    const int x = g.start_x;
    const int y = g.start_y;
    if (y < kHeaderH) {
        if (!quality_page_) return Action::Close;
        quality_page_ = false; // back to the 読書 tab
        page_ = 0;
        return Action::Redraw;
    }
    if (quality_page_ && y < kListY) return Action::None;
    if (y < kTabsY + kTabsH) {
        const int tab = std::clamp(x * kTabCount / kW, 0, kTabCount - 1);
        if (tab == tab_) return Action::None;
        tab_ = tab;
        page_ = 0;
        return Action::Redraw;
    }
    const std::vector<std::vector<Line>> pages = Pages();
    if (page_ >= static_cast<int>(pages.size())) return Action::None;
    for (const Line& line : pages[page_]) {
        if (y >= line.y && y < line.y + line.h) return TapRow(Rows()[line.row]); // headings: None
    }
    return Action::None;
}

void SettingsScreen::DrawRow(Canvas& canvas, const Row& row, const Rect& r) const {
    if (row.kind == RowKind::Heading) {
        // Small gray text near the bottom of its band, above the group's rows.
        canvas.DrawTextIn({kPad, r.y + r.h - 8 - ui_font::LineHeight(kSmall), kW - 2 * kPad, ui_font::LineHeight(kSmall)},
                          row.label, kMuted, Align::Left, kSmall);
        return;
    }
    const char* label = row.label != nullptr          ? row.label
                        : row.kind == RowKind::Quality ? rs::FieldLabel(row.quality)
                                                       : ds::Label(row.setting);
    canvas.DrawTextIn({kPad, r.y, kW - 2 * kPad, r.h}, label, kBlack, Align::Left);
    const int right = kW - kPad;
    const int cy = r.y + r.h / 2;
    if (IsSwitch(row)) {
        const bool on = row.kind == RowKind::Quality ? rs::GlobalValue(row.quality) != 0 : ds::Get(row.setting) != 0;
        DrawSwitch(canvas, right - kSwitchW, cy - kSwitchH / 2, on);
        return;
    }
    if (row.kind == RowKind::QualityPage || row.kind == RowKind::About) {
        DrawChevron(canvas, right, cy); // opens a page
        return;
    }
    const std::string value = ValueText(row);
    if (value.empty()) return;
    // Two-valued rows that are not on / off (スリープ画面) flip at a tap: no "›".
    const bool opens = row.kind == RowKind::ShelfFolder || row.kind == RowKind::EpubFolder || row.kind == RowKind::DateTime ||
                       (row.kind == RowKind::Setting && ds::ValueCount(row.setting) > 2) ||
                       (row.kind == RowKind::Quality && rs::ValueCount(row.quality) > 2);
    int value_right = right;
    if (opens) {
        DrawChevron(canvas, right, cy);
        value_right = right - icons::kChevronRightW - kChevronGap;
    }
    canvas.DrawTextIn({kW / 2, r.y, value_right - kW / 2, r.h}, value.c_str(), kMuted, Align::Right, kSmall);
}

void SettingsScreen::Draw(Canvas& canvas) const {
    canvas.Fill(kWhite);
    // Header: back arrow and title; the page of rows when there are more.
    canvas.DrawTextIn({kPad, 0, kW - 2 * kPad, kHeaderH}, quality_page_ ? "← 画質の共通設定" : "← 設定", kBlack,
                      Align::Left, kLarge, kBold);
    const std::vector<std::vector<Line>> pages = Pages();
    if (pages.size() > 1) {
        char text[32];
        std::snprintf(text, sizeof(text), "%d/%d", page_ + 1, static_cast<int>(pages.size()));
        canvas.DrawTextIn({kW - kPad - 120, 0, 120, kHeaderH}, text, kBlack, Align::Right, kSmall);
    }
    canvas.FillRect({0, kHeaderH - 2, kW, 2}, kBlack);

    // Category tabs: the chosen one bold and underlined, the others gray. The
    // quality page has a note in their place.
    if (quality_page_) {
        canvas.DrawTextIn({kPad, kTabsY, kW - 2 * kPad, kTabsH}, "本ごとの設定を持たない本に使います。", kMuted,
                          Align::Left, kSmall);
    } else {
        const int tab_w = kW / kTabCount;
        for (int i = 0; i < kTabCount; ++i) {
            const Rect r{i * tab_w, kTabsY, tab_w, kTabsH - kUnderlineH};
            if (i == tab_) {
                canvas.DrawTextIn(r, kTabs[i], kBlack, Align::Center, kLarge, kBold);
                const int text_w = ui_font::TextWidth(kTabs[i], kLarge, kBold);
                const int line_w = text_w + 24;
                canvas.FillRect({r.x + (tab_w - line_w) / 2, kTabsY + kTabsH - kUnderlineH, line_w, kUnderlineH},
                                kBlack);
            } else {
                canvas.DrawTextIn(r, kTabs[i], kMuted, Align::Center);
            }
        }
        canvas.FillRect({0, kTabsY + kTabsH - 1, kW, 1}, kLine);
    }

    // Lines of this page; a divider under each row that another row follows.
    const std::vector<Row>& rows = Rows();
    if (page_ < static_cast<int>(pages.size())) {
        const std::vector<Line>& lines = pages[page_];
        for (size_t i = 0; i < lines.size(); ++i) {
            const Line& line = lines[i];
            const Row& row = rows[line.row];
            DrawRow(canvas, row, {0, line.y, kW, line.h});
            const bool row_follows = i + 1 < lines.size() && rows[lines[i + 1].row].kind != RowKind::Heading;
            if (row.kind != RowKind::Heading && row_follows) {
                canvas.FillRect({kPad, line.y + line.h - 1, kW - 2 * kPad, 1}, kLine);
            }
        }
    }

    if (popup_ != Popup::None) DrawPopup(canvas);
}

// The folders pop-up with more folders than fit: a page of them, then the
// turning row ("前へ" left, "n/m" in the middle, "次へ" right; grey at the ends).
void SettingsScreen::DrawFolderPage(Canvas& canvas, const Rect& box) const {
    const ListPages pages = FolderPages();
    const int first = pages.First(folder_page_);
    const int size = pages.Size(folder_page_);
    int y = box.y + kPopupRowH;
    for (int i = 0; i < size; ++i, y += kPopupRowH) {
        const std::string& name = folders_[first + i];
        DrawRadio(canvas, box.x + kPad, y + (kPopupRowH - kRadio) / 2, name == current_folder_);
        canvas.DrawTextIn({box.x + kPad + kRadio + 18, y, box.w - 2 * kPad - kRadio - 18, kPopupRowH}, name.c_str(),
                          kBlack, Align::Left, kSmall);
        if (i + 1 < size) canvas.FillRect({box.x + kPad, y + kPopupRowH - 1, box.w - 2 * kPad, 1}, kLine);
    }
    const int nav_y = box.y + kPopupRowH + pages.per_page * kPopupRowH;
    canvas.FillRect({box.x + kPad, nav_y, box.w - 2 * kPad, 2}, kBlack);
    const int third = box.w / 3;
    const bool has_prev = folder_page_ > 0;
    const bool has_next = folder_page_ + 1 < pages.PageCount();
    canvas.DrawTextIn({box.x + kPad, nav_y, third - kPad, kPopupRowH}, "前へ", has_prev ? kBlack : kLine, Align::Left);
    canvas.DrawTextIn({box.x + box.w - third, nav_y, third - kPad, kPopupRowH}, "次へ", has_next ? kBlack : kLine,
                      Align::Right);
    char number[24];
    std::snprintf(number, sizeof(number), "%d/%d", folder_page_ + 1, pages.PageCount());
    canvas.DrawTextIn({box.x + third, nav_y, box.w - 2 * third, kPopupRowH}, number, kMuted, Align::Center, kSmall);
}

void SettingsScreen::DrawPopup(Canvas& canvas) const {
    const Rect box = PopupRect(PopupLines());
    canvas.FillRoundRect({box.x + 6, box.y + 6, box.w, box.h}, kPopupRadius, kShadow);
    canvas.FillRoundRect(box, kPopupRadius, kWhite);
    canvas.StrokeRoundRect(box, kPopupRadius, 3, kBlack);
    canvas.DrawTextIn({box.x + kPad, box.y, box.w - 2 * kPad, kPopupRowH}, popup_title_.c_str(), kBlack, Align::Left,
                      kLarge, kBold);
    canvas.FillRect({box.x + kPad, box.y + kPopupRowH - 2, box.w - 2 * kPad, 2}, kBlack);
    int y = box.y + kPopupRowH;

    if (popup_ == Popup::DateTime) {
        DrawDateTime(canvas, box);
        return;
    }
    if (popup_ == Popup::Folders && FolderPages().paged) {
        DrawFolderPage(canvas, box);
        return;
    }
    if (popup_ == Popup::Choices || popup_ == Popup::Folders) {
        const int lines = PopupLines();
        for (int i = 0; i < lines; ++i, y += kPopupRowH) {
            const bool current = popup_ == Popup::Choices ? ChoiceCurrent() == i : folders_[i] == current_folder_;
            const char* text = popup_ == Popup::Choices ? ChoiceLabel(i) : folders_[i].c_str();
            DrawRadio(canvas, box.x + kPad, y + (kPopupRowH - kRadio) / 2, current);
            // Folder names come from the SD card: small font.
            canvas.DrawTextIn({box.x + kPad + kRadio + 18, y, box.w - 2 * kPad - kRadio - 18, kPopupRowH}, text,
                              kBlack, Align::Left, popup_ == Popup::Folders ? kSmall : kLarge);
            if (i + 1 < lines) canvas.FillRect({box.x + kPad, y + kPopupRowH - 1, box.w - 2 * kPad, 1}, kLine);
        }
        if (popup_ == Popup::Choices && popup_quality_ == rs::Field::Count) {
            y += 8;
            for (int i = 0; i < NoteLines(popup_setting_); ++i, y += kNoteLineH) {
                canvas.DrawTextIn({box.x + kPad, y, box.w - 2 * kPad, kNoteLineH}, NoteLine(popup_setting_, i), kMuted,
                                  Align::Left, kSmall);
            }
        }
        return;
    }

    for (const InfoLine& l : info_) {
        canvas.DrawTextIn({box.x + kPad, y, box.w - 2 * kPad, kPopupInfoH}, l.label.c_str(),
                          l.value.empty() ? kBlack : kMuted, Align::Left);
        y += kPopupInfoH;
        if (!l.value.empty()) {
            canvas.DrawTextIn({box.x + kPad + 24, y, box.w - 2 * kPad - 24, kPopupInfoH}, l.value.c_str(), kBlack,
                              Align::Left);
            y += kPopupInfoH;
        }
    }
    const Rect buttons{box.x, box.y + box.h - 16 - kPopupRowH, box.w, kPopupRowH};
    if (popup_ == Popup::Confirm) {
        const Rect yes{buttons.x + kPad, buttons.y + 6, buttons.w / 2 - kPad - 8, buttons.h - 12};
        const Rect no{buttons.x + buttons.w / 2 + 8, buttons.y + 6, buttons.w / 2 - kPad - 8, buttons.h - 12};
        canvas.FillRoundRect(yes, kButtonRadius, kBlack);
        canvas.DrawTextIn(yes, confirm_ == Confirm::QualityReset ? "戻す" : "削除する", kWhite);
        canvas.StrokeRoundRect(no, kButtonRadius, 2, kBlack);
        canvas.DrawTextIn(no, "やめる", kBlack);
    } else {
        const Rect ok{buttons.x + buttons.w / 4, buttons.y + 6, buttons.w / 2, buttons.h - 12};
        canvas.StrokeRoundRect(ok, kButtonRadius, 2, kBlack);
        canvas.DrawTextIn(ok, "閉じる", kBlack);
    }
}

} // namespace ui
