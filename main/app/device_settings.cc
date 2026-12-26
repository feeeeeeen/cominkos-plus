/**
 * @file device_settings.cc
 * @brief Device settings table and its key=value file.
 */

#include "device_settings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace device_settings {

namespace {

struct Info {
    const char* key;   // ComInkOS's key where the setting is the same
    const char* label;
    uint8_t count;
    uint8_t default_value;
    const char* values[13];
};

constexpr const char* kRoles[] = {"戻る", "前のページ", "次のページ", "ホーム", "描き直し", "明るさ＋", "明るさ－", "なし",
                                  "スクリーンショット", "設定", "USB ドライブ", "全画面の描き直し", "スリープ"};
constexpr int kRoleCount = static_cast<int>(ButtonRole::Count);
static_assert(sizeof(kRoles) / sizeof(kRoles[0]) == kRoleCount, "a label for each ButtonRole");
#define ROLE_VALUES                                                                                                  {kRoles[0], kRoles[1], kRoles[2], kRoles[3], kRoles[4], kRoles[5], kRoles[6], kRoles[7], kRoles[8], kRoles[9],      kRoles[10], kRoles[11], kRoles[12]}
#define ROLE(r) static_cast<uint8_t>(ButtonRole::r)

// Keys of the settings merged or removed on 2026-11-25 (file version 3);
// Load() reads them from older files only.
constexpr const char* kOldPowerKey = "shortPwrBtn";       // none, redraw, next, previous, back, sleep
constexpr const char* kOldTouchKey = "touchReaderControls"; // 0 off, 1 on
constexpr const char* kOldNextKey = "pageTurnGesture";    // tap and swipe, tap, swipe, inverted tap, none
constexpr const char* kOldPrevKey = "previousPageGesture";
constexpr const char* kOldHapticKey = "hapticFeedback";   // 0 off, 1 on
constexpr const char* kOldHapticLevelKey = "hapticLevel"; // 0 weak, 1 medium, 2 strong
constexpr const char* kOldBarKey = "statusBarProgress";   // 0 off, 1 on
constexpr const char* kOldBarThicknessKey = "statusBarProgressBarThickness"; // 0 thin, 1 medium, 2 thick

const Info kInfo[kCount] = {
    {"frontlightRestoreOnWake", "起動時にライトを戻す", 2, 1, {"オフ", "オン"}},
    {"pageCacheSave", "ページの保存", 2, 1, {"オフ", "オン"}},
    {"pageCacheLimit", "保存の上限", 5, 1, {"1GB", "2GB", "4GB", "8GB", "上限なし"}},
    // The power key's click takes any role, as the other keys.
    {"powerButtonRole", "電源ボタンの短押し", kRoleCount, ROLE(Redraw), ROLE_VALUES},
    {"buttonBootRole", "BOOT ボタン", kRoleCount, ROLE(Back), ROLE_VALUES},
    // Page turns by default (brightness in ComInkOS).
    {"buttonVolumeUpRole", "音量＋", kRoleCount, ROLE(Previous), ROLE_VALUES},
    {"buttonVolumeDownRole", "音量－", kRoleCount, ROLE(Next), ROLE_VALUES},
    {"buttonTouchHomeRole", "画面下の HOME", kRoleCount, ROLE(Home), ROLE_VALUES},
    {"buttonTouchPrevRole", "画面下の PREV", kRoleCount, ROLE(Previous), ROLE_VALUES},
    {"buttonTouchNextRole", "画面下の NEXT", kRoleCount, ROLE(Next), ROLE_VALUES},
    // Long presses and double taps: the defaults are what these keys did before.
    {"buttonBootLongRole", "BOOT ボタンの長押し", kRoleCount, ROLE(UsbDisk), ROLE_VALUES},
    {"buttonVolumeUpLongRole", "音量＋の長押し", kRoleCount, ROLE(None), ROLE_VALUES},
    {"buttonVolumeDownLongRole", "音量－の長押し", kRoleCount, ROLE(None), ROLE_VALUES},
    {"buttonTouchHomeLongRole", "画面下の HOME の長押し", kRoleCount, ROLE(Settings), ROLE_VALUES},
    {"buttonTouchPrevLongRole", "画面下の PREV の長押し", kRoleCount, ROLE(None), ROLE_VALUES},
    {"buttonTouchNextLongRole", "画面下の NEXT の長押し", kRoleCount, ROLE(None), ROLE_VALUES},
    {"buttonTouchHomeDoubleRole", "画面下の HOME のダブルタップ", kRoleCount, ROLE(FullRefresh), ROLE_VALUES},
    {"buttonTouchPrevDoubleRole", "画面下の PREV のダブルタップ", kRoleCount, ROLE(None), ROLE_VALUES},
    {"buttonTouchNextDoubleRole", "画面下の NEXT のダブルタップ", kRoleCount, ROLE(None), ROLE_VALUES},
    // Right-to-left books: a tap on the left half is the next page by default.
    {"pageTurnTap", "タップでページ送り", 3, 1, {"なし", "左で次のページ", "右で次のページ"}},
    {"pageTurnSwipe", "スワイプでページ送り", 2, 1, {"なし", "あり"}},
    {"vibration", "振動", 4, 1, {"なし", "弱", "中", "強"}},
    {"autoPowerOff", "自動で電源を切るまでの時間", 6, 4, {"しない", "5分", "10分", "15分", "30分", "60分"}},
    // ComInkOS "sleepTimeoutMinutes" holds minutes; this file holds the choice.
    {"autoSleep", "自動でスリープするまでの時間", 7, 4, {"しない", "1分", "3分", "5分", "10分", "15分", "30分"}},
    {"sleepScreen", "スリープ画面", 3, 0, {"ダーク", "ライト", "表紙"}},
    {"xtcStatusBarMode", "ステータスバー", 3, 1, {"表示しない", "下", "上"}},
    {"statusBarChapterPageCount", "ページ数", 2, 1, {"オフ", "オン"}},
    {"statusBarBookProgressPercentage", "読んだ割合", 2, 1, {"オフ", "オン"}},
    {"statusBarProgressBar", "進み具合のバー", 4, 2, {"なし", "細い", "普通", "太い"}},
    {"statusBarBookTitle", "本の題名", 2, 0, {"オフ", "オン"}},
    {"statusBarBattery", "電池", 2, 1, {"オフ", "オン"}},
    {"statusBarClock", "時計", 2, 0, {"オフ", "オン"}},
    {"jpegDecoder", "JPEG展開", 2, 1, {"ソフト", "ハード"}},
    {"sleepMode", "スリープの方式", 2, 1, {"ディープ", "ライト"}},
    // Defaults as shelf::kThumbAutoToneDefault / kThumbDarkenDefault (provisional).
    {"thumbAutoTone", "サムネイルの自動レベル", 6, 2, {"なし", "濃さなし", "濃さ1", "濃さ2", "濃さ3", "濃さ4"}},
    {"thumbDarken", "サムネイルの全体の濃さ", 7, 0, {"なし", "1", "2", "3", "4", "5", "6"}},
    // Held as mV in the file (see Load() / Save()).
    {"panelVcomMv", "画面の VCOM", 7, 0,
     {"端末の値", "-1000 mV", "-1200 mV", "-1400 mV", "-1600 mV", "-1800 mV", "-2000 mV"}},
    {"recentBooksCount", "最近読んだ本の冊数", 3, 1, {"10冊", "20冊", "30冊"}},
    // "書籍" (the EPUB bookshelf, docs/settings-ja.md 2.2).
    {"startScreen", "起動時の画面", 3, 0, {"ホーム", "本棚", "書籍"}},
    // On by default while in development (docs/storage-ja.md).
    {"diagLog", "診断の記録", 2, 1, {"なし", "あり"}},
};

// PanelVcom choices 1..6: kVcomMinMv in kVcomStepMv steps.
constexpr int kVcomMinMv = 1000;
constexpr int kVcomStepMv = 200;
constexpr int kVcomChoices = 6;

constexpr const char* kShelfKey = "bookshelfPath";
// The EPUB bookshelf's folder (stage E4).
constexpr const char* kEpubShelfKey = "epubBookshelfPath";
constexpr const char* kEpubShelfDefault = "/books";
// File format version. 1 (no key): the volume keys defaulted to brightness;
// 2: to page turns, so version-1 files with the old defaults get the new ones.
// 3: settings merged under new keys (kOld*Key above).
constexpr const char* kVersionKey = "settingsVersion";
constexpr int kVersion = 3;
// Last line Save() writes (a comment to older readers): a file that ends
// with it was written to the end.
constexpr const char* kEndMark = "# end";
bool s_upgraded = false;
constexpr const char* kShelfDefault = "/comics";

uint8_t s_values[kCount];
std::string s_shelf = kShelfDefault;
std::string s_epub_shelf = kEpubShelfDefault;
bool s_ready = false;

int Index(Setting s) {
    return static_cast<int>(s);
}

void EnsureReady() {
    if (s_ready) return;
    for (int i = 0; i < kCount; ++i) s_values[i] = kInfo[i].default_value;
    s_shelf = kShelfDefault;
    s_epub_shelf = kEpubShelfDefault;
    s_ready = true;
}

bool ValidFolder(const std::string& f) {
    return !f.empty() && f[0] == '/' && f.find("..") == std::string::npos && f.find('\\') == std::string::npos &&
           (f.size() == 1 || f.back() != '/') && f.size() < 200;
}

std::string Trim(const std::string& s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

} // namespace

uint8_t Get(Setting setting) {
    EnsureReady();
    const int i = Index(setting);
    return i >= 0 && i < kCount ? s_values[i] : 0;
}

void Set(Setting setting, uint8_t value) {
    EnsureReady();
    const int i = Index(setting);
    if (i >= 0 && i < kCount && value < kInfo[i].count) s_values[i] = value;
}

int ValueCount(Setting setting) {
    const int i = Index(setting);
    return i >= 0 && i < kCount ? kInfo[i].count : 0;
}

const char* Label(Setting setting) {
    const int i = Index(setting);
    return i >= 0 && i < kCount ? kInfo[i].label : "?";
}

const char* ValueLabel(Setting setting, uint8_t value) {
    const int i = Index(setting);
    return i >= 0 && i < kCount && value < kInfo[i].count ? kInfo[i].values[value] : "?";
}

namespace {
// The number of the value labelled "なし", or -1.
int NoneValue(Setting setting) {
    const int i = Index(setting);
    if (i < 0 || i >= kCount) return -1;
    for (int v = 0; v < kInfo[i].count; ++v) {
        if (std::strcmp(kInfo[i].values[v], "なし") == 0) return v;
    }
    return -1;
}
} // namespace

uint8_t ChoiceValue(Setting setting, int row) {
    const int none = NoneValue(setting);
    if (none < 0) return static_cast<uint8_t>(row);
    if (row == 0) return static_cast<uint8_t>(none);
    return static_cast<uint8_t>(row <= none ? row - 1 : row); // the ones before "なし" move down a row
}

int ChoiceRow(Setting setting, uint8_t value) {
    const int none = NoneValue(setting);
    if (none < 0) return value;
    if (value == none) return 0;
    return value < none ? value + 1 : value;
}

const char* Key(Setting setting) {
    const int i = Index(setting);
    return i >= 0 && i < kCount ? kInfo[i].key : "";
}

const std::string& ShelfFolder() {
    EnsureReady();
    return s_shelf;
}

bool SetShelfFolder(const std::string& folder) {
    EnsureReady();
    if (!ValidFolder(folder)) return false;
    s_shelf = folder;
    return true;
}

const std::string& EpubShelfFolder() {
    EnsureReady();
    return s_epub_shelf;
}

bool SetEpubShelfFolder(const std::string& folder) {
    EnsureReady();
    if (!ValidFolder(folder)) return false;
    s_epub_shelf = folder;
    return true;
}

ButtonRole Role(Setting key_setting) {
    const uint8_t v = Get(key_setting);
    return v < static_cast<uint8_t>(ButtonRole::Count) ? static_cast<ButtonRole>(v) : ButtonRole::None;
}

TapTurn Tap() {
    const uint8_t v = Get(Setting::TapTurn);
    return v < static_cast<uint8_t>(TapTurn::Count) ? static_cast<TapTurn>(v) : TapTurn::None;
}

uint8_t VibrationIntensity() {
    return Get(Setting::Vibration);
}

bool EnsureSettingsReachable() {
    EnsureReady();
    static constexpr Setting kKeySettings[] = {
        Setting::PowerShort,     Setting::RoleBoot,      Setting::RoleVolumeUp,    Setting::RoleVolumeDown, Setting::RoleTouchHome,
        Setting::RoleTouchPrev,  Setting::RoleTouchNext,   Setting::LongBoot,       Setting::LongVolumeUp,
        Setting::LongVolumeDown, Setting::LongTouchHome,   Setting::LongTouchPrev,  Setting::LongTouchNext,
        Setting::DoubleTouchHome, Setting::DoubleTouchPrev, Setting::DoubleTouchNext,
    };
    for (Setting s : kKeySettings) {
        if (Role(s) == ButtonRole::Settings) return false;
    }
    s_values[Index(Setting::LongTouchHome)] = ROLE(Settings);
    return true;
}

int64_t PageStoreLimitBytes() {
    static constexpr int64_t kGiB = 1024LL * 1024 * 1024;
    static constexpr int64_t kLimits[] = {1 * kGiB, 2 * kGiB, 4 * kGiB, 8 * kGiB, 0};
    return kLimits[Get(Setting::PageStoreLimit)];
}

int AutoSleepMinutes() {
    static constexpr int kMinutes[] = {0, 1, 3, 5, 10, 15, 30};
    return kMinutes[Get(Setting::AutoSleep)];
}

int RecentBooksMax() {
    return 10 * (1 + std::min<int>(Get(Setting::RecentBooks), 2));
}

bool StartAtHome() {
    return Get(Setting::StartScreen) == 0;
}

int StartScreenChoice() {
    return Get(Setting::StartScreen);
}

int AutoPowerOffMinutes() {
    static constexpr int kMinutes[] = {0, 5, 10, 15, 30, 60};
    return kMinutes[Get(Setting::AutoPowerOff)];
}

int PanelVcomOverrideMv() {
    const uint8_t v = Get(Setting::PanelVcom);
    return v == 0 ? 0 : kVcomMinMv + (v - 1) * kVcomStepMv;
}

uint8_t PanelVcomChoice(long mv) {
    if (mv < 0) mv = -mv; // "-1600" as well as "1600"
    if (mv == 0) return 0;
    long step = mv <= kVcomMinMv ? 0 : (mv - kVcomMinMv + kVcomStepMv / 2) / kVcomStepMv; // the nearest
    if (step > kVcomChoices - 1) step = kVcomChoices - 1;
    return static_cast<uint8_t>(step + 1);
}

void Reset() {
    s_ready = false;
    EnsureReady();
}

bool Load(const char* path) {
    Reset();
    s_upgraded = false;
    // Save() removes the file and then renames its ".tmp" into place (FAT
    // does not rename over a file). Cut between the two, only the ".tmp" is
    // left: read that one, when it is whole (it ends with kEndMark), and
    // move it into place.
    char tmp[200];
    std::snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE* f = std::fopen(path, "r");
    const bool from_tmp = f == nullptr;
    if (from_tmp) f = std::fopen(tmp, "r");
    if (f == nullptr) return false;
    int version = 1;
    bool whole = false; // the last line read was kEndMark
    bool seen[kCount] = {};
    // Older files' values of the merged settings, their defaults until read.
    struct Old {
        const char* key;
        int count;
        int value;
    } old[] = {
        {kOldPowerKey, 6, 1}, {kOldTouchKey, 2, 1}, {kOldNextKey, 5, 0},        {kOldPrevKey, 5, 0},
        {kOldHapticKey, 2, 1}, {kOldHapticLevelKey, 3, 0}, {kOldBarKey, 2, 1}, {kOldBarThicknessKey, 3, 1},
    };
    char line[512];
    while (std::fgets(line, sizeof(line), f) != nullptr) {
        const std::string text = Trim(line);
        if (text.empty()) continue;
        whole = text == kEndMark;
        if (text[0] == '#') continue;
        const size_t eq = text.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Trim(text.substr(0, eq));
        const std::string value = Trim(text.substr(eq + 1));
        if (key == kShelfKey) {
            SetShelfFolder(value);
            continue;
        }
        if (key == kEpubShelfKey) {
            SetEpubShelfFolder(value);
            continue;
        }
        if (key == kVersionKey) {
            version = std::atoi(value.c_str());
            continue;
        }
        char* end = nullptr;
        const long v = std::strtol(value.c_str(), &end, 10);
        if (end == value.c_str() || *end != '\0') continue;
        for (Old& o : old) {
            if (key == o.key && v >= 0 && v < o.count) o.value = static_cast<int>(v);
        }
        for (int i = 0; i < kCount; ++i) {
            if (key != kInfo[i].key) continue;
            if (i == Index(Setting::PanelVcom)) {
                s_values[i] = PanelVcomChoice(v); // mV, rounded into the range
                seen[i] = true;
            } else if (v >= 0 && v < kInfo[i].count) {
                s_values[i] = static_cast<uint8_t>(v);
                seen[i] = true;
            }
            break;
        }
    }
    std::fclose(f);
    if (from_tmp) {
        if (!whole) {
            // A ".tmp" whose writing was cut (no file before it): not used.
            Reset();
            return false;
        }
        std::rename(tmp, path); // read all the same when this fails
    }
    if (version < 2) {
        // The old defaults (brightness up / down) become page turns; a role
        // the user chose stays.
        auto upgrade = [](Setting setting, ButtonRole old_default) {
            uint8_t& v = s_values[static_cast<int>(setting)];
            if (v == static_cast<uint8_t>(old_default)) v = kInfo[static_cast<int>(setting)].default_value;
        };
        upgrade(Setting::RoleVolumeUp, ButtonRole::LightUp);
        upgrade(Setting::RoleVolumeDown, ButtonRole::LightDown);
        s_upgraded = true;
    }
    if (version < 3) {
        // The merged settings from their old keys, as near the old behaviour
        // as one setting can be (a new key in the file wins).
        auto put = [&](Setting setting, int v) {
            if (!seen[Index(setting)]) s_values[Index(setting)] = static_cast<uint8_t>(v);
        };
        const int power = old[0].value, touch = old[1].value, next = old[2].value, prev = old[3].value;
        const int haptic = old[4].value, haptic_level = old[5].value, bar = old[6].value, thickness = old[7].value;
        static constexpr ButtonRole kPowerRoles[] = {ButtonRole::None,     ButtonRole::Redraw, ButtonRole::Next,
                                                     ButtonRole::Previous, ButtonRole::Back,   ButtonRole::Sleep};
        put(Setting::PowerShort, static_cast<int>(kPowerRoles[power]));
        // Old gestures: 0 tap and swipe, 1 tap only, 2 swipe only, 3 inverted tap, 4 none.
        auto taps = [](int g) { return g == 0 || g == 1 || g == 3; };
        auto swipes = [](int g) { return g == 0 || g == 2; };
        const bool tap = touch != 0 && (taps(next) || taps(prev));
        const bool inverted = next == 3 || prev == 3;
        put(Setting::TapTurn,
            static_cast<int>(!tap ? TapTurn::None : inverted ? TapTurn::RightNext : TapTurn::LeftNext));
        put(Setting::SwipeTurn, touch != 0 && (swipes(next) || swipes(prev)) ? 1 : 0);
        put(Setting::Vibration, haptic == 0 ? 0 : haptic_level + 1);
        put(Setting::StatusProgress, bar == 0 ? 0 : thickness + 1);
        s_upgraded = true;
    }
    // Hand-edited so that no key opens the settings: HOME's long press does
    // again (the file is written back with it).
    if (EnsureSettingsReachable()) s_upgraded = true;
    return true;
}

bool LoadedOlderFormat() {
    return s_upgraded;
}

bool Save(const char* path) {
    EnsureReady();
    char tmp[200];
    std::snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE* f = std::fopen(tmp, "w");
    if (f == nullptr) return false;
    std::fprintf(f, "# ComInkOS Plus device settings (key=value; docs/settings-ja.md)\n");
    std::fprintf(f, "%s=%d\n", kVersionKey, kVersion);
    std::fprintf(f, "%s=%s\n", kShelfKey, s_shelf.c_str());
    std::fprintf(f, "%s=%s\n", kEpubShelfKey, s_epub_shelf.c_str());
    for (int i = 0; i < kCount; ++i) {
        if (i == Index(Setting::PanelVcom)) {
            std::fprintf(f, "# %s (mV): 0 = %s, %d..%d in %d mV steps\n%s=%d\n", kInfo[i].label,
                         kInfo[i].values[0], kVcomMinMv, kVcomMinMv + (kVcomChoices - 1) * kVcomStepMv, kVcomStepMv,
                         kInfo[i].key, PanelVcomOverrideMv());
            continue;
        }
        std::fprintf(f, "# %s: %d = %s", kInfo[i].label, 0, kInfo[i].values[0]);
        for (int v = 1; v < kInfo[i].count; ++v) std::fprintf(f, ", %d = %s", v, kInfo[i].values[v]);
        std::fprintf(f, "\n%s=%u\n", kInfo[i].key, static_cast<unsigned>(s_values[i]));
    }
    std::fprintf(f, "%s\n", kEndMark); // the file is whole (Load() of a left-over ".tmp")
    const bool ok = std::ferror(f) == 0;
    if (std::fclose(f) != 0 || !ok) {
        std::remove(tmp);
        return false;
    }
    std::remove(path);
    return std::rename(tmp, path) == 0;
}

} // namespace device_settings
