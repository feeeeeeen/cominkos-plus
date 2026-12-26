// PC check of main/viewer/reading_settings (MSVC, see build.cmd):
//   settings_test TEMPDIR
// Checks defaults, value limits, global save / load round trip (and that a
// missing or foreign file leaves the defaults), and the per-book override
// block (round trip, unknown magic, short block, out-of-range values).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "clock_fields.h"
#include "device_settings.h"
#include "popup_pages.h"
#include "reading_settings.h"
#include "spread_turn.h"

using reading_settings::Field;
namespace rs = reading_settings;

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: settings_test TEMPDIR\n");
        return 2;
    }
    const std::string file = std::string(argv[1]) + "/settings_test.bin";
    std::remove(file.c_str());

    // A pop-up's list in pages (main/ui/popup_pages.h).
    {
        const ui::ListPages few = ui::ListPages::Split(4, 13);
        Check(!few.paged && few.Rows() == 4 && few.PageCount() == 1 && few.Size(0) == 4, "pages: few items on one page");
        const ui::ListPages full = ui::ListPages::Split(13, 13);
        Check(!full.paged && full.Rows() == 13 && full.PageOf(12) == 0, "pages: as many as fit on one page");
        const ui::ListPages many = ui::ListPages::Split(30, 13);
        Check(many.paged && many.per_page == 12 && many.Rows() == 13 && many.PageCount() == 3, "pages: 30 items, 12 a page");
        Check(many.First(1) == 12 && many.Size(1) == 12 && many.First(2) == 24 && many.Size(2) == 6,
              "pages: the first item and the size of each page");
        Check(many.PageOf(11) == 0 && many.PageOf(12) == 1 && many.PageOf(29) == 2 && many.PageOf(30) == 0 &&
                  many.PageOf(-1) == 0,
              "pages: the page of an item (out of range: the first)");
        Check(many.Clamp(-1) == 0 && many.Clamp(5) == 2, "pages: clamped page numbers");
        const ui::ListPages exact = ui::ListPages::Split(24, 13);
        Check(exact.PageCount() == 2 && exact.Size(1) == 12, "pages: an exact multiple");
        const ui::ListPages none = ui::ListPages::Split(0, 13);
        Check(!none.paged && none.Rows() == 0 && none.PageCount() == 1 && none.Size(0) == 0, "pages: no items");
    }

    rs::ResetGlobal();
    rs::ClearOverrides();
    // 2026-12-13: 余白カット あり, 縮小 PPA, シャープ なし, 自動レベル 濃さ1,
    // 全体の濃さ 1, ディザ 誤差拡散, 画像の位置 中央, 残像の消去 毎ページ,
    // 波形 強め, 見開き分割 なし.
    Check(rs::Get(Field::ImageTrim) == 1 && rs::Get(Field::ImageResize) == 1 &&
              rs::Get(Field::ImageSharpen) == 0 && rs::Get(Field::ImageTone) == 2 &&
              rs::Get(Field::ImageDarken) == 1 && rs::Get(Field::ImageDither) == 1 &&
              rs::Get(Field::ImagePosition) == 0 && rs::Get(Field::CleanEvery) == 0 &&
              rs::Get(Field::Waveform) == 3 && rs::Get(Field::ImageSplit) == 0 &&
              rs::Get(Field::PageRefresh) == 1 && rs::Get(Field::ImageContrast) == 0 &&
              rs::Get(Field::ImageWhite) == 0 && rs::Get(Field::JpegDecode) == 0,
          "defaults (as chosen on 2026-12-13)");
    rs::SetGlobal(Field::ImageContrast, 3);
    rs::SetGlobal(Field::PageRefresh, 0);
    rs::SetOverride(Field::ImageWhite, 1);
    Check(rs::Get(Field::ImageContrast) == 0 && rs::Get(Field::PageRefresh) == 1 && !rs::HasOverrides() &&
              rs::IsRetired(Field::JpegDecode) && !rs::IsRetired(Field::ImageTone),
          "retired fields keep their value");
    Check(!rs::LoadGlobal(file.c_str()) && rs::Get(Field::CleanEvery) == 0, "missing file keeps defaults");

    rs::SetGlobal(Field::ImageDarken, 4);
    rs::SetGlobal(Field::ImageDither, 2);
    rs::SetGlobal(Field::Waveform, 9);  // out of range: ignored
    Check(rs::GlobalValue(Field::Waveform) == 3, "out-of-range global ignored");
    Check(rs::SaveGlobal(file.c_str()), "save");
    rs::ResetGlobal();
    Check(rs::Get(Field::ImageDarken) == 1, "reset");
    Check(rs::LoadGlobal(file.c_str()), "load");
    Check(rs::Get(Field::ImageDarken) == 4 && rs::Get(Field::ImageDither) == 2, "round trip values");

    // Waveform "強め" (3): the numbers before stay; 4 is out of range.
    Check(rs::ValueCount(Field::Waveform) == 4 && std::strcmp(rs::ValueLabel(Field::Waveform, 3), "強め") == 0 &&
              std::strcmp(rs::ValueLabel(Field::Waveform, 2), "8階調") == 0,
          "waveform values");
    rs::SetGlobal(Field::Waveform, 3);
    Check(rs::SaveGlobal(file.c_str()), "save waveform 3");
    rs::ResetGlobal();
    Check(rs::LoadGlobal(file.c_str()) && rs::Get(Field::Waveform) == 3, "waveform 3 round trip");
    rs::SetGlobal(Field::Waveform, 4);
    Check(rs::GlobalValue(Field::Waveform) == 3, "waveform 4 ignored");
    rs::SetOverride(Field::Waveform, 3);
    Check(rs::Get(Field::Waveform) == 3, "waveform 3 per book");
    rs::ClearOverrides();
    rs::SetGlobal(Field::Waveform, 1);
    Check(rs::SaveGlobal(file.c_str()), "save (waveform back to 1)");

    // A save cut between remove() and rename(): only the finished ".tmp" is
    // left. It is read and moved into place.
    const std::string file_tmp = file + ".tmp";
    std::remove(file_tmp.c_str());
    Check(std::rename(file.c_str(), file_tmp.c_str()) == 0, "(set up: only the .tmp left)");
    rs::ResetGlobal();
    Check(rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageDarken) == 4 && rs::Get(Field::ImageDither) == 2,
          "missing file: its .tmp is read");
    FILE* moved = std::fopen(file.c_str(), "rb");
    FILE* left = std::fopen(file_tmp.c_str(), "rb");
    Check(moved != nullptr && left == nullptr, ".tmp moved into place");
    if (moved != nullptr) std::fclose(moved);
    if (left != nullptr) std::fclose(left);
    // A ".tmp" that is not a whole file (cut while it was written, no file
    // before it) is not used.
    std::remove(file.c_str());
    if (FILE* t = std::fopen(file_tmp.c_str(), "wb")) {
        std::fwrite("CIPS\x01", 1, 5, t);
        std::fclose(t);
    }
    Check(!rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageDarken) == 1, "cut .tmp -> defaults");
    // The file wins over a left-over ".tmp".
    rs::SetGlobal(Field::ImageDarken, 2);
    Check(rs::SaveGlobal(file.c_str()), "(set up: save)");
    Check(std::rename(file.c_str(), file_tmp.c_str()) == 0, "(set up: that save as the .tmp)");
    rs::SetGlobal(Field::ImageDarken, 5);
    {
        // SaveGlobal() would replace the .tmp: write the file by hand from a save elsewhere.
        const std::string other = file + ".other";
        Check(rs::SaveGlobal(other.c_str()) && std::rename(other.c_str(), file.c_str()) == 0, "(set up: the file)");
    }
    rs::ResetGlobal();
    Check(rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageDarken) == 5, "the file wins over a left-over .tmp");
    std::remove(file_tmp.c_str());

    FILE* f = std::fopen(file.c_str(), "wb");
    std::fputs("not a settings file", f);
    std::fclose(f);
    Check(!rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageDarken) == 1, "foreign file -> defaults");
    std::remove(file.c_str());

    rs::ResetGlobal();
    rs::SetGlobal(Field::ImageTrim, 1);
    rs::SetOverride(Field::ImageTrim, 0);
    rs::SetOverride(Field::PageRefresh, 1);
    rs::SetOverride(Field::ImageSharpen, 7);  // out of range: ignored
    Check(rs::Get(Field::ImageTrim) == 0 && rs::GlobalValue(Field::ImageTrim) == 1, "override wins");
    Check(rs::Get(Field::ImageSharpen) == rs::GlobalValue(Field::ImageSharpen), "out-of-range override ignored");
    // A book with its own settings holds every field: later common changes
    // leave it as it is.
    Check(rs::IsOverridden(Field::ImageDarken) && !rs::DiffersFromGlobal(Field::ImageDarken) &&
              rs::DiffersFromGlobal(Field::ImageTrim),
          "own settings hold every field");
    rs::SetGlobal(Field::ImageDarken, 3);
    Check(rs::Get(Field::ImageDarken) == 1 && rs::DiffersFromGlobal(Field::ImageDarken),
          "common change leaves the book");
    rs::ApplyToGlobal();
    Check(rs::GlobalValue(Field::ImageDarken) == 1 && rs::GlobalValue(Field::ImageTrim) == 0 &&
              rs::HasOverrides() && !rs::DiffersFromGlobal(Field::ImageTrim),
          "apply to common");
    rs::SetGlobal(Field::ImageTrim, 1);
    uint8_t block[rs::kBlockSize];
    Check(rs::WriteBlock(block) == rs::kBlockSize, "block size");
    rs::ClearOverrides();
    Check(!rs::HasOverrides() && rs::Get(Field::ImageTrim) == 1, "clear overrides");
    rs::ReadBlock(block, sizeof(block));
    Check(rs::Get(Field::ImageTrim) == 0 && rs::Get(Field::PageRefresh) == 1 && rs::HasOverrides(),
          "block round trip");
    uint8_t bad[rs::kBlockSize];
    std::memcpy(bad, block, sizeof(bad));
    bad[0] ^= 0xFF;
    rs::ReadBlock(bad, sizeof(bad));
    Check(!rs::HasOverrides(), "unknown block magic -> no overrides");
    // A block from before the last field was added: the fields it has are
    // kept, the newest one takes the common value.
    rs::SetOverride(Field::ImageTrim, 0);
    rs::SetOverride(Field::PageRefresh, 1);
    const auto last = static_cast<Field>(rs::kFieldCount - 1); // the newest field
    rs::SetOverride(last, 1);
    rs::WriteBlock(block);
    rs::ReadBlock(block, rs::kBlockSize - 1);
    Check(rs::Get(Field::ImageTrim) == 0 && rs::IsOverridden(Field::PageRefresh) &&
              rs::Get(last) == rs::GlobalValue(last),
          "older (shorter) block keeps its fields");
    // A block from before every field was kept (only the changed ones).
    {
        uint8_t partial[rs::kBlockSize] = {};
        partial[0] = block[0];
        partial[1] = static_cast<uint8_t>(1u << static_cast<int>(Field::ImageTrim));
        rs::SetGlobal(Field::ImageDither, 2);
        rs::ReadBlock(partial, sizeof(partial));
        Check(rs::Get(Field::ImageTrim) == 0 && rs::IsOverridden(Field::ImageDither) &&
                  rs::Get(Field::ImageDither) == 2,
              "partial block completed from the common values");
        rs::SetGlobal(Field::ImageDither, 0);
        Check(rs::Get(Field::ImageDither) == 2, "completed block keeps its look");
    }
    rs::ReadBlock(block, 2);
    Check(!rs::HasOverrides(), "truncated block -> no overrides");
    rs::ClearOverrides();
    rs::SetOverride(Field::ImageTrim, 0);
    rs::SetOverride(Field::PageRefresh, 1);
    rs::WriteBlock(block);
    std::memcpy(bad, block, sizeof(bad));
    bad[3 + static_cast<int>(Field::PageRefresh)] = 200;
    rs::ReadBlock(bad, sizeof(bad));
    Check(rs::Get(Field::ImageTrim) == 0 && rs::Get(Field::PageRefresh) == rs::GlobalValue(Field::PageRefresh),
          "bad value in block dropped, others kept");
    for (int i = 0; i < rs::kFieldCount; ++i) {
        const auto field = static_cast<Field>(i);
        for (int v = 0; v < rs::ValueCount(field); ++v) {
            if (std::strcmp(rs::ValueLabel(field, static_cast<uint8_t>(v)), "?") == 0 ||
                rs::ValueLabel(field, static_cast<uint8_t>(v)) == nullptr) {
                Check(false, "every value has a label");
            }
        }
    }
    // The format before the 2026-11-23 cleanup (file version 1, block 0x81)
    // is converted once (docs/settings-ja.md 3.6).
    rs::ClearOverrides();
    {
        constexpr int C = static_cast<int>(Field::ImageContrast), W = static_cast<int>(Field::ImageWhite),
                      D = static_cast<int>(Field::ImageDither), R = static_cast<int>(Field::ImageResize),
                      T = static_cast<int>(Field::ImageTrim), P = static_cast<int>(Field::PageRefresh),
                      E = static_cast<int>(Field::CleanEvery), J = static_cast<int>(Field::JpegDecode),
                      L = static_cast<int>(Field::ImageTone), K = static_cast<int>(Field::ImageDarken);
        // Earlier defaults: every field 0 but PageRefresh 1, CleanEvery 2, Waveform 1.
        auto old_values = [&](uint8_t* v) {
            std::memset(v, 0, rs::kFieldCount);
            v[P] = 1;
            v[E] = 2;
            v[static_cast<int>(Field::Waveform)] = 1;
        };
        auto write_v1 = [&](const uint8_t* v, int count) {
            FILE* out = std::fopen(file.c_str(), "wb");
            const uint8_t head[6] = {'C', 'I', 'P', 'S', 1, static_cast<uint8_t>(count)};
            std::fwrite(head, 1, 6, out);
            std::fwrite(v, 1, count, out);
            std::fclose(out);
        };
        uint8_t v[rs::kFieldCount];
        old_values(v);
        v[C] = 3; v[W] = 2; v[D] = 1; v[R] = 0; v[T] = 1; v[P] = 0; v[E] = 3; v[J] = 1;
        write_v1(v, rs::kFieldCount);
        Check(rs::LoadGlobal(file.c_str()) && rs::LoadedOlderFormat(), "v1 file read and marked older");
        Check(rs::Get(Field::ImageTone) == 3 && rs::Get(Field::ImageDarken) == 0 && rs::Get(Field::ImageContrast) == 0 &&
                  rs::Get(Field::ImageWhite) == 0 && rs::Get(Field::JpegDecode) == 0 &&
                  rs::Get(Field::PageRefresh) == 1 && rs::Get(Field::CleanEvery) == 0 &&
                  rs::Get(Field::ImageResize) == 0 && rs::Get(Field::ImageDither) == 1 && rs::Get(Field::ImageTrim) == 1,
              "v1 file converted");
        Check(rs::SaveGlobal(file.c_str()) && rs::LoadGlobal(file.c_str()) && !rs::LoadedOlderFormat() &&
                  rs::Get(Field::ImageTone) == 3 && rs::Get(Field::CleanEvery) == 0 && rs::Get(Field::ImageResize) == 0,
              "converted file saved as v2, not converted again");
        // コントラスト without 自動レベル -> 自動レベル / 全体の濃さ (table rows).
        static const uint8_t kTone[] = {0, 1, 2, 3, 5, 5, 5};
        static const uint8_t kDarken[] = {0, 0, 0, 0, 0, 2, 3};
        bool rows_ok = true;
        for (int c = 0; c <= 6; ++c) {
            old_values(v);
            v[C] = static_cast<uint8_t>(c);
            write_v1(v, rs::kFieldCount);
            rows_ok = rows_ok && rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageTone) == kTone[c] &&
                      rs::Get(Field::ImageDarken) == kDarken[c] && rs::Get(Field::ImageContrast) == 0;
        }
        Check(rows_ok, "v1 contrast 0..6 -> auto levels / darkness");
        old_values(v);
        v[C] = 5; v[K] = 4;
        write_v1(v, rs::kFieldCount);
        Check(rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageTone) == 5 && rs::Get(Field::ImageDarken) == 4,
              "v1 contrast 5 keeps a darker 全体の濃さ");
        old_values(v);
        v[C] = 4; v[L] = 2;
        write_v1(v, rs::kFieldCount);
        Check(rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageTone) == 2 && rs::Get(Field::ImageDarken) == 0,
              "v1 contrast unused with auto levels on");
        static const uint8_t kResize[] = {0, 2, 0, 1};
        bool resize_ok = true;
        for (int r = 0; r < 4; ++r) {
            old_values(v);
            v[R] = static_cast<uint8_t>(r);
            write_v1(v, rs::kFieldCount);
            resize_ok = resize_ok && rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageResize) == kResize[r];
        }
        Check(resize_ok, "v1 resize: one core -> both cores, Lanczos / PPA renumbered");
        // A v1 file from before 自動レベル (11 fields): no levels then.
        old_values(v);
        v[C] = 2;
        write_v1(v, L);
        Check(rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageTone) == 2 && rs::Get(Field::ImageResize) == 0,
              "short v1 file converted with the earlier defaults");
        old_values(v);
        write_v1(v, L);
        Check(rs::LoadGlobal(file.c_str()) && rs::Get(Field::ImageTone) == 0,
              "short v1 file without contrast: no levels");
        std::remove(file.c_str());

        // Blocks.
        rs::ResetGlobal();
        uint8_t ob[rs::kBlockSize];
        old_values(v);
        v[C] = 6; v[R] = 1; v[P] = 0; v[E] = 4; v[J] = 1; v[W] = 1;
        ob[0] = 0x81;
        ob[1] = 0xFF;
        ob[2] = 0xFF;
        std::memcpy(ob + 3, v, rs::kFieldCount);
        rs::ReadBlock(ob, sizeof(ob));
        Check(rs::HasOverrides() && rs::Get(Field::ImageTone) == 5 && rs::Get(Field::ImageDarken) == 3 &&
                  rs::Get(Field::ImageResize) == 2 && rs::Get(Field::CleanEvery) == 0 &&
                  rs::Get(Field::PageRefresh) == 1 && rs::Get(Field::JpegDecode) == 0 && rs::Get(Field::ImageWhite) == 0,
              "v1 block converted");
        uint8_t nb[rs::kBlockSize];
        rs::WriteBlock(nb);
        rs::ReadBlock(nb, sizeof(nb));
        Check(nb[0] == 0x82 && rs::Get(Field::ImageResize) == 2 && rs::Get(Field::ImageTone) == 5 &&
                  rs::Get(Field::CleanEvery) == 0,
              "converted block written as 0x82, not converted again");
        // A v1 block with only the changed fields.
        std::memset(ob, 0, sizeof(ob));
        ob[0] = 0x81;
        ob[1] = static_cast<uint8_t>((1u << C) | (1u << P));
        ob[3 + C] = 4;
        ob[3 + P] = 0;
        rs::SetGlobal(Field::ImageDither, 2);
        rs::ReadBlock(ob, sizeof(ob));
        Check(rs::Get(Field::ImageTone) == 5 && rs::Get(Field::ImageDarken) == 0 && rs::Get(Field::CleanEvery) == 0 &&
                  rs::Get(Field::ImageDither) == 2 && rs::Get(Field::ImageResize) == rs::GlobalValue(Field::ImageResize),
              "partial v1 block converted and completed");
        rs::ClearOverrides();
        rs::ResetGlobal();
    }
    // Device settings (main/app/device_settings): key=value file.
    namespace ds = device_settings;
    const std::string dev = std::string(argv[1]) + "/device_test.txt";
    std::remove(dev.c_str());
    Check(!ds::Load(dev.c_str()) && ds::ShelfFolder() == "/comics" &&
              ds::Get(ds::Setting::AutoPowerOff) == 4 && ds::Role(ds::Setting::RoleBoot) == ds::ButtonRole::Back,
          "device: missing file keeps defaults");
    ds::Set(ds::Setting::PageStoreLimit, 4);
    ds::Set(ds::Setting::Vibration, 9); // out of range: ignored
    Check(ds::SetShelfFolder("/マンガ/新刊") && !ds::SetShelfFolder("comics") && !ds::SetShelfFolder("/a/../b") &&
              !ds::SetShelfFolder("/a/"),
          "device: shelf folder checks");
    ds::Set(ds::Setting::RoleVolumeUp, static_cast<uint8_t>(ds::ButtonRole::Next));
    Check(ds::Save(dev.c_str()), "device: save");
    ds::Reset();
    Check(ds::Load(dev.c_str()) && ds::ShelfFolder() == "/マンガ/新刊" && ds::PageStoreLimitBytes() == 0 &&
              ds::Get(ds::Setting::Vibration) == 1 && ds::Role(ds::Setting::RoleVolumeUp) == ds::ButtonRole::Next,
          "device: round trip");
    // A save cut between remove() and rename(): only the finished ".tmp" is
    // left. It is read and moved into place.
    const std::string dev_tmp = dev + ".tmp";
    std::remove(dev_tmp.c_str());
    Check(std::rename(dev.c_str(), dev_tmp.c_str()) == 0, "device: (set up: only the .tmp left)");
    ds::Reset();
    Check(ds::Load(dev.c_str()) && ds::ShelfFolder() == "/マンガ/新刊" && ds::PageStoreLimitBytes() == 0 &&
              ds::Role(ds::Setting::RoleVolumeUp) == ds::ButtonRole::Next && !ds::LoadedOlderFormat(),
          "device: missing file: its .tmp is read");
    {
        FILE* moved = std::fopen(dev.c_str(), "r");
        FILE* left = std::fopen(dev_tmp.c_str(), "r");
        Check(moved != nullptr && left == nullptr, "device: .tmp moved into place");
        if (moved != nullptr) std::fclose(moved);
        if (left != nullptr) std::fclose(left);
    }
    // A ".tmp" cut while it was written (no file before it) is not used.
    std::remove(dev.c_str());
    if (FILE* f = std::fopen(dev_tmp.c_str(), "w")) {
        std::fprintf(f, "settingsVersion=2\nbookshelfPath=/cut\npageCacheLimit=4\n");
        std::fclose(f);
    }
    Check(!ds::Load(dev.c_str()) && ds::ShelfFolder() == "/comics" && ds::Get(ds::Setting::PageStoreLimit) == 1,
          "device: cut .tmp -> defaults");
    std::remove(dev_tmp.c_str());
    if (FILE* f = std::fopen(dev.c_str(), "w")) {
        std::fprintf(f, "# hand-edited\nautoPowerOff = 2\r\nshortPwrBtn=99\nnoSuchKey=1\nhapticLevel=x\n"
                        "bookshelfPath=/本\n");
        std::fclose(f);
    }
    Check(ds::Load(dev.c_str()) && ds::AutoPowerOffMinutes() == 10 && ds::Role(ds::Setting::PowerShort) == ds::ButtonRole::Redraw &&
              ds::Get(ds::Setting::Vibration) == 1 && ds::ShelfFolder() == "/本",
          "device: hand edits, bad values and unknown keys");
    // Format version 1 (no settingsVersion): the old brightness defaults of
    // the volume keys become page turns; a role chosen by hand stays.
    // (LightUp = 5, LightDown = 6, Back = 0 in ButtonRole.)
    if (FILE* f = std::fopen(dev.c_str(), "w")) {
        std::fprintf(f, "buttonVolumeUpRole=5\nbuttonVolumeDownRole=0\n");
        std::fclose(f);
    }
    Check(ds::Load(dev.c_str()) && ds::LoadedOlderFormat() &&
              ds::Role(ds::Setting::RoleVolumeUp) == ds::ButtonRole::Previous &&
              ds::Role(ds::Setting::RoleVolumeDown) == ds::ButtonRole::Back,
          "device: version 1 file upgraded (default roles only)");
    Check(ds::Save(dev.c_str()) && ds::Load(dev.c_str()) && !ds::LoadedOlderFormat() &&
              ds::Role(ds::Setting::RoleVolumeUp) == ds::ButtonRole::Previous,
          "device: saved again as version 3");
    ds::Set(ds::Setting::RoleVolumeUp, static_cast<uint8_t>(ds::ButtonRole::LightUp));
    Check(ds::Save(dev.c_str()) && ds::Load(dev.c_str()) &&
              ds::Role(ds::Setting::RoleVolumeUp) == ds::ButtonRole::LightUp,
          "device: brightness chosen in version 2 stays");
    // Bookshelf thumbnail tone and the JPEG decoder.
    ds::Reset();
    Check(ds::Get(ds::Setting::ThumbAutoTone) == 2 && ds::Get(ds::Setting::ThumbDarken) == 0 &&
              ds::Get(ds::Setting::JpegDecoder) == 1,
          "device: thumbnail tone and JPEG decoder defaults");
    if (FILE* f = std::fopen(dev.c_str(), "w")) {
        std::fprintf(f, "settingsVersion=2\nthumbAutoTone=4\nthumbDarken=7\njpegDecoder=0\n");
        std::fclose(f);
    }
    Check(ds::Load(dev.c_str()) && ds::Get(ds::Setting::ThumbAutoTone) == 4 && ds::Get(ds::Setting::ThumbDarken) == 0 &&
              ds::Get(ds::Setting::JpegDecoder) == 0,
          "device: thumbAutoTone, thumbDarken (out of range kept default), jpegDecoder read");
    ds::Set(ds::Setting::ThumbDarken, 3);
    Check(ds::Save(dev.c_str()) && ds::Load(dev.c_str()) && ds::Get(ds::Setting::ThumbAutoTone) == 4 &&
              ds::Get(ds::Setting::ThumbDarken) == 3,
          "device: thumbnail tone round trip");
    // Sleep mode (device.txt only): light sleep by default,
    // sleepMode=0 brings back the deep sleep.
    ds::Reset();
    Check(ds::Get(ds::Setting::SleepMode) == 1, "device: light sleep by default");
    if (FILE* f = std::fopen(dev.c_str(), "w")) {
        std::fprintf(f, "settingsVersion=3\nsleepMode=0\n");
        std::fclose(f);
    }
    Check(ds::Load(dev.c_str()) && ds::Get(ds::Setting::SleepMode) == 0, "device: sleepMode=0 read (deep sleep)");
    Check(ds::Save(dev.c_str()) && ds::Load(dev.c_str()) && ds::Get(ds::Setting::SleepMode) == 0,
          "device: sleepMode round trip");
    // Panel VCOM: the device's own by default, mV in the file,
    // rounded into -1000..-2000 in 200 mV steps.
    ds::Reset();
    Check(ds::Get(ds::Setting::PanelVcom) == 0 && ds::PanelVcomOverrideMv() == 0, "device: VCOM default = own");
    {
        const struct {
            const char* text;
            int mv;
        } kVcom[] = {{"0", 0},       {"1000", 1000}, {"1600", 1600}, {"-1600", 1600}, {"2000", 2000},
                     {"1700", 1800}, {"1650", 1600}, {"500", 1000},  {"2500", 2000},  {"-3000", 2000},
                     {"x", 0},       {"16o0", 0}};
        for (const auto& c : kVcom) {
            if (FILE* f = std::fopen(dev.c_str(), "w")) {
                std::fprintf(f, "settingsVersion=2\npanelVcomMv=%s\n", c.text);
                std::fclose(f);
            }
            Check(ds::Load(dev.c_str()) && ds::PanelVcomOverrideMv() == c.mv, "device: panelVcomMv read and rounded");
            if (ds::PanelVcomOverrideMv() != c.mv) std::printf("  panelVcomMv=%s -> %d\n", c.text, ds::PanelVcomOverrideMv());
        }
    }
    ds::Set(ds::Setting::PanelVcom, 4); // -1600 mV
    Check(ds::PanelVcomOverrideMv() == 1600 && ds::Save(dev.c_str()), "device: VCOM set and saved");
    {
        std::string text;
        if (FILE* f = std::fopen(dev.c_str(), "r")) {
            char line[512];
            while (std::fgets(line, sizeof(line), f) != nullptr) text += line;
            std::fclose(f);
        }
        Check(text.find("\npanelVcomMv=1600\n") != std::string::npos, "device: VCOM saved as mV");
    }
    ds::Reset();
    Check(ds::Load(dev.c_str()) && ds::Get(ds::Setting::PanelVcom) == 4, "device: VCOM round trip");
    // An older file without the key: the device's own.
    if (FILE* f = std::fopen(dev.c_str(), "w")) {
        std::fprintf(f, "settingsVersion=2\nthumbDarken=2\n");
        std::fclose(f);
    }
    Check(ds::Load(dev.c_str()) && ds::Get(ds::Setting::PanelVcom) == 0, "device: no VCOM key = own");
    Check(ds::PanelVcomChoice(0) == 0 && ds::PanelVcomChoice(1200) == 2 && ds::PanelVcomChoice(-2000) == 6,
          "device: VCOM choices");

    ds::Reset();
    Check(ds::Role(ds::Setting::RoleVolumeUp) == ds::ButtonRole::Previous &&
              ds::Role(ds::Setting::RoleVolumeDown) == ds::ButtonRole::Next,
          "device: volume keys default to page turns");
    // Long presses and double taps: the defaults are what the
    // keys did before; any role (13) for any key; the settings stay reachable.
    {
        using R = ds::ButtonRole;
        using S = ds::Setting;
        ds::Reset();
        Check(ds::Role(S::LongBoot) == R::UsbDisk && ds::Role(S::LongTouchHome) == R::Settings &&
                  ds::Role(S::DoubleTouchHome) == R::FullRefresh && ds::Role(S::LongVolumeUp) == R::None &&
                  ds::Role(S::LongVolumeDown) == R::None && ds::Role(S::LongTouchPrev) == R::None &&
                  ds::Role(S::LongTouchNext) == R::None && ds::Role(S::DoubleTouchPrev) == R::None &&
                  ds::Role(S::DoubleTouchNext) == R::None,
              "device: long / double defaults as before");
        Check(ds::ValueCount(S::RoleBoot) == 13 && ds::ValueCount(S::LongVolumeUp) == 13 &&
                  ds::ValueCount(S::DoubleTouchNext) == 13 &&
                  std::strcmp(ds::ValueLabel(S::RoleBoot, static_cast<uint8_t>(R::Sleep)), "スリープ") == 0,
              "device: 13 roles for every key setting");
        Check(!ds::EnsureSettingsReachable(), "device: defaults reach the settings");
        // The new roles on short presses, round trip; old files keep the new keys' defaults.
        ds::Set(S::RoleVolumeUp, static_cast<uint8_t>(R::Sleep));
        ds::Set(S::LongVolumeDown, static_cast<uint8_t>(R::FullRefresh));
        ds::Set(S::DoubleTouchPrev, static_cast<uint8_t>(R::Screenshot));
        Check(ds::Save(dev.c_str()) && ds::Load(dev.c_str()) && ds::Role(S::RoleVolumeUp) == R::Sleep &&
                  ds::Role(S::LongVolumeDown) == R::FullRefresh && ds::Role(S::DoubleTouchPrev) == R::Screenshot &&
                  !ds::LoadedOlderFormat(),
              "device: long / double round trip");
        if (FILE* f = std::fopen(dev.c_str(), "w")) {
            std::fprintf(f, "settingsVersion=3\nbuttonBootRole=12\nbuttonTouchNextLongRole=13\n"
                            "buttonTouchPrevDoubleRole=10\n");
            std::fclose(f);
        }
        Check(ds::Load(dev.c_str()) && ds::Role(S::RoleBoot) == R::Sleep && ds::Role(S::LongTouchNext) == R::None &&
                  ds::Role(S::DoubleTouchPrev) == R::UsbDisk && ds::Role(S::LongTouchHome) == R::Settings &&
                  !ds::LoadedOlderFormat(),
              "device: role numbers read, 13 out of range, missing keys default");
        // No key opens the settings: HOME's long press does again (and the file is written back).
        if (FILE* f = std::fopen(dev.c_str(), "w")) {
            std::fprintf(f, "settingsVersion=2\nbuttonTouchHomeLongRole=7\nbuttonBootLongRole=7\n");
            std::fclose(f);
        }
        Check(ds::Load(dev.c_str()) && ds::Role(S::LongTouchHome) == R::Settings && ds::Role(S::LongBoot) == R::None &&
                  ds::LoadedOlderFormat(),
              "device: no key for the settings -> HOME long press");
        if (FILE* f = std::fopen(dev.c_str(), "w")) {
            std::fprintf(f, "settingsVersion=3\nbuttonTouchHomeLongRole=7\nbuttonVolumeDownLongRole=9\n");
            std::fclose(f);
        }
        Check(ds::Load(dev.c_str()) && ds::Role(S::LongTouchHome) == R::None &&
                  ds::Role(S::LongVolumeDown) == R::Settings && !ds::LoadedOlderFormat(),
              "device: settings on another key: HOME long press left as chosen");
        ds::Set(S::LongVolumeDown, static_cast<uint8_t>(R::None));
        Check(ds::EnsureSettingsReachable() && ds::Role(S::LongTouchHome) == R::Settings,
              "device: changed on the screen -> HOME long press again");
        ds::Set(S::LongTouchHome, static_cast<uint8_t>(R::None));
        ds::Set(S::RoleBoot, static_cast<uint8_t>(R::Settings));
        Check(!ds::EnsureSettingsReachable(), "device: a short press for the settings is enough");
        ds::Reset();
    }
    // Settings merged on 2026-11-25 (file version 3): defaults as the old
    // defaults' behaviour, and older files read as near as one setting can.
    {
        using R = ds::ButtonRole;
        using S = ds::Setting;
        using T = ds::TapTurn;
        ds::Reset();
        Check(ds::Role(S::PowerShort) == R::Redraw && ds::Tap() == T::LeftNext && ds::Get(S::SwipeTurn) == 1 &&
                  ds::Get(S::Vibration) == 1 && ds::VibrationIntensity() == 1 && ds::Get(S::StatusProgress) == 2,
              "device: merged settings' defaults as before");
        struct Case {
            const char* text;
            R power;
            T tap;
            int swipe, vibration, bar;
        } kOld[] = {
            // An older file with only the old defaults.
            {"settingsVersion=2\n", R::Redraw, T::LeftNext, 1, 1, 2},
            {"settingsVersion=2\nshortPwrBtn=0\nhapticFeedback=0\nhapticLevel=2\nstatusBarProgress=0\n", R::None,
             T::LeftNext, 1, 0, 0},
            {"settingsVersion=2\nshortPwrBtn=2\nhapticLevel=2\nstatusBarProgressBarThickness=2\n", R::Next, T::LeftNext,
             1, 3, 3},
            {"settingsVersion=2\nshortPwrBtn=3\nhapticLevel=1\nstatusBarProgressBarThickness=0\n", R::Previous,
             T::LeftNext, 1, 2, 1},
            {"shortPwrBtn=4\n", R::Back, T::LeftNext, 1, 1, 2},
            {"settingsVersion=2\nshortPwrBtn=5\n", R::Sleep, T::LeftNext, 1, 1, 2},
            // Touch off: neither.
            {"settingsVersion=2\ntouchReaderControls=0\n", R::Redraw, T::None, 0, 1, 2},
            // Taps only / swipes only on both.
            {"settingsVersion=2\npageTurnGesture=1\npreviousPageGesture=1\n", R::Redraw, T::LeftNext, 0, 1, 2},
            {"settingsVersion=2\npageTurnGesture=2\npreviousPageGesture=2\n", R::Redraw, T::None, 1, 1, 2},
            // Inverted taps on either: the right half is the next page.
            {"settingsVersion=2\npageTurnGesture=3\npreviousPageGesture=3\n", R::Redraw, T::RightNext, 0, 1, 2},
            {"settingsVersion=2\npreviousPageGesture=3\n", R::Redraw, T::RightNext, 1, 1, 2},
            // None on both; one side only (taps on, as near as one setting can be).
            {"settingsVersion=2\npageTurnGesture=4\npreviousPageGesture=4\n", R::Redraw, T::None, 0, 1, 2},
            {"settingsVersion=2\npageTurnGesture=1\npreviousPageGesture=4\n", R::Redraw, T::LeftNext, 0, 1, 2},
            // A new key in an older file wins over the old one.
            {"settingsVersion=2\nvibration=0\nhapticLevel=2\n", R::Redraw, T::LeftNext, 1, 0, 2},
            // Version 3: the old keys are not read.
            {"settingsVersion=3\nshortPwrBtn=5\ntouchReaderControls=0\nhapticFeedback=0\nstatusBarProgress=0\n"
             "showHiddenFiles=1\n",
             R::Redraw, T::LeftNext, 1, 1, 2},
        };
        int n = 0;
        for (const Case& c : kOld) {
            ++n;
            if (FILE* f = std::fopen(dev.c_str(), "w")) {
                std::fputs(c.text, f);
                std::fclose(f);
            }
            const bool loaded = ds::Load(dev.c_str());
            const bool ok = loaded && ds::Role(S::PowerShort) == c.power && ds::Tap() == c.tap &&
                            ds::Get(S::SwipeTurn) == c.swipe && ds::Get(S::Vibration) == c.vibration &&
                            ds::Get(S::StatusProgress) == c.bar;
            char what[96];
            std::snprintf(what, sizeof(what), "device: old settings read (case %d)", n);
            Check(ok, what);
            if (!ok) {
                std::printf("  power %d tap %d swipe %d vibration %d bar %d\n", static_cast<int>(ds::Get(S::PowerShort)),
                            static_cast<int>(ds::Get(S::TapTurn)), ds::Get(S::SwipeTurn), ds::Get(S::Vibration),
                            ds::Get(S::StatusProgress));
            }
            const bool v3 = std::strncmp(c.text, "settingsVersion=3", 17) == 0;
            Check(ds::LoadedOlderFormat() != v3, "device: older file marked to be saved again");
        }
        // Saved as version 3 with the new keys only; read back the same.
        ds::Set(S::PowerShort, static_cast<uint8_t>(R::Screenshot));
        ds::Set(S::TapTurn, static_cast<uint8_t>(T::RightNext));
        ds::Set(S::SwipeTurn, 0);
        ds::Set(S::Vibration, 3);
        ds::Set(S::StatusProgress, 1);
        Check(ds::Save(dev.c_str()), "device: save version 3");
        std::string text;
        if (FILE* f = std::fopen(dev.c_str(), "r")) {
            char line[512];
            while (std::fgets(line, sizeof(line), f) != nullptr) text += line;
            std::fclose(f);
        }
        Check(text.find("settingsVersion=3\n") != std::string::npos &&
                  text.find("\npowerButtonRole=8\n") != std::string::npos &&
                  text.find("\npageTurnTap=2\n") != std::string::npos &&
                  text.find("\npageTurnSwipe=0\n") != std::string::npos &&
                  text.find("\nvibration=3\n") != std::string::npos &&
                  text.find("\nstatusBarProgressBar=1\n") != std::string::npos &&
                  text.find("shortPwrBtn") == std::string::npos && text.find("hapticLevel") == std::string::npos &&
                  text.find("touchReaderControls") == std::string::npos &&
                  text.find("showHiddenFiles") == std::string::npos,
              "device: version 3 keys written, old ones not");
        Check(ds::Load(dev.c_str()) && !ds::LoadedOlderFormat() && ds::Role(S::PowerShort) == R::Screenshot &&
                  ds::Tap() == T::RightNext && ds::Get(S::SwipeTurn) == 0 && ds::VibrationIntensity() == 3 &&
                  ds::Get(S::StatusProgress) == 1,
              "device: merged settings round trip");
        // The power key's click counts for reaching the settings.
        ds::Reset();
        ds::Set(S::LongTouchHome, static_cast<uint8_t>(R::None));
        ds::Set(S::PowerShort, static_cast<uint8_t>(R::Settings));
        Check(!ds::EnsureSettingsReachable() && ds::Role(S::LongTouchHome) == R::None,
              "device: the power key's click for the settings is enough");
        ds::Reset();
    }
    for (int i = 0; i < ds::kCount; ++i) {
        const auto s = static_cast<ds::Setting>(i);
        for (int v = 0; v < ds::ValueCount(s); ++v) {
            if (std::strcmp(ds::ValueLabel(s, static_cast<uint8_t>(v)), "?") == 0 || ds::Key(s)[0] == '\0') {
                Check(false, "device: every value has a label and every setting a key");
            }
        }
    }
    // Choices shown with "なし" first, the others in number
    // order; the numbers themselves (file, Get / Set) do not change.
    {
        bool none_first = true;
        bool permutation = true;
        for (int i = 0; i < ds::kCount; ++i) {
            const auto s = static_cast<ds::Setting>(i);
            const int n = ds::ValueCount(s);
            int last = -1;
            for (int row = 0; row < n; ++row) {
                const uint8_t v = ds::ChoiceValue(s, row);
                if (v >= n || ds::ChoiceRow(s, v) != row) permutation = false;
                const bool is_none = std::strcmp(ds::ValueLabel(s, v), "なし") == 0;
                if (is_none && row != 0) none_first = false;
                if (!is_none) {
                    if (v <= last) permutation = false; // the others keep their order
                    last = v;
                }
            }
        }
        Check(none_first, "device: なし on the first row of every setting that has it");
        Check(permutation, "device: rows and values map one to one, others in number order");
        using R = ds::ButtonRole;
        Check(ds::ChoiceValue(ds::Setting::RoleBoot, 0) == static_cast<uint8_t>(R::None) &&
                  ds::ChoiceValue(ds::Setting::RoleBoot, 1) == static_cast<uint8_t>(R::Back) &&
                  ds::ChoiceValue(ds::Setting::RoleBoot, 8) == static_cast<uint8_t>(R::Screenshot) &&
                  ds::ChoiceRow(ds::Setting::LongBoot, static_cast<uint8_t>(R::UsbDisk)) == 10,
              "device: role rows (なし, 戻る, …, スクリーンショット, 設定, USB ドライブ, …)");
        Check(ds::ChoiceValue(ds::Setting::PowerShort, 0) == static_cast<uint8_t>(R::None) &&
                  ds::ChoiceRow(ds::Setting::PowerShort, static_cast<uint8_t>(R::Redraw)) == 5,
              "device: power key rows as the other keys");
        Check(ds::ChoiceValue(ds::Setting::AutoSleep, 3) == 3 && ds::ChoiceRow(ds::Setting::Vibration, 0) == 0 &&
                  ds::ChoiceRow(ds::Setting::TapTurn, 2) == 2,
              "device: settings without なし, or with it first, unchanged");
        // The quality fields (settings screen, quality panel) show their
        // values in number order: "なし" must be value 0 where there is one.
        bool quality_none_first = true;
        for (int f = 0; f < reading_settings::kFieldCount; ++f) {
            const auto field = static_cast<reading_settings::Field>(f);
            for (int v = 1; v < reading_settings::ValueCount(field); ++v) {
                if (std::strcmp(reading_settings::ValueLabel(field, static_cast<uint8_t>(v)), "なし") == 0) {
                    quality_none_first = false;
                }
            }
        }
        Check(quality_none_first, "quality: なし is value 0 wherever there is one");
    }
    // The status bar's clock: off by default, a new key (older
    // files keep the default, the file version stays).
    {
        using S = ds::Setting;
        ds::Reset();
        Check(ds::Get(S::StatusClock) == 0 && std::strcmp(ds::Key(S::StatusClock), "statusBarClock") == 0,
              "device: status bar clock off by default");
        ds::Set(S::StatusClock, 1);
        Check(ds::Save(dev.c_str()) && ds::Load(dev.c_str()) && ds::Get(S::StatusClock) == 1 && !ds::LoadedOlderFormat(),
              "device: status bar clock round trip");
        if (FILE* f = std::fopen(dev.c_str(), "w")) {
            std::fprintf(f, "settingsVersion=3\nstatusBarBattery=0\n");
            std::fclose(f);
        }
        Check(ds::Load(dev.c_str()) && ds::Get(S::StatusClock) == 0 && !ds::LoadedOlderFormat(),
              "device: file without statusBarClock: off");
        ds::Reset();
    }
    // The sleep screen's cover: a third value; dark stays the
    // default and older files keep their value.
    {
        using S = ds::Setting;
        ds::Reset();
        Check(ds::Get(S::SleepScreen) == 0 && ds::ValueCount(S::SleepScreen) == 3 &&
                  std::strcmp(ds::ValueLabel(S::SleepScreen, 2), "表紙") == 0,
              "device: sleep screen ダーク / ライト / 表紙, dark by default");
        // The home screen: 10 / 20 / 30 books (20), home at a start.
        Check(ds::RecentBooksMax() == 20 && ds::StartAtHome() && ds::ValueCount(S::RecentBooks) == 3 &&
                  std::strcmp(ds::Key(S::RecentBooks), "recentBooksCount") == 0 &&
                  std::strcmp(ds::Key(S::StartScreen), "startScreen") == 0,
              "device: the home screen's settings and defaults");
        ds::Set(S::RecentBooks, 0);
        const bool ten = ds::RecentBooksMax() == 10;
        ds::Set(S::RecentBooks, 2);
        ds::Set(S::StartScreen, 1);
        Check(ten && ds::RecentBooksMax() == 30 && !ds::StartAtHome(), "device: 10 / 30 books, the bookshelf at a start");
        ds::Reset();
        for (int v = 0; v < 3; ++v) {
            if (FILE* f = std::fopen(dev.c_str(), "w")) {
                std::fprintf(f, "settingsVersion=3\nsleepScreen=%d\n", v);
                std::fclose(f);
            }
            Check(ds::Load(dev.c_str()) && ds::Get(S::SleepScreen) == v && !ds::LoadedOlderFormat(),
                  "device: sleepScreen read");
        }
        ds::Set(S::SleepScreen, 2);
        Check(ds::Save(dev.c_str()) && ds::Load(dev.c_str()) && ds::Get(S::SleepScreen) == 2,
              "device: 表紙 round trip");
        ds::Reset();
    }
    std::remove(dev.c_str());

    // Date arithmetic for setting the clock (main/app/clock_fields).
    {
        namespace cf = clock_fields;
        using F = cf::Field;
        Check(cf::IsLeapYear(2024) && !cf::IsLeapYear(2025) && !cf::IsLeapYear(2100) && cf::IsLeapYear(2000),
              "clock: leap years");
        Check(cf::DaysInMonth(2024, 2) == 29 && cf::DaysInMonth(2026, 2) == 28 && cf::DaysInMonth(2026, 4) == 30 &&
                  cf::DaysInMonth(2026, 12) == 31,
              "clock: days in a month");
        const cf::DateTime t{2026, 11, 25, 21, 5};
        auto same = [](const cf::DateTime& a, int y, int mo, int d, int h, int mi) {
            return a.year == y && a.month == mo && a.day == d && a.hour == h && a.minute == mi;
        };
        // Each field wraps at its ends, without carrying into the next.
        Check(same(cf::Step({2026, 11, 25, 21, 59}, F::Minute, 1), 2026, 11, 25, 21, 0), "clock: minute 59 + 1 -> 00");
        Check(same(cf::Step({2026, 11, 25, 21, 0}, F::Minute, -1), 2026, 11, 25, 21, 59), "clock: minute 00 - 1 -> 59");
        Check(same(cf::Step({2026, 11, 25, 21, 55}, F::Minute, 10), 2026, 11, 25, 21, 5), "clock: minute 55 + 10 -> 05");
        Check(same(cf::Step({2026, 11, 25, 23, 5}, F::Hour, 1), 2026, 11, 25, 0, 5), "clock: hour 23 + 1 -> 0");
        Check(same(cf::Step({2026, 12, 25, 21, 5}, F::Month, 1), 2026, 1, 25, 21, 5), "clock: month 12 + 1 -> 1");
        Check(same(cf::Step({2026, 1, 25, 21, 5}, F::Month, -1), 2026, 12, 25, 21, 5), "clock: month 1 - 1 -> 12");
        Check(same(cf::Step({2026, 11, 30, 21, 5}, F::Day, 1), 2026, 11, 1, 21, 5), "clock: day 30 + 1 -> 1 (November)");
        Check(same(cf::Step({2026, 11, 5, 21, 5}, F::Day, -10), 2026, 11, 25, 21, 5), "clock: day 5 - 10 -> 25");
        Check(same(cf::Step({2099, 11, 25, 21, 5}, F::Year, 1), 2024, 11, 25, 21, 5), "clock: year 2099 + 1 -> 2024");
        Check(same(cf::Step({2024, 11, 25, 21, 5}, F::Year, -1), 2099, 11, 25, 21, 5), "clock: year 2024 - 1 -> 2099");
        // The day cut to the month's last.
        Check(same(cf::Step({2026, 1, 31, 0, 0}, F::Month, 1), 2026, 2, 28, 0, 0), "clock: 1-31 -> February: 28");
        Check(same(cf::Step({2023 + 1, 3, 31, 0, 0}, F::Month, -1), 2024, 2, 29, 0, 0), "clock: 2024-3-31 -> 2-29");
        Check(same(cf::Step({2024, 2, 29, 0, 0}, F::Year, 1), 2025, 2, 28, 0, 0), "clock: 2024-2-29 + 1 year -> 2-28");
        Check(cf::IsValid(t) && !cf::IsValid({2026, 2, 29, 0, 0}) && !cf::IsValid({2023, 1, 1, 0, 0}) &&
                  !cf::IsValid({2026, 1, 1, 24, 0}) && !cf::IsValid({1970, 1, 1, 0, 0}),
              "clock: valid times");
        cf::DateTime b;
        Check(cf::ParseBuildTime("Nov 25 2026", "21:05:13", &b) && same(b, 2026, 11, 25, 21, 5),
              "clock: build time read");
        Check(cf::ParseBuildTime("Feb  3 2027", "04:00:59", &b) && same(b, 2027, 2, 3, 4, 0),
              "clock: build time with a space-padded day");
        Check(!cf::ParseBuildTime("Foo 25 2026", "21:05:13", &b) && same(b, 2027, 2, 3, 4, 0) &&
                  !cf::ParseBuildTime("Nov 25 2026", "", &b),
              "clock: unreadable build time leaves the value");
        char text[32];
        cf::FormatDateTime(t, text, sizeof(text));
        Check(std::strcmp(text, "2026-11-25 21:05") == 0, "clock: date and time text");
        cf::FormatClock(9, 5, text, sizeof(text));
        Check(std::strcmp(text, "09:05") == 0, "clock: clock text");
    }

    // 見開きの分割 (docs/page-pipeline-ja.md): a quality
    // field appended, "なし" by default, per book; older files and blocks
    // (13 fields) take the default / the common value.
    {
        using Field = rs::Field;
        rs::ResetGlobal();
        rs::ClearOverrides();
        // 横表示 (docs/page-pipeline-ja.md): values 3 and 4
        // appended; 0..2 as they were.
        Check(rs::Get(Field::ImageSplit) == 0 && rs::ValueCount(Field::ImageSplit) == 5 &&
                  std::strcmp(rs::ValueLabel(Field::ImageSplit, 0), "なし") == 0 &&
                  std::strcmp(rs::ValueLabel(Field::ImageSplit, 1), "右から") == 0 &&
                  std::strcmp(rs::ValueLabel(Field::ImageSplit, 2), "左から") == 0 &&
                  std::strcmp(rs::ValueLabel(Field::ImageSplit, 3), "横表示") == 0 &&
                  std::strcmp(rs::ValueLabel(Field::ImageSplit, 4), "全て横表示") == 0 &&
                  rs::IsImageField(Field::ImageSplit) && !rs::IsRetired(Field::ImageSplit) &&
                  rs::kPageFields[0] == Field::ImageSplit,
              "split: なし / 右から / 左から, なし by default, an image field");
        const std::string gfile = std::string(argv[1]) + "/split_global.bin";
        rs::SetGlobal(Field::ImageSplit, 1);
        Check(rs::SaveGlobal(gfile.c_str()) && (rs::ResetGlobal(), rs::LoadGlobal(gfile.c_str())) &&
                  rs::GlobalValue(Field::ImageSplit) == 1,
              "split: the common value round trip");
        {
            // A version-2 file of 13 fields (before the split): なし.
            uint8_t old[6 + 13] = {'C', 'I', 'P', 'S', 2, 13};
            for (int i = 0; i < 13; ++i) old[6 + i] = rs::GlobalValue(static_cast<Field>(i));
            if (FILE* f = std::fopen(gfile.c_str(), "wb")) {
                std::fwrite(old, 1, sizeof(old), f);
                std::fclose(f);
            }
            Check(rs::LoadGlobal(gfile.c_str()) && rs::GlobalValue(Field::ImageSplit) == 0 && !rs::LoadedOlderFormat(),
                  "split: a file from before it: なし");
        }
        std::remove(gfile.c_str());
        // The book's own value, and a block from before the field (one byte shorter).
        rs::SetGlobal(Field::ImageSplit, 0);
        rs::SetOverride(Field::ImageSplit, 2);
        uint8_t block[rs::kBlockSize];
        rs::WriteBlock(block);
        rs::ReadBlock(block, sizeof(block));
        Check(rs::Get(Field::ImageSplit) == 2 && rs::DiffersFromGlobal(Field::ImageSplit), "split: this book only");
        rs::SetGlobal(Field::ImageSplit, 1);
        rs::ReadBlock(block, sizeof(block) - 1);
        Check(rs::HasOverrides() && rs::Get(Field::ImageSplit) == 1, "split: an older book block takes the common value");
        rs::ClearOverrides();
        // 横表示: 3 and 4 kept in the common file and in a book's block; 5 refused.
        for (uint8_t value : {uint8_t{3}, uint8_t{4}}) {
            rs::ResetGlobal();
            rs::SetGlobal(Field::ImageSplit, value);
            Check(rs::SaveGlobal(gfile.c_str()) && (rs::ResetGlobal(), rs::LoadGlobal(gfile.c_str())) &&
                      rs::GlobalValue(Field::ImageSplit) == value && !rs::LoadedOlderFormat(),
                  "横表示: the common value round trip");
            rs::SetGlobal(Field::ImageSplit, 0);
            rs::SetOverride(Field::ImageSplit, value);
            uint8_t own[rs::kBlockSize];
            rs::WriteBlock(own);
            rs::ClearOverrides();
            rs::ReadBlock(own, sizeof(own));
            Check(rs::Get(Field::ImageSplit) == value && rs::GlobalValue(Field::ImageSplit) == 0,
                  "横表示: this book only");
            rs::ClearOverrides();
        }
        std::remove(gfile.c_str());
        rs::ResetGlobal();
        rs::SetGlobal(Field::ImageSplit, 5);
        Check(rs::GlobalValue(Field::ImageSplit) == 0, "横表示: a value past 4 is refused");
        {
            // A saved file holding 5 (from a later version, or broken): not taken.
            rs::SetGlobal(Field::ImageSplit, 2);
            rs::SaveGlobal(gfile.c_str());
            std::vector<uint8_t> bytes;
            if (FILE* f = std::fopen(gfile.c_str(), "rb")) {
                int c;
                while ((c = std::fgetc(f)) != EOF) bytes.push_back(static_cast<uint8_t>(c));
                std::fclose(f);
            }
            const size_t at = 6 + static_cast<size_t>(Field::ImageSplit);
            if (bytes.size() > at) bytes[at] = 5;
            if (FILE* f = std::fopen(gfile.c_str(), "wb")) {
                std::fwrite(bytes.data(), 1, bytes.size(), f);
                std::fclose(f);
            }
            rs::ResetGlobal();
            rs::LoadGlobal(gfile.c_str());
            Check(rs::GlobalValue(Field::ImageSplit) <= 4, "横表示: a stored 5 is not taken");
            std::remove(gfile.c_str());
        }
        rs::ResetGlobal();
    }

    // Page turns with split images (main/viewer/spread_turn.h).
    {
        using viewer::NextScreen;
        auto is = [](viewer::TurnTarget t, int page, int half) { return t.page == page && t.half == half; };
        // Without split (no image split): as before.
        Check(is(NextScreen(3, 0, false, 1, 10), 4, 0) && is(NextScreen(3, 0, false, -1, 10), 2, 0) &&
                  is(NextScreen(9, 0, false, 1, 10), 9, 0) && is(NextScreen(0, 0, false, -1, 10), 0, 0),
              "turn: whole pages, ends of the book");
        // A split image: first half -> second -> the next page; back: second -> first -> the page before.
        Check(is(NextScreen(3, 0, true, 1, 10), 3, 1) && is(NextScreen(3, 1, true, 1, 10), 4, 0) &&
                  is(NextScreen(3, 1, true, -1, 10), 3, 0) && is(NextScreen(3, 0, true, -1, 10), 2, 0),
              "turn: through both halves");
        // The last page split: its second half, then the end.
        Check(is(NextScreen(9, 0, true, 1, 10), 9, 1) && is(NextScreen(9, 1, true, 1, 10), 9, 1),
              "turn: the end after the last page's second half");
        Check(is(NextScreen(0, 1, true, -1, 10), 0, 0) && is(NextScreen(0, 0, true, -1, 10), 0, 0),
              "turn: the start is the first page's first half");
        Check(is(NextScreen(0, 0, false, 1, 1), 0, 0) && is(NextScreen(0, 0, true, 1, 1), 0, 1),
              "turn: a book of one page");
    }

    std::printf(g_failures ? "FAILED: %d\n" : "ALL OK\n", g_failures);
    return g_failures ? 1 : 0;
}
