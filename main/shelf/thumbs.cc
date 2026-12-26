/**
 * @file thumbs.cc
 * @brief Thumbnail files: make (first page -> cover crop -> 16 levels), load.
 *        The home screen's large covers are made the same way,
 *        at their own size, into their own folder.
 */

#include "thumbs.h"

#include "PageImage.h"
#include "cbz_book.h"
#include "comic_reader.h"
#include "library.h"

#include <atomic>
#include <map>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <set>
#include <vector>

#include <esp_log.h>
#include <esp_timer.h>
#include <dirent.h>
#include <sys/stat.h>

namespace shelf {

namespace {

constexpr const char* TAG = "thumbs";
constexpr const char* kThumbDir = READER_DATA_DIR "/thumbs";
constexpr const char* kCoverDir = READER_DATA_DIR "/covers";
constexpr const char* kEpubThumbDir = READER_DATA_DIR "/ethumbs";
// The bookshelf's thumbnails are split into 16 subfolders by the name's
// first hex digit, thumbs/<0-f>/<name> (docs/shelf-ja.md
// 5.2): a FAT folder is searched entry by entry, and one of 400 files or
// more took most of a page's drawing ahead to open them. Thumbnails of the
// earlier flat thumbs/<name> are moved by MigrateThumbs() (the thumbnail
// task, once); until then they are read where they are. This file in
// thumbs/ says none are left there.
constexpr const char* kSplitMark = READER_DATA_DIR "/thumbs/split16";
constexpr int kSplitDirs = 16;
// Book size and time remembered for the file names (MaxStamps(): cleared when full).
constexpr size_t kMaxStamps = 4096;
constexpr char kMagic[4] = {'C', 'I', 'P', 'T'};
constexpr uint8_t kVersion = 1;
constexpr size_t kHeader = 4 + 1 + 2 + 2;
// Processing version in the file name (`_v2`: the tone settings; 1 was the
// name without them). Raise it when the making changes the picture.
constexpr int kProcessVersion = 2;

std::atomic<uint8_t> s_auto_tone{kThumbAutoToneDefault};
std::atomic<uint8_t> s_darken{kThumbDarkenDefault};

struct Tone {
    uint8_t auto_tone;
    uint8_t darken;
};

Tone CurrentTone() {
    return Tone{s_auto_tone.load(), s_darken.load()};
}

// A kind of picture: the bookshelf's thumbnail, or the home screen's large cover.
struct Kind {
    const char* dir;
    int w;
    int h;
    const char* what; // for the log
    bool split;       // in the 16 subfolders (the bookshelf's thumbnails)
};
// The EPUB thumbnails and the large covers stay flat: a few dozen files
// (the EPUB folder's books, the history's 24 at most).
constexpr Kind kThumb{kThumbDir, kThumbW, kThumbH, "thumbnail", true};
constexpr Kind kCover{kCoverDir, kCoverW, kCoverH, "large cover", false};
constexpr Kind kEpubThumb{kEpubThumbDir, kThumbW, kThumbH, "EPUB thumbnail", false};

// ---- The flat thumbnails of before the split ----
// 0 = not looked yet, 1 = some may be left (no mark), 2 = none (the mark).
std::atomic<int> s_flat_state{0};

bool FlatLeft() {
    int state = s_flat_state.load();
    if (state == 0) {
        struct stat st;
        state = stat(kSplitMark, &st) == 0 ? 2 : 1;
        s_flat_state.store(state);
    }
    return state == 1;
}

// ---- Book sizes and times, for the file names ----
// The name includes the book's size and time (a book replaced on the PC
// gets a new one), read with stat() in the book's folder: remembered
// until ForgetBookStamps() (the card back from the PC). Keyed by the
// path's FNV-1a (one entry: about 40 bytes, PSRAM).
struct Stamp {
    uint64_t size;
    int64_t mtime;
};
std::mutex s_stamp_mutex;
std::map<uint64_t, Stamp> s_stamps;

std::atomic<EpubCoverSource> s_epub_source{nullptr};

bool EndsWithEpub(const std::string& book) {
    if (book.size() < 5) return false;
    const char* e = book.c_str() + book.size() - 5;
    return e[0] == '.' && std::tolower(static_cast<unsigned char>(e[1])) == 'e' &&
           std::tolower(static_cast<unsigned char>(e[2])) == 'p' && std::tolower(static_cast<unsigned char>(e[3])) == 'u' &&
           std::tolower(static_cast<unsigned char>(e[4])) == 'b';
}

const Kind& ThumbKind(const std::string& book) {
    return EndsWithEpub(book) ? kEpubThumb : kThumb;
}

// FNV-1a, continued from `h`.
uint64_t Fnv1a(uint64_t h, const void* data, size_t size) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

// The book's size and time (remembered), false when it is not there (not remembered).
bool BookStamp(const std::string& book, uint64_t path_hash, Stamp* stamp) {
    {
        std::lock_guard<std::mutex> lock(s_stamp_mutex);
        auto it = s_stamps.find(path_hash);
        if (it != s_stamps.end()) {
            *stamp = it->second;
            return true;
        }
    }
    struct stat st;
    if (stat(book.c_str(), &st) != 0) return false;
    stamp->size = static_cast<uint64_t>(st.st_size);
    stamp->mtime = static_cast<int64_t>(st.st_mtime);
    std::lock_guard<std::mutex> lock(s_stamp_mutex);
    if (s_stamps.size() >= kMaxStamps) s_stamps.clear();
    s_stamps[path_hash] = *stamp;
    return true;
}

// The file's name (no folder): after the book's path, size and time of
// last change, so a book the PC replaced under the same name gets a new one.
std::string ImageName(const Kind& kind, const std::string& book, Tone tone = CurrentTone()) {
    const uint64_t path_hash = Fnv1a(1469598103934665603ULL, book.data(), book.size());
    uint64_t h = path_hash;
    Stamp stamp;
    if (BookStamp(book, path_hash, &stamp)) {
        h = Fnv1a(h, &stamp.size, sizeof(stamp.size));
        h = Fnv1a(h, &stamp.mtime, sizeof(stamp.mtime));
    }
    char name[64];
    std::snprintf(name, sizeof(name), "%016llx_%dx%d_v%da%ud%u.t4", static_cast<unsigned long long>(h), kind.w,
                  kind.h, kProcessVersion, static_cast<unsigned>(tone.auto_tone), static_cast<unsigned>(tone.darken));
    return name;
}

// thumbs/<first hex digit>: where a split kind's file of this name goes.
std::string SubDir(const Kind& kind, const std::string& name) {
    return std::string(kind.dir) + "/" + static_cast<char>(std::tolower(static_cast<unsigned char>(name[0])));
}

std::string PathOf(const Kind& kind, const std::string& name) {
    return kind.split ? SubDir(kind, name) + "/" + name : std::string(kind.dir) + "/" + name;
}

// Where a split kind's file was before the split (thumbs/<name>).
std::string FlatPath(const Kind& kind, const std::string& name) {
    return std::string(kind.dir) + "/" + name;
}

bool EnsureDir(const char* dir) {
    if (!viewer::ReaderEnsureDataDir()) return false;
    struct stat st;
    return stat(dir, &st) == 0 || mkdir(dir, 0775) == 0;
}

// The kind's folder, and its subfolder for `name` when split.
bool EnsureDirFor(const Kind& kind, const std::string& name) {
    if (!EnsureDir(kind.dir)) return false;
    if (!kind.split) return true;
    const std::string sub = SubDir(kind, name);
    struct stat st;
    return stat(sub.c_str(), &st) == 0 || mkdir(sub.c_str(), 0775) == 0;
}

// The mark: no flat thumbnails left (MigrateThumbs(), DeleteAllThumbs()).
void MarkSplit() {
    if (!EnsureDir(kThumbDir)) return;
    if (FILE* f = std::fopen(kSplitMark, "wb")) {
        std::fputs("thumbnails in thumbs/<0-f>/\n", f);
        std::fclose(f);
        s_flat_state.store(2);
    }
}

bool Cancelled(const volatile bool* cancel) {
    return cancel != nullptr && *cancel;
}

size_t Bytes(const Kind& kind) {
    return static_cast<size_t>(kind.w) * kind.h / 2;
}

bool HasImage(const Kind& kind, const std::string& book) {
    const std::string name = ImageName(kind, book);
    struct stat st;
    const off_t bytes = static_cast<off_t>(kHeader + Bytes(kind));
    if (stat(PathOf(kind, name).c_str(), &st) == 0 && st.st_size == bytes) return true;
    // Not moved yet: where it was.
    return kind.split && FlatLeft() && stat(FlatPath(kind, name).c_str(), &st) == 0 && st.st_size == bytes;
}

bool LoadImage(const Kind& kind, const std::string& book, uint8_t* packed, ThumbLoadTimes* times = nullptr) {
    const int64_t t0 = esp_timer_get_time();
    const std::string name = ImageName(kind, book);
    const std::string path = PathOf(kind, name);
    const int64_t t1 = esp_timer_get_time();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (f == nullptr && kind.split && FlatLeft()) {
        // Not moved yet: where it was (the thumbnail task may move it just
        // now: then in its new place).
        f = std::fopen(FlatPath(kind, name).c_str(), "rb");
        if (f == nullptr) f = std::fopen(path.c_str(), "rb");
    }
    const int64_t t2 = esp_timer_get_time();
    bool ok = false;
    if (f != nullptr) {
        uint8_t header[kHeader];
        ok = std::fread(header, 1, kHeader, f) == kHeader && std::memcmp(header, kMagic, 4) == 0 &&
             header[4] == kVersion && (header[5] | (header[6] << 8)) == kind.w &&
             (header[7] | (header[8] << 8)) == kind.h && std::fread(packed, 1, Bytes(kind), f) == Bytes(kind);
        std::fclose(f);
    }
    if (times != nullptr) {
        times->name_us += t1 - t0;
        times->open_us += t2 - t1;
        times->read_us += esp_timer_get_time() - t2;
    }
    return ok;
}

bool MakeImage(const Kind& kind, const std::string& book, const volatile bool* cancel) {
    const int64_t t0 = esp_timer_get_time();
    const int kw = kind.w;
    const int kh = kind.h;
    // One set of values for the picture and its name.
    const Tone tone_now = CurrentTone();
    uint8_t* data = nullptr;
    size_t size = 0;
    bool extracted = false;
    if (EndsWithEpub(book)) {
        // An EPUB: its cover picture (stage E4).
        const EpubCoverSource source = s_epub_source.load();
        extracted = source != nullptr && source(book, &data, &size);
    } else {
        viewer::CbzBook cbz;
        if (!cbz.Open(book.c_str())) return false;
        extracted = cbz.Extract(0, &data, &size);
        cbz.Close();
    }
    if (!extracted || Cancelled(cancel)) {
        std::free(data);
        return false;
    }

    // Decode at twice the slot so the cover crop and the final shrink keep detail.
    page_image::GrayImage image;
    page_image::DecodeInfo info;
    const bool decoded = page_image::decode(data, size, kw * 2, kh * 2, image, &info, cancel);
    std::free(data);
    if (!decoded) return false;

    // Cover the slot: crop the image to the slot's aspect ratio at the center.
    const int w = image.width();
    const int h = image.height();
    int crop_w = w;
    int crop_h = h;
    if (static_cast<int64_t>(w) * kh > static_cast<int64_t>(h) * kw) {
        crop_w = static_cast<int>(static_cast<int64_t>(h) * kw / kh);
    } else {
        crop_h = static_cast<int>(static_cast<int64_t>(w) * kh / kw);
    }
    if (!page_image::crop(image, (w - crop_w) / 2, (h - crop_h) / 2, crop_w, crop_h)) return false;
    if (!page_image::fitToBox(image, kw, kh, /*upscale=*/true, page_image::Resample::Area, cancel)) {
        return false;
    }
    // As the pages (viewer RenderImage): black and white measured on the
    // picture itself, then the curve and the darkness (no dither).
    page_image::ToneSettings tone;
    tone.levels = 16;
    tone.autoTone = tone_now.auto_tone;
    tone.darken = tone_now.darken;
    if (tone.autoTone != 0) page_image::measureLevels(image, &tone.blackValue, &tone.whiteValue);
    if (!page_image::quantize(image, tone, cancel)) return false;
    // The crop makes the aspect ratio match up to rounding, so the result can
    // be a pixel short of the slot: that pixel is left white below.
    if (image.width() > kw || image.height() > kh) {
        ESP_LOGW(TAG, "%s came out %dx%d", kind.what, image.width(), image.height());
        return false;
    }

    const size_t bytes = Bytes(kind);
    uint8_t* packed = static_cast<uint8_t*>(std::calloc(1, bytes));
    if (packed == nullptr) return false;
    std::memset(packed, 0xFF, bytes); // white where the image is a pixel short
    const int ox = (kw - image.width()) / 2;
    const int oy = (kh - image.height()) / 2;
    for (int y = 0; y < image.height(); ++y) {
        const uint8_t* row = image.row(y);
        for (int x = 0; x < image.width(); ++x) {
            const int i = (oy + y) * kw + (ox + x);
            const uint8_t v = row[x] & 0x0F;
            packed[i / 2] = (i & 1) ? static_cast<uint8_t>((packed[i / 2] & 0xF0) | v)
                                    : static_cast<uint8_t>((packed[i / 2] & 0x0F) | (v << 4));
        }
    }

    const std::string name = ImageName(kind, book, tone_now);
    bool ok = EnsureDirFor(kind, name);
    const std::string path = PathOf(kind, name);
    const std::string tmp = path + ".tmp";
    if (ok) {
        FILE* f = std::fopen(tmp.c_str(), "wb");
        ok = f != nullptr;
        if (ok) {
            const uint8_t header[kHeader] = {'C',
                                             'I',
                                             'P',
                                             'T',
                                             kVersion,
                                             static_cast<uint8_t>(kw & 0xFF),
                                             static_cast<uint8_t>(kw >> 8),
                                             static_cast<uint8_t>(kh & 0xFF),
                                             static_cast<uint8_t>(kh >> 8)};
            ok = std::fwrite(header, 1, kHeader, f) == kHeader && std::fwrite(packed, 1, bytes, f) == bytes;
            ok = std::fclose(f) == 0 && ok;
        }
        if (ok) {
            std::remove(path.c_str());
            ok = std::rename(tmp.c_str(), path.c_str()) == 0;
        } else {
            std::remove(tmp.c_str());
        }
    }
    // (one of the same name not moved yet would be a second copy)
    if (ok && kind.split && FlatLeft()) std::remove(FlatPath(kind, name).c_str());
    std::free(packed);
    ESP_LOGI(TAG, "%s %s %s (a%u d%u, black %u white %u, %lld ms)", ok ? "made" : "could not write", kind.what,
             book.c_str(), static_cast<unsigned>(tone.autoTone), static_cast<unsigned>(tone.darken),
             static_cast<unsigned>(tone.blackValue), static_cast<unsigned>(tone.whiteValue),
             static_cast<long long>((esp_timer_get_time() - t0) / 1000));
    return ok;
}

// Ours: 16 hex digits, "_", size (and, since version 2, "_v<n>a<a>d<d>"),
// ".t4", optionally ".tmp". The earlier names stay ours, so they are pruned.
bool IsImageFile(const std::string& name) {
    if (name.size() < 20 || name[16] != '_') return false;
    for (int i = 0; i < 16; ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(name[i]))) return false;
    }
    const size_t t4 = name.find(".t4");
    return t4 != std::string::npos && (t4 + 3 == name.size() || name.compare(t4, std::string::npos, ".t4.tmp") == 0);
}

// Delete the files of `dir` that are ours and not in `keep` (names), and
// half-written ones. Returns the files deleted.
int PruneDir(const char* dir, const std::set<std::string>& keep, const volatile bool* cancel, int* kept) {
    std::vector<std::string> doomed;
    if (kept != nullptr) *kept = 0;
    if (DIR* d = opendir(dir)) {
        while (dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (!IsImageFile(name)) continue;
            const bool tmp = name.size() > 4 && name.compare(name.size() - 4, 4, ".tmp") == 0;
            if (tmp || keep.count(name) == 0) {
                doomed.push_back(name);
            } else if (kept != nullptr) {
                ++*kept;
            }
        }
        closedir(d);
    }
    int removed = 0;
    for (const std::string& name : doomed) {
        if (Cancelled(cancel)) break;
        if (std::remove((std::string(dir) + "/" + name).c_str()) == 0) ++removed;
    }
    return removed;
}

int DeleteAllIn(const char* dir) {
    return PruneDir(dir, {}, nullptr, nullptr);
}

std::string SplitDir(int i) {
    return std::string(kThumbDir) + "/" + "0123456789abcdef"[i];
}

} // namespace

void SetThumbTone(uint8_t auto_tone, uint8_t darken) {
    s_auto_tone = auto_tone <= 5 ? auto_tone : kThumbAutoToneDefault;
    s_darken = darken <= 6 ? darken : kThumbDarkenDefault;
}

uint8_t ThumbAutoTone() {
    return s_auto_tone.load();
}

uint8_t ThumbDarken() {
    return s_darken.load();
}

bool HasThumb(const std::string& book) {
    return HasImage(ThumbKind(book), book);
}

bool LoadThumb(const std::string& book, uint8_t* packed) {
    return LoadImage(ThumbKind(book), book, packed);
}

bool LoadThumbTimed(const std::string& book, uint8_t* packed, ThumbLoadTimes* times) {
    return LoadImage(ThumbKind(book), book, packed, times);
}

bool MakeThumb(const std::string& book, const volatile bool* cancel) {
    return MakeImage(ThumbKind(book), book, cancel);
}

void SetEpubCoverSource(EpubCoverSource source) {
    s_epub_source = source;
}

bool IsEpubBook(const std::string& book) {
    return EndsWithEpub(book);
}

bool HasCover(const std::string& book) {
    return HasImage(kCover, book);
}

bool LoadCover(const std::string& book, uint8_t* packed) {
    return LoadImage(kCover, book, packed);
}

bool MakeCover(const std::string& book, const volatile bool* cancel) {
    return MakeImage(kCover, book, cancel);
}

int PruneCovers(const std::vector<std::string>& books, const volatile bool* cancel) {
    std::set<std::string> keep;
    for (const std::string& book : books) keep.insert(ImageName(kCover, book));
    int kept = 0;
    const int removed = PruneDir(kCoverDir, keep, cancel, &kept);
    if (removed > 0) ESP_LOGI(TAG, "pruned %d large covers (%d kept)", removed, kept);
    return removed;
}

int DeleteAllCovers() {
    return DeleteAllIn(kCoverDir);
}

namespace {

// Thumbnail file names of every book under `dir` (depth-limited walk).
// `epub`: the EPUB bookshelf's books (ListEpubFolder()).
bool CollectNames(const std::string& dir, int depth, std::set<std::string>* names, const volatile bool* cancel,
                  bool epub = false) {
    if (depth > 8) return true;
    std::vector<Entry> entries;
    if (!(epub ? ListEpubFolder(dir, &entries) : ListFolder(dir, &entries))) return depth > 0; // the root must be readable
    for (const Entry& e : entries) {
        if (Cancelled(cancel)) return false;
        if (e.dir) {
            if (!CollectNames(e.path, depth + 1, names, cancel, epub)) return false;
        } else {
            names->insert(ImageName(ThumbKind(e.path), e.path));
        }
    }
    return true;
}

} // namespace

int PruneThumbs(const std::string& root, const volatile bool* cancel) {
    // The flat ones moved first (they are kept by name, not where they are).
    // (some that could not be moved stay where they are, read there, and
    // are tried again at the next start)
    if (MigrateThumbs(cancel) < 0 && Cancelled(cancel)) return -1;
    const int64_t t0 = esp_timer_get_time();
    std::set<std::string> wanted;
    if (!CollectNames(root, 0, &wanted, cancel) || Cancelled(cancel)) return -1;
    int kept = 0;
    int removed = 0;
    for (int i = 0; i < kSplitDirs && !Cancelled(cancel); ++i) {
        int kept_here = 0;
        removed += PruneDir(SplitDir(i).c_str(), wanted, cancel, &kept_here);
        kept += kept_here;
    }
    // Flat ones still there after the move (MigrateThumbs() left them when
    // one could not be moved: kept until it can).
    if (!FlatLeft() && !Cancelled(cancel)) removed += PruneDir(kThumbDir, {}, cancel, nullptr);
    if (Cancelled(cancel)) {
        // Stopped among the folders (a page changed, a book opened): the rest next time.
        ESP_LOGI(TAG, "pruning thumbnails stopped: %d removed so far (%lld ms)", removed,
                 static_cast<long long>((esp_timer_get_time() - t0) / 1000));
        return -1;
    }
    ESP_LOGI(TAG, "pruned %d thumbnails (%d kept, %d books) in %lld ms", removed, kept, static_cast<int>(wanted.size()),
             static_cast<long long>((esp_timer_get_time() - t0) / 1000));
    return removed;
}

int PruneEpubThumbs(const std::string& root, const volatile bool* cancel) {
    const int64_t t0 = esp_timer_get_time();
    std::set<std::string> wanted;
    if (!CollectNames(root, 0, &wanted, cancel, true) || Cancelled(cancel)) return -1;
    int kept = 0;
    const int removed = PruneDir(kEpubThumbDir, wanted, cancel, &kept);
    ESP_LOGI(TAG, "pruned %d EPUB thumbnails (%d kept, %d books) in %lld ms", removed, kept,
             static_cast<int>(wanted.size()), static_cast<long long>((esp_timer_get_time() - t0) / 1000));
    return removed;
}

int DeleteAllThumbs() {
    int removed = DeleteAllIn(kThumbDir) + DeleteAllIn(kEpubThumbDir); // (the flat ones too)
    for (int i = 0; i < kSplitDirs; ++i) removed += DeleteAllIn(SplitDir(i).c_str());
    if (FlatLeft()) MarkSplit(); // none left in the old place
    return removed;
}

int MigrateThumbs(const volatile bool* cancel) {
    if (!FlatLeft()) return 0;
    const int64_t t0 = esp_timer_get_time();
    std::vector<std::string> names;
    if (DIR* d = opendir(kThumbDir)) {
        while (dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (IsImageFile(name)) names.push_back(name); // (the subfolders' names are not)
        }
        closedir(d);
    }
    // No thumbnail folder yet (a new card) or nothing in it: the mark at once.
    ESP_LOGI(TAG, "thumbnails to move into the subfolders: %d", static_cast<int>(names.size()));
    int moved = 0;
    int doubled = 0;
    int halves = 0;
    int failed = 0;
    for (const std::string& name : names) {
        if (Cancelled(cancel)) {
            ESP_LOGI(TAG, "moving thumbnails stopped: %d moved, %d left (%lld ms)", moved,
                     static_cast<int>(names.size()) - moved - doubled - halves - failed,
                     static_cast<long long>((esp_timer_get_time() - t0) / 1000));
            return -1;
        }
        const std::string from = FlatPath(kThumb, name);
        const bool tmp = name.size() > 4 && name.compare(name.size() - 4, 4, ".tmp") == 0;
        if (tmp) {
            // Half written (a cut off making): as the clean-up does.
            if (std::remove(from.c_str()) == 0) ++halves;
            continue;
        }
        const std::string to = PathOf(kThumb, name);
        struct stat st;
        if (stat(to.c_str(), &st) == 0) {
            // Both places: a move cut off by the power (FAT writes the new
            // entry before it removes the old one: both may point at the same
            // clusters, so removing one alone would leave the other on freed
            // ones). Both go; the thumbnail is made again when its page shows.
            std::remove(to.c_str());
            std::remove(from.c_str());
            ++doubled;
            ESP_LOGW(TAG, "thumbnail %s in both places: both removed (made again)", name.c_str());
            continue;
        }
        if (EnsureDirFor(kThumb, name) && std::rename(from.c_str(), to.c_str()) == 0) {
            ++moved;
        } else {
            ++failed;
            ESP_LOGW(TAG, "thumbnail %s not moved", name.c_str());
        }
    }
    // What is left where they were (counted again).
    int left = 0;
    if (DIR* d = opendir(kThumbDir)) {
        while (dirent* e = readdir(d)) left += IsImageFile(e->d_name) ? 1 : 0;
        closedir(d);
    }
    if (left == 0) MarkSplit();
    ESP_LOGI(TAG,
             "thumbnails moved into the subfolders: %d moved, %d in both places removed, %d half-written removed, "
             "%d not moved; %d left in the old place (%lld ms)",
             moved, doubled, halves, failed, left, static_cast<long long>((esp_timer_get_time() - t0) / 1000));
    return left == 0 ? moved : -1;
}

void ForgetBookStamps() {
    {
        std::lock_guard<std::mutex> lock(s_stamp_mutex);
        s_stamps.clear();
    }
    s_flat_state.store(0); // (the PC may have changed the folder too)
}

} // namespace shelf
