/**
 * @file settings_screen.h
 * @brief Device settings screen (HOME long press), after ComInkOS's
 *        SettingsActivity, drawn as in docs/ui-ja.md: a
 *        header, category tabs (表示 / 読書 / 操作 / システム) and the rows of
 *        the chosen category in groups under small headings, on the
 *        684 x 1216 touch screen. A row has its name on the left; on the
 *        right a switch (on / off rows), the value and "›" (rows with
 *        choices), or "›" alone (rows that open a page).
 *
 * A two-valued row flips at a tap; a row with more choices opens a list of
 * them (a tap picks one, a tap outside cancels); action rows ask the caller
 * (clear the reading cache after a confirmation, show "about", pick the
 * bookshelf folder). Rows that do not fit page with up / down swipes.
 *
 * "日付と時刻" (システム) opens a pop-up with + / - buttons for the year,
 * month, day, hour and minute (docs/settings-ja.md); the caller writes the
 * clock on Action::ClockSet.
 *
 * "画質の共通設定" (読書) opens a page of the image quality fields' common
 * values (reading_settings: the default of every book without its own
 * settings); the header goes back to the tabs.
 *
 * The screen changes device_settings values itself; the caller saves and
 * applies them on Action::ValueChanged, and draws the screen into the frame
 * (Draw()) and updates the panel.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "canvas.h"
#include "clock_fields.h"
#include "device_settings.h"
#include "gesture.h"
#include "popup_pages.h"
#include "reading_settings.h"

namespace ui {

class SettingsScreen {
public:
    enum class Action : uint8_t {
        None,         // nothing happened
        Redraw,       // the screen changed: draw it again
        Close,        // leave the settings
        ValueChanged, // a device setting changed (ChangedSetting()): save, apply, redraw
        ClearCache,   // the user confirmed: clear the reading cache, then ShowMessage()
        ClearHistory, // the user confirmed: clear the books read lately (and their large covers), then ShowMessage()
        About,        // show ShowInfo() with the device information
        PickFolder,   // show ShowFolders() with the folders to pick from
        FolderPicked, // PickedFolder() is the new bookshelf folder (PickedEpubFolder(): the EPUB one's): save, apply, redraw
        PickEpubFolder, // show ShowFolders(..., true) for the EPUB bookshelf "書籍" (stage E4)
        QualityChanged, // a common image quality value changed (or all were reset): save, redraw
        PopupChanged, // a value in the date and time pop-up changed: draw, update PopupArea() alone
        ClockSet,     // the user set the date and time (ClockValue()): write the clock, redraw
    };

    struct InfoLine {
        std::string label;
        std::string value;
    };

    void Open();
    void Close() { open_ = false; }
    bool IsOpen() const { return open_; }

    /** @brief A finished touch stroke (tap or swipe). */
    Action HandleStroke(const Gesture& g);
    /** @brief A page of rows up or down (keys); false when there is none. */
    bool Turn(int delta);

    device_settings::Setting ChangedSetting() const { return changed_; }
    /** @brief The common quality field changed (Field::Count: all were reset). */
    reading_settings::Field ChangedQuality() const { return changed_quality_; }
    const std::string& PickedFolder() const { return picked_folder_; }
    /** @brief The folder picked is the EPUB bookshelf's (Action::FolderPicked). */
    bool PickedEpubFolder() const { return picked_epub_; }
    /** @brief The date and time the user set (Action::ClockSet); seconds 0. */
    const clock_fields::DateTime& ClockValue() const { return clock_edit_; }

    /**
     * @brief The clock for the "日付と時刻" row (set before Draw()): `valid`
     *        false = never set (the row says so); `now` is then where the
     *        pop-up starts (the firmware's build time).
     */
    void SetClock(bool valid, const clock_fields::DateTime& now) {
        clock_valid_ = valid;
        clock_now_ = now;
    }
    /** @brief The pop-up's area (Action::PopupChanged). */
    Rect PopupArea() const { return PopupRect(PopupLines()); }

    /** @brief Pop-ups the caller fills (Action::About, ClearCache, PickFolder). */
    void ShowInfo(const char* title, const std::vector<InfoLine>& lines);
    void ShowMessage(const char* title, const std::string& text);
    void ShowFolders(const std::vector<std::string>& folders, const std::string& current, bool epub = false);

    void Draw(Canvas& canvas) const;

private:
    enum class RowKind : uint8_t {
        Heading, // a group's heading (label): not a row, taps do nothing
        Setting,
        ShelfFolder,
        EpubFolder, // "書籍のフォルダ" (stage E4)
        ClearCache,
        ClearHistory, // "履歴を消す": the books read lately
        About,
        QualityPage,
        Quality,
        QualityReset,
        DateTime, // "日付と時刻": the clock, set in a pop-up
    };
    struct Row {
        RowKind kind;
        device_settings::Setting setting;
        const char* label; // nullptr = device_settings::Label() / reading_settings::FieldLabel()
        reading_settings::Field quality = reading_settings::Field::Count; // RowKind::Quality
    };
    enum class Popup : uint8_t { None, Choices, Confirm, Info, Folders, DateTime };
    enum class Confirm : uint8_t { ClearCache, QualityReset, ClearHistory };

    // One line of a page: a row or a heading, at y with height h.
    struct Line {
        int row = 0; // index in Rows()
        int y = 0;
        int h = 0;
    };

    // The choices pop-up: a device setting, or a common quality field.
    int ChoiceCount() const;
    const char* ChoiceLabel(int index) const;
    int ChoiceCurrent() const;

    const std::vector<Row>& Rows() const;
    /** @brief The lines of every page (a heading never ends a page). */
    std::vector<std::vector<Line>> Pages() const;
    int PageCount() const;
    /** @brief Whether the row is drawn as a switch (two values, the second "オン" / "あり"). */
    bool IsSwitch(const Row& row) const;
    Rect PopupRect(int lines) const;
    int PopupLines() const;
    /** @brief The folders pop-up's pages (all on one while they fit). */
    ListPages FolderPages() const;
    /** @brief Turn the folders pop-up's page; false when there is none that way. */
    bool TurnFolders(int delta);
    std::string ValueText(const Row& row) const;
    Action TapRow(const Row& row);
    Action TapPopup(int x, int y);
    void DrawFolderPage(Canvas& canvas, const Rect& box) const;
    Action TapDateTime(const Rect& box, int x, int y);
    // The date and time pop-up's + / - buttons: step 1 or 10 (day and minute only).
    Rect DateTimeButton(const Rect& box, clock_fields::Field field, int step) const;
    void DrawDateTime(Canvas& canvas, const Rect& box) const;
    void DrawRow(Canvas& canvas, const Row& row, const Rect& r) const;
    void DrawPopup(Canvas& canvas) const;

    friend struct SettingsScreenTest; // test/host/settings_sample.cpp

    bool open_ = false;
    int tab_ = 0;
    int page_ = 0;
    bool quality_page_ = false; // "画質の共通設定" shown in place of the tabs
    device_settings::Setting changed_ = device_settings::Setting::Count;
    reading_settings::Field changed_quality_ = reading_settings::Field::Count;
    std::string picked_folder_;
    bool picked_epub_ = false;
    bool folders_epub_ = false; // the folders pop-up is the EPUB bookshelf's

    Popup popup_ = Popup::None;
    device_settings::Setting popup_setting_ = device_settings::Setting::Count;
    reading_settings::Field popup_quality_ = reading_settings::Field::Count; // Count: popup_setting_
    Confirm confirm_ = Confirm::ClearCache;
    std::string popup_title_;
    std::vector<InfoLine> info_;
    std::vector<std::string> folders_;
    std::string current_folder_;
    int folder_page_ = 0; // the folders pop-up's page shown
    bool clock_valid_ = false;
    clock_fields::DateTime clock_now_;
    clock_fields::DateTime clock_edit_; // the date and time pop-up's values
};

} // namespace ui
