#include "ft_font.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_ADVANCES_H
#include FT_MODULE_H
#include FT_OUTLINE_H
#include FT_SIZES_H
#include FT_SYSTEM_H
#include FT_TRUETYPE_TABLES_H
#include FT_TRUETYPE_TAGS_H

namespace text_font {

namespace {

constexpr uint32_t kFallbackBit = 1u << 24;
constexpr FT_Int32 kLoadFlags = FT_LOAD_NO_HINTING;
constexpr size_t kBlock = 4096;  // the vendor's read window
constexpr size_t kWays = 4;
constexpr int32_t kAdvanceUnknown = INT32_MIN;
constexpr size_t kKeptRing = 16384;  // glyphs kept at most (whatever their bytes)

// FreeType's memory through the provider's allocator (counted).
void* MemAlloc(FT_Memory memory, long size) {
    return static_cast<FtFontProvider*>(memory->user)->FtAlloc(static_cast<size_t>(size));
}

void MemFree(FT_Memory memory, void* block) {
    static_cast<FtFontProvider*>(memory->user)->FtFree(block);
}

void* MemRealloc(FT_Memory memory, long cur_size, long new_size, void* block) {
    return static_cast<FtFontProvider*>(memory->user)
        ->FtRealloc(block, static_cast<size_t>(cur_size), static_cast<size_t>(new_size));
}

int ScaleUp(int units, int px, int upem) {  // ceil(units * px / upem) for units >= 0
    return static_cast<int>((static_cast<int64_t>(units) * px + upem - 1) / upem);
}

}  // namespace

// 32-bit values by index, in pages of 256 made when first written: a face's
// character map (65,536 entries) and a size's advances (one per glyph, about
// 17,800 in Noto Sans JP) cost only the pages a book touches.
class PagedTable {
public:
    PagedTable() = default;
    PagedTable(const PagedTable&) = delete;
    PagedTable& operator=(const PagedTable&) = delete;
    ~PagedTable() { Release(); }

    bool Init(FtFontProvider* owner, size_t count, uint32_t empty) {
        owner_ = owner;
        empty_ = empty;
        count_ = count;
        page_count_ = (count + 255) / 256;
        pages_ = static_cast<uint32_t**>(owner_->Alloc(page_count_ * sizeof(uint32_t*)));
        if (!pages_) return false;
        for (size_t i = 0; i < page_count_; ++i) pages_[i] = nullptr;
        Account(page_count_ * sizeof(uint32_t*));
        return true;
    }
    uint32_t Get(size_t i) const {
        if (i >= count_ || !pages_) return empty_;
        const uint32_t* page = pages_[i >> 8];
        return page ? page[i & 255] : empty_;
    }
    void Set(size_t i, uint32_t v) {
        if (i >= count_ || !pages_) return;
        uint32_t*& page = pages_[i >> 8];
        if (!page) {
            page = static_cast<uint32_t*>(owner_->Alloc(256 * sizeof(uint32_t)));
            if (!page) return;
            for (int k = 0; k < 256; ++k) page[k] = empty_;
            Account(256 * sizeof(uint32_t));
        }
        page[i & 255] = v;
    }
    void Release() {
        if (!pages_) return;
        for (size_t i = 0; i < page_count_; ++i) {
            if (pages_[i]) {
                owner_->Free(pages_[i]);
                Account(-static_cast<long>(256 * sizeof(uint32_t)));
            }
        }
        owner_->Free(pages_);
        Account(-static_cast<long>(page_count_ * sizeof(uint32_t*)));
        pages_ = nullptr;
    }

private:
    void Account(long bytes) {
        size_t& t = owner_->MutableStats().table_bytes;
        t = static_cast<size_t>(static_cast<long>(t) + bytes);
    }
    FtFontProvider* owner_ = nullptr;
    uint32_t** pages_ = nullptr;
    size_t count_ = 0, page_count_ = 0;
    uint32_t empty_ = 0;
};

// A font file: read through a cache of 4 KB blocks (vendor ttf_face.cc), or
// whole into memory (cache 0).
class Face {
public:
    explicit Face(FtFontProvider* owner) : owner_(owner) {}
    ~Face() {
        if (face) FT_Done_Face(face);
        if (file_) std::fclose(file_);
        owner_->Free(blocks_);
        owner_->Free(slots_);
        owner_->Free(whole_);
        owner_->MutableStats().read_cache_bytes -= cache_held_;
    }

    bool Open(FT_Library lib, const std::string& path, size_t cache_bytes, std::string* error) {
        file_ = std::fopen(path.c_str(), "rb");
        if (!file_ || std::fseek(file_, 0, SEEK_END) != 0) {
            *error = "cannot read " + path;
            return false;
        }
        const long n = std::ftell(file_);
        if (n <= 0) {
            *error = "empty " + path;
            return false;
        }
        size_ = static_cast<size_t>(n);
        FT_Error e;
        if (cache_bytes == 0) {
            whole_ = static_cast<uint8_t*>(owner_->Alloc(size_));
            if (!whole_ || std::fseek(file_, 0, SEEK_SET) != 0 || std::fread(whole_, 1, size_, file_) != size_) {
                *error = "cannot read " + path;
                return false;
            }
            owner_->MutableStats().file_bytes += size_;
            cache_held_ = size_;
            owner_->MutableStats().read_cache_bytes += cache_held_;
            std::fclose(file_);
            file_ = nullptr;
            e = FT_New_Memory_Face(lib, whole_, static_cast<FT_Long>(size_), 0, &face);
        } else {
            const size_t groups = (size_ + kBlock * kWays - 1) / (kBlock * kWays);
            size_t count = cache_bytes / kBlock / kWays * kWays;
            if (count < kWays) count = kWays;
            if (count > groups * kWays) count = groups * kWays;
            block_count_ = count;
            blocks_ = static_cast<uint8_t*>(owner_->Alloc(block_count_ * kBlock));
            slots_ = static_cast<Slot*>(owner_->Alloc(block_count_ * sizeof(Slot)));
            if (!blocks_ || !slots_) {
                *error = "no memory for the read cache of " + path;
                return false;
            }
            for (size_t i = 0; i < block_count_; ++i) slots_[i] = Slot{};
            cache_held_ = block_count_ * (kBlock + sizeof(Slot));
            owner_->MutableStats().read_cache_bytes += cache_held_;
            std::memset(&rec_, 0, sizeof(rec_));
            rec_.size = static_cast<unsigned long>(size_);
            rec_.descriptor.pointer = this;
            rec_.read = Read;
            rec_.close = Close;
            FT_Open_Args args{};
            args.flags = FT_OPEN_STREAM;
            args.stream = &rec_;
            e = FT_Open_Face(lib, &args, 0, &face);
        }
        if (e != 0) {
            *error = "FreeType cannot open " + path;
            face = nullptr;
            return false;
        }
        FT_Select_Charmap(face, FT_ENCODING_UNICODE);
        bmp.Init(owner_, 0x10000, 0);
        info.family = face->family_name ? face->family_name : "";
        info.style = face->style_name ? face->style_name : "";
        info.units_per_em = face->units_per_EM;
        info.glyphs = static_cast<int>(face->num_glyphs);
        info.ascender = face->ascender;
        info.descender = face->descender;
        info.has_kern = FT_HAS_KERNING(face);
        if (const auto* os2 = static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2))) {
            info.typo_ascender = os2->sTypoAscender;
            info.typo_descender = os2->sTypoDescender;
        }
        // The ideographic em box from a reference ideograph's ink: its centre
        // is the box centre (fonts whose ascender - descender is not the em,
        // as LINE Seed JP's 1152 / -458, give no box otherwise).
        const FT_UInt ref = FT_Get_Char_Index(face, 0x56FD);  // 国
        if (ref && FT_Load_Glyph(face, ref, FT_LOAD_NO_SCALE) == 0 && face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            FT_BBox box;
            FT_Outline_Get_CBox(&face->glyph->outline, &box);
            if (box.yMax > box.yMin) em_center_units = static_cast<int>((box.yMin + box.yMax) / 2);
        }
        FT_ULong len = 0;
        if (FT_Load_Sfnt_Table(face, TTAG_GSUB, 0, nullptr, &len) == 0 && len > 0) {
            auto* gsub = static_cast<uint8_t*>(owner_->Alloc(len));
            if (gsub && FT_Load_Sfnt_Table(face, TTAG_GSUB, 0, gsub, &len) == 0) {
                vert.Parse(gsub, len, &info.vert);
            }
            owner_->Free(gsub);
        }
        return true;
    }

    // Pixels from the ideographic em box's top to the baseline at `px`: a
    // reference ideograph's ink centred in the box; else the OS/2 typo
    // ascender when typo ascender - descender is the em (as in CJK fonts),
    // else the hhea ascender's share of ascender - descender.
    int EmTop(int px) const {
        const int upem = info.units_per_em > 0 ? info.units_per_em : 1000;
        if (em_center_units != kNoCenter) {
            return static_cast<int>((static_cast<int64_t>(em_center_units + upem / 2) * px + upem / 2) / upem);
        }
        if (info.typo_ascender > 0 && info.typo_ascender - info.typo_descender == upem) {
            return static_cast<int>((static_cast<int64_t>(info.typo_ascender) * px + upem / 2) / upem);
        }
        const int span = info.ascender - info.descender;
        if (span <= 0) return px * 88 / 100;
        return static_cast<int>((static_cast<int64_t>(info.ascender) * px + span / 2) / span);
    }

    static constexpr int kNoCenter = -100000;
    FT_Face face = nullptr;
    PagedTable bmp;  // cp -> glyph id + 1 over this face and the fallback (0: not looked up)
    int em_center_units = kNoCenter;  // height of the ideographic em box's centre, font units
    VertTable vert;
    FaceInfo info;

private:
    struct Slot {
        size_t offset = SIZE_MAX;
        uint64_t used = 0;
    };

    size_t ReadFile(size_t offset, uint8_t* buffer, size_t n) {
        if (position_ != offset && std::fseek(file_, static_cast<long>(offset), SEEK_SET) != 0) {
            position_ = SIZE_MAX;
            return 0;
        }
        const size_t got = std::fread(buffer, 1, n, file_);
        position_ = offset + got;
        owner_->MutableStats().file_bytes += got;
        return got;
    }

    static unsigned long Read(FT_Stream stream, unsigned long offset, unsigned char* buffer, unsigned long n) {
        Face& f = *static_cast<Face*>(stream->descriptor.pointer);
        if (offset > f.size_) return n == 0 ? 1 : 0;  // a seek past the end fails
        if (n == 0) return 0;
        const size_t wanted = n < f.size_ - offset ? n : f.size_ - offset;
        size_t got = 0;
        Stats& st = f.owner_->MutableStats();
        while (got < wanted) {
            const size_t pos = offset + got;
            const size_t base = pos / kBlock * kBlock;
            const uint32_t hash = static_cast<uint32_t>(base / kBlock) * 2654435761u;
            const size_t first = static_cast<size_t>((static_cast<uint64_t>(hash) * (f.block_count_ / kWays)) >> 32) * kWays;
            size_t slot = first;
            bool cached = false;
            for (size_t i = first; i < first + kWays; ++i) {
                if (f.slots_[i].offset == base) {
                    slot = i;
                    cached = true;
                    break;
                }
                if (f.slots_[i].used < f.slots_[slot].used) slot = i;
            }
            if (cached) {
                ++st.block_hits;
            } else {
                ++st.block_misses;
                f.slots_[slot].offset = SIZE_MAX;
                const size_t size = kBlock < f.size_ - base ? kBlock : f.size_ - base;
                if (f.ReadFile(base, f.blocks_ + slot * kBlock, size) != size) {
                    std::clearerr(f.file_);
                    break;
                }
                f.slots_[slot].offset = base;
            }
            f.slots_[slot].used = ++f.clock_;
            const size_t within = pos - base;
            size_t len = wanted - got;
            if (len > kBlock - within) len = kBlock - within;
            std::memcpy(buffer + got, f.blocks_ + slot * kBlock + within, len);
            got += len;
        }
        return static_cast<unsigned long>(got);
    }

    static void Close(FT_Stream) {}  // the file is closed with the Face

    FtFontProvider* owner_;
    FILE* file_ = nullptr;
    size_t size_ = 0;
    size_t position_ = SIZE_MAX;
    uint8_t* whole_ = nullptr;
    uint8_t* blocks_ = nullptr;
    Slot* slots_ = nullptr;
    size_t block_count_ = 0;
    uint64_t clock_ = 0;
    size_t cache_held_ = 0;
    FT_StreamRec_ rec_{};
};

namespace {

class FtFont : public epub::TextFont {
public:
    FtFont(FtFontProvider* owner, Face* main, Face* fallback, int px)
        : owner_(owner), main_(main), fallback_(fallback), px_(px) {
        FT_New_Size(main_->face, &size_main_);
        FT_Activate_Size(size_main_);
        FT_Set_Pixel_Sizes(main_->face, 0, static_cast<FT_UInt>(px));
        if (fallback_) {
            FT_New_Size(fallback_->face, &size_fb_);
            FT_Activate_Size(size_fb_);
            FT_Set_Pixel_Sizes(fallback_->face, 0, static_cast<FT_UInt>(px));
        }
        const int upem = main_->info.units_per_em > 0 ? main_->info.units_per_em : 1000;
        asc_ = ScaleUp(main_->info.ascender, px, upem);
        desc_ = ScaleUp(-main_->info.descender, px, upem);
        em_top_ = main_->EmTop(px);
        adv_main_.Init(owner_, static_cast<size_t>(main_->info.glyphs), static_cast<uint32_t>(kAdvanceUnknown));
        if (fallback_) {
            adv_fb_.Init(owner_, static_cast<size_t>(fallback_->info.glyphs), static_cast<uint32_t>(kAdvanceUnknown));
        }
    }

    ~FtFont() override { ForgetGlyphs(); }

    int Em() const override { return px_; }
    int Ascender() const override { return asc_; }
    int Descender() const override { return desc_; }
    int EmBoxTop() const override { return em_top_; }

    uint32_t GlyphIndex(uint32_t cp) override { return owner_->Lookup(main_, cp); }

    int32_t Advance(uint32_t glyph) override {
        if (glyph == 0) return 0;
        const bool fb = (glyph & kFallbackBit) != 0;
        const uint32_t g = glyph & ~kFallbackBit;
        PagedTable& table = fb ? adv_fb_ : adv_main_;
        Face* face = fb ? fallback_ : main_;
        if (!face) return 0;
        const int32_t known = static_cast<int32_t>(table.Get(g));
        if (known != kAdvanceUnknown) return known;
        FT_Fixed v = 0;
        FT_Face f = Select(glyph);
        if (FT_Get_Advance(f, g, kLoadFlags, &v) != 0) v = 0;
        const int32_t a = static_cast<int32_t>((v + 512) >> 10);  // 16.16 -> 26.6
        table.Set(g, static_cast<uint32_t>(a));
        return a;
    }

    int32_t Kerning(uint32_t left, uint32_t right) override {
        if (!main_->info.has_kern || ((left | right) & kFallbackBit)) return 0;
        FT_Vector v{};
        Select(left);
        if (FT_Get_Kerning(main_->face, left, right, FT_KERNING_UNFITTED, &v) != 0) return 0;
        return static_cast<int32_t>(v.x);
    }

    uint32_t VerticalGlyph(uint32_t glyph) override {
        if (glyph & kFallbackBit) return fallback_->vert.Map(glyph & ~kFallbackBit) | kFallbackBit;
        return main_->vert.Map(glyph);
    }

    bool Glyph(uint32_t glyph, epub::GlyphImage* out) override {
        if (glyph == 0) return false;
        Stats& st = owner_->MutableStats();
        auto it = cache_.find(glyph);
        if (it != cache_.end()) {
            ++st.glyph_hits;
        } else {
            ++st.glyph_misses;
            const int64_t t0 = owner_->GetOptions().clock_us ? owner_->GetOptions().clock_us() : 0;
            Cached c;
            FT_Face f = Select(glyph);
            if (FT_Load_Glyph(f, glyph & ~kFallbackBit, kLoadFlags) == 0 &&
                (f->glyph->format == FT_GLYPH_FORMAT_BITMAP || FT_Render_Glyph(f->glyph, FT_RENDER_MODE_NORMAL) == 0)) {
                const FT_Bitmap& bm = f->glyph->bitmap;
                c.ok = true;
                if (bm.pixel_mode == FT_PIXEL_MODE_GRAY && bm.width > 0 && bm.rows > 0) {
                    c.left = static_cast<int16_t>(f->glyph->bitmap_left);
                    c.top = static_cast<int16_t>(f->glyph->bitmap_top);
                    c.width = static_cast<uint16_t>(bm.width);
                    c.height = static_cast<uint16_t>(bm.rows);
                    const size_t bytes = static_cast<size_t>(c.width) * c.height;
                    c.pixels = static_cast<uint8_t*>(owner_->Alloc(bytes));
                    if (c.pixels == nullptr) {
                        c.ok = false;
                    } else {
                        const int pitch = bm.pitch >= 0 ? bm.pitch : -bm.pitch;
                        for (int y = 0; y < c.height; ++y) {
                            const int src = bm.pitch >= 0 ? y : (c.height - 1 - y);
                            std::memcpy(c.pixels + static_cast<size_t>(y) * c.width,
                                        bm.buffer + static_cast<ptrdiff_t>(src) * pitch, c.width);
                        }
                    }
                }
            }
            if (owner_->GetOptions().clock_us) st.render_us += owner_->GetOptions().clock_us() - t0;
            const size_t bytes = static_cast<size_t>(c.width) * c.height;
            it = cache_.emplace(glyph, c).first;
            ++st.glyphs_kept;
            st.glyph_bytes += bytes;
            owner_->Kept(this, glyph, bytes);  // may drop older glyphs (never this one)
            it = cache_.find(glyph);
            if (it == cache_.end()) return false;
        }
        const Cached& c = it->second;
        if (!c.ok) return false;
        out->left = c.left;
        out->top = c.top;
        out->width = c.width;
        out->height = c.height;
        out->pitch = c.width;
        out->coverage = c.pixels;
        return c.pixels != nullptr || c.width == 0;
    }

    // A glyph the provider drops (the oldest past the limit): its bytes, 0 when not here.
    size_t Evict(uint32_t glyph) {
        const auto it = cache_.find(glyph);
        if (it == cache_.end()) return 0;
        const size_t bytes = static_cast<size_t>(it->second.width) * it->second.height;
        owner_->Free(it->second.pixels);
        cache_.erase(it);
        Stats& st = owner_->MutableStats();
        --st.glyphs_kept;
        st.glyph_bytes -= bytes;
        ++st.glyph_evicted;
        return bytes;
    }

    void ForgetGlyphs() {
        Stats& st = owner_->MutableStats();
        for (auto& kv : cache_) {
            const size_t bytes = static_cast<size_t>(kv.second.width) * kv.second.height;
            owner_->Free(kv.second.pixels);
            --st.glyphs_kept;
            st.glyph_bytes -= bytes;
            owner_->Dropped(bytes);
        }
        cache_.clear();
    }

private:
    struct Cached {
        bool ok = false;
        int16_t left = 0, top = 0;
        uint16_t width = 0, height = 0;
        uint8_t* pixels = nullptr;
    };

    FT_Face Select(uint32_t glyph) {
        if ((glyph & kFallbackBit) && fallback_) {
            FT_Activate_Size(size_fb_);
            return fallback_->face;
        }
        FT_Activate_Size(size_main_);
        return main_->face;
    }

    FtFontProvider* owner_;
    Face* main_;
    Face* fallback_;
    FT_Size size_main_ = nullptr;
    FT_Size size_fb_ = nullptr;
    int px_;
    int asc_ = 0, desc_ = 0, em_top_ = 0;
    PagedTable adv_main_;
    PagedTable adv_fb_;
    std::unordered_map<uint32_t, Cached> cache_;
};

}  // namespace

struct FtFontProvider::Lib {
    FT_MemoryRec_ memory{};
    FT_Library lib = nullptr;
    ~Lib() {
        if (lib) FT_Done_Library(lib);
    }
};

FtFontProvider::FtFontProvider() : FtFontProvider(Options()) {}

FtFontProvider::FtFontProvider(const Options& options) : options_(options), lib_(new Lib) {}

FtFontProvider::~FtFontProvider() {
    fonts_.clear();  // sizes and glyphs before their faces
    regular_.reset();
    bold_.reset();
    fallback_.reset();
    lib_.reset();
    Free(order_);
}

void* FtFontProvider::Alloc(size_t n) const {
    if (n == 0) n = 1;
    return options_.alloc ? options_.alloc(n) : std::malloc(n);
}

void FtFontProvider::Free(void* p) const {
    if (p == nullptr) return;
    if (options_.free) options_.free(p);
    else std::free(p);
}

// FreeType's blocks carry their size before them (8 bytes, for the count).
void* FtFontProvider::FtAlloc(size_t n) {
    auto* p = static_cast<size_t*>(Alloc(n + 8));
    if (!p) return nullptr;
    p[0] = n;
    stats_.freetype_bytes += n;
    if (stats_.freetype_bytes > stats_.freetype_peak) stats_.freetype_peak = stats_.freetype_bytes;
    return reinterpret_cast<char*>(p) + 8;
}

void FtFontProvider::FtFree(void* q) {
    if (!q) return;
    auto* p = reinterpret_cast<size_t*>(static_cast<char*>(q) - 8);
    stats_.freetype_bytes -= p[0];
    Free(p);
}

void* FtFontProvider::FtRealloc(void* block, size_t cur, size_t n) {
    void* p = FtAlloc(n);
    if (p == nullptr) return nullptr;
    if (block != nullptr) {
        std::memcpy(p, block, cur < n ? cur : n);
        FtFree(block);
    }
    return p;
}

bool FtFontProvider::Open(const std::string& regular, const std::string& bold, const std::string& fallback) {
    if (!lib_->lib) {
        lib_->memory.user = this;
        lib_->memory.alloc = MemAlloc;
        lib_->memory.free = MemFree;
        lib_->memory.realloc = MemRealloc;
        if (FT_New_Library(&lib_->memory, &lib_->lib) != 0) {
            lib_->lib = nullptr;
            error_ = "FreeType did not start";
            return false;
        }
        FT_Add_Default_Modules(lib_->lib);
        FT_Set_Default_Properties(lib_->lib);
    }
    if (!order_) {
        order_ = static_cast<KeptGlyph*>(Alloc(kKeptRing * sizeof(KeptGlyph)));
        if (!order_) {
            error_ = "no memory for the font tables";
            return false;
        }
        order_cap_ = kKeptRing;
    }
    regular_.reset(new Face(this));
    if (!regular_->Open(lib_->lib, regular, options_.stream_cache_bytes, &error_)) {
        regular_.reset();
        return false;
    }
    if (!bold.empty()) {
        bold_.reset(new Face(this));
        if (!bold_->Open(lib_->lib, bold, options_.stream_cache_bytes / 3, &error_)) bold_.reset();
    }
    if (!fallback.empty()) {
        fallback_.reset(new Face(this));
        if (!fallback_->Open(lib_->lib, fallback, options_.fallback_cache_bytes, &error_)) fallback_.reset();
    }
    return true;
}

epub::TextFont* FtFontProvider::Get(int pixel_size, bool bold) {
    if (!regular_ || pixel_size < 4 || pixel_size > 400) return nullptr;
    if (bold && !bold_) bold = false;
    auto& slot = fonts_[{pixel_size, bold}];
    if (!slot) slot.reset(new FtFont(this, bold ? bold_.get() : regular_.get(), fallback_.get(), pixel_size));
    return slot.get();
}

uint32_t FtFontProvider::Lookup(Face* main, uint32_t cp) {
    if (!main) return 0;
    if (cp < 0x10000) {
        const uint32_t known = main->bmp.Get(cp);
        if (known != 0) return known - 1;
    }
    uint32_t g = FT_Get_Char_Index(main->face, cp);
    if (g == 0) {
        const uint32_t fb = fallback_ ? FT_Get_Char_Index(fallback_->face, cp) : 0;
        g = fb ? (fb | kFallbackBit) : 0;
        if (cp > 0x20 && main == regular_.get()) NoteMissing(cp, g == 0);
    }
    if (cp < 0x10000) main->bmp.Set(cp, g + 1);
    return g;
}

void FtFontProvider::Kept(void* font, uint32_t glyph, size_t bytes) {
    if (order_cap_ == 0) return;
    // Room in the ring, then within the byte limit: the oldest go.
    auto evict_oldest = [this]() {
        const KeptGlyph k = order_[order_head_];
        order_head_ = (order_head_ + 1) % order_cap_;
        --order_count_;
        static_cast<FtFont*>(k.font)->Evict(k.glyph);
    };
    if (order_count_ == order_cap_) evict_oldest();
    order_[(order_head_ + order_count_) % order_cap_] = {font, glyph, static_cast<uint32_t>(bytes)};
    ++order_count_;
    const size_t limit = options_.glyph_cache_bytes;
    while (limit > 0 && stats_.glyph_bytes > limit && order_count_ > 1) evict_oldest();
}

void FtFontProvider::Dropped(size_t bytes) {
    (void)bytes;  // the ring's entries of dropped glyphs find nothing when they come up
}

void FtFontProvider::ForgetGlyphs() {
    for (auto& kv : fonts_) static_cast<FtFont*>(kv.second.get())->ForgetGlyphs();
    order_head_ = order_count_ = 0;
}

const FaceInfo& FtFontProvider::RegularInfo() const {
    static const FaceInfo kNone;
    return regular_ ? regular_->info : kNone;
}

bool FtFontProvider::MainHas(uint32_t cp) const {
    return regular_ && FT_Get_Char_Index(regular_->face, cp) != 0;
}

bool FtFontProvider::FallbackHas(uint32_t cp) const {
    return fallback_ && FT_Get_Char_Index(fallback_->face, cp) != 0;
}

uint32_t FtFontProvider::MainGlyph(uint32_t cp) const {
    return regular_ ? FT_Get_Char_Index(regular_->face, cp) : 0;
}

uint32_t FtFontProvider::MainVert(uint32_t glyph) const {
    if (!regular_ || glyph == 0) return 0;
    const uint32_t v = regular_->vert.Map(glyph);
    return v == glyph ? 0 : v;
}

void FtFontProvider::NoteMissing(uint32_t cp, bool anywhere) {
    ++missing_main_[cp];
    if (anywhere) missing_all_.insert(cp);
}

}  // namespace text_font
