#include "book.h"

#include <algorithm>
#include <cstring>
#include <functional>

#include "expat.h"
#include "local/miniz.h"
#include "memory.h"
#include "xml_walk.h"

namespace epub {

namespace {

// miniz's blocks through the memory hooks (memory.h).
void* ZipAlloc(void*, size_t items, size_t size) {
    return Alloc(items * size);
}

void ZipFree(void*, void* p) {
    Free(p);
}

void* ZipRealloc(void*, void* p, size_t items, size_t size) {
    return Realloc(p, items * size);
}

int HexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string PercentDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && HexValue(s[i + 1]) >= 0 && HexValue(s[i + 2]) >= 0) {
            out.push_back(static_cast<char>(HexValue(s[i + 1]) * 16 + HexValue(s[i + 2])));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string Collapse(const std::string& s) {
    std::string out;
    bool space = false;
    for (char c : s) {
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            space = !out.empty();
            continue;
        }
        if (space) out.push_back(' ');
        space = false;
        out.push_back(c);
    }
    return out;
}

bool HasToken(const std::string& list, const char* token) {
    size_t i = 0;
    const size_t n = std::strlen(token);
    while ((i = list.find(token, i)) != std::string::npos) {
        const bool start = i == 0 || list[i - 1] == ' ';
        const bool end = i + n == list.size() || list[i + n] == ' ';
        if (start && end) return true;
        i += n;
    }
    return false;
}

}  // namespace

std::string ResolvePath(const std::string& base, const std::string& href) {
    std::string h = href;
    const size_t hash = h.find('#');
    if (hash != std::string::npos) h = h.substr(0, hash);
    h = PercentDecode(h);
    std::string joined;
    if (!h.empty() && h[0] == '/') {
        joined = h.substr(1);
    } else {
        const size_t slash = base.rfind('/');
        joined = (slash == std::string::npos ? std::string() : base.substr(0, slash + 1)) + h;
    }
    std::vector<std::string> parts;
    size_t i = 0;
    while (i <= joined.size()) {
        size_t j = joined.find('/', i);
        if (j == std::string::npos) j = joined.size();
        const std::string part = joined.substr(i, j - i);
        if (part == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        i = j + 1;
    }
    std::string out;
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k) out.push_back('/');
        out += parts[k];
    }
    return out;
}

struct Book::Zip {
    mz_zip_archive archive{};
    bool open = false;
};

Book::Book() : zip_(new Zip) {}

Book::~Book() { Close(); }

void Book::Close() {
    if (zip_ && zip_->open) {
        mz_zip_reader_end(&zip_->archive);
        zip_->open = false;
    }
    manifest_.clear();
    spine_.clear();
    toc_.clear();
    title_.clear();
    author_.clear();
    language_.clear();
    cover_image_.clear();
    content_encrypted_ = false;
    opf_path_.clear();
    nav_path_.clear();
    ncx_path_.clear();
    rtl_ = false;
}

bool Book::HasFile(const std::string& path) const {
    if (!zip_->open) return false;
    return mz_zip_reader_locate_file(&zip_->archive, path.c_str(), nullptr, 0) >= 0;
}

size_t Book::FileSize(const std::string& path) const {
    if (!zip_->open) return 0;
    const int index = mz_zip_reader_locate_file(&zip_->archive, path.c_str(), nullptr, 0);
    if (index < 0) return 0;
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zip_->archive, static_cast<mz_uint>(index), &st)) return 0;
    return static_cast<size_t>(st.m_uncomp_size);
}

bool Book::ReadFile(const std::string& path, std::string* out) const {
    if (!zip_->open) return false;
    const int index = mz_zip_reader_locate_file(&zip_->archive, path.c_str(), nullptr, 0);
    if (index < 0) return false;
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zip_->archive, static_cast<mz_uint>(index), &st)) return false;
    // No file larger than the PSRAM (16 MB) can be held; one that does not
    // fit what is free now is not read either (a picture that cannot be
    // drawn, a chapter that cannot be read: the callers' own failures).
    constexpr mz_uint64 kMaxFileBytes = 16u * 1024 * 1024;
    if (st.m_uncomp_size > kMaxFileBytes || !CanAlloc(static_cast<size_t>(st.m_uncomp_size))) {
        out->clear();
        return false;
    }
    out->resize(static_cast<size_t>(st.m_uncomp_size));
    if (st.m_uncomp_size == 0) return true;
    return mz_zip_reader_extract_to_mem(&zip_->archive, static_cast<mz_uint>(index), &(*out)[0], out->size(), 0) != 0;
}

bool Book::ReadHead(const std::string& path, size_t max_bytes, std::string* out) const {
    out->clear();
    if (!zip_->open) return false;
    const int index = mz_zip_reader_locate_file(&zip_->archive, path.c_str(), nullptr, 0);
    if (index < 0) return false;
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&zip_->archive, static_cast<mz_uint>(index), &st)) return false;
    const size_t want = static_cast<size_t>(std::min<mz_uint64>(max_bytes, st.m_uncomp_size));
    if (want == 0) return true;
    mz_zip_reader_extract_iter_state* it =
        mz_zip_reader_extract_iter_new(&zip_->archive, static_cast<mz_uint>(index), 0);
    if (!it) return false;
    out->resize(want);
    const size_t got = mz_zip_reader_extract_iter_read(it, &(*out)[0], want);
    mz_zip_reader_extract_iter_free(it);  // false when cut short (no CRC check): not an error here
    out->resize(got);
    return got > 0;
}

bool Book::Open(const std::string& path) {
    Close();
    error_.clear();
    std::memset(&zip_->archive, 0, sizeof(zip_->archive));
    zip_->archive.m_pAlloc = ZipAlloc;
    zip_->archive.m_pFree = ZipFree;
    zip_->archive.m_pRealloc = ZipRealloc;
    if (!mz_zip_reader_init_file(&zip_->archive, path.c_str(), 0)) {
        error_ = "not a ZIP file";
        return false;
    }
    zip_->open = true;
    std::string opf;
    if (!ReadContainer(&opf)) {
        if (error_.empty()) error_ = "no package document";
        Close();
        return false;
    }
    if (!ReadOpf(opf)) {
        if (error_.empty()) error_ = "bad package document";
        Close();
        return false;
    }
    std::string encryption;
    if (HasFile("META-INF/encryption.xml") && ReadFile("META-INF/encryption.xml", &encryption)) {
        content_encrypted_ = EncryptsContent(encryption);
    }
    if (!nav_path_.empty()) ReadNav(nav_path_);
    if (toc_.empty() && !ncx_path_.empty()) ReadNcx(ncx_path_);
    for (TocEntry& e : toc_) {
        for (size_t i = 0; i < spine_.size(); ++i) {
            if (spine_[i] == e.href) {
                e.spine_index = static_cast<int>(i);
                break;
            }
        }
    }
    return !spine_.empty();
}

// Every EncryptionMethod's Algorithm: font obfuscation (IDPF, Adobe) is
// allowed; any other method (AES and the like) means encrypted content.
bool Book::EncryptsContent(const std::string& xml) {
    static const char* const kFontObfuscation[] = {"http://www.idpf.org/2008/embedding",
                                                   "http://ns.adobe.com/pdf/enc#RC"};
    size_t at = 0;
    while ((at = xml.find("EncryptionMethod", at)) != std::string::npos) {
        const size_t end = xml.find('>', at);
        if (end == std::string::npos) break;
        const std::string tag = xml.substr(at, end - at);
        at = end;
        const size_t a = tag.find("Algorithm");
        if (a == std::string::npos) continue;
        const size_t q = tag.find_first_of("\"'", a);
        if (q == std::string::npos) continue;
        const size_t q2 = tag.find(tag[q], q + 1);
        if (q2 == std::string::npos) continue;
        const std::string algorithm = tag.substr(q + 1, q2 - q - 1);
        bool font = false;
        for (const char* f : kFontObfuscation) font = font || algorithm == f;
        if (!font) return true;
    }
    return false;
}

bool Book::ReadContainer(std::string* opf) {
    std::string xml;
    if (!ReadFile("META-INF/container.xml", &xml)) {
        error_ = "no META-INF/container.xml";
        return false;
    }
    std::string full_path;
    XmlWalk walk;
    walk.on_start = [&](const char* name, const char** atts) {
        if (std::strcmp(LocalName(name), "rootfile") == 0 && full_path.empty()) {
            const char* p = Attribute(atts, "full-path");
            const char* type = Attribute(atts, "media-type");
            if (p && (!type || std::strcmp(type, "application/oebps-package+xml") == 0)) full_path = p;
        }
    };
    if (!walk.Parse(xml) || full_path.empty()) {
        error_ = "bad container.xml";
        return false;
    }
    opf_path_ = PercentDecode(full_path);
    return ReadFile(opf_path_, opf);
}

bool Book::ReadOpf(const std::string& xml) {
    enum class In { None, Title, Creator, Language };
    In in = In::None;
    bool in_metadata = false, in_manifest = false, in_spine = false;
    std::string text, cover_id, toc_id;
    std::vector<std::string> spine_ids;
    std::string guide_cover;
    XmlWalk walk;
    walk.on_start = [&](const char* qname, const char** atts) {
        const char* name = LocalName(qname);
        if (std::strcmp(name, "metadata") == 0) in_metadata = true;
        else if (std::strcmp(name, "manifest") == 0) in_manifest = true;
        else if (std::strcmp(name, "spine") == 0) {
            in_spine = true;
            const char* dir = Attribute(atts, "page-progression-direction");
            rtl_ = dir && std::strcmp(dir, "rtl") == 0;
            const char* toc = Attribute(atts, "toc");
            if (toc) toc_id = toc;
        } else if (in_metadata && std::strcmp(qname, "dc:title") == 0 && title_.empty()) {
            in = In::Title;
            text.clear();
        } else if (in_metadata && std::strcmp(qname, "dc:creator") == 0 && author_.empty()) {
            in = In::Creator;
            text.clear();
        } else if (in_metadata && std::strcmp(qname, "dc:language") == 0 && language_.empty()) {
            in = In::Language;
            text.clear();
        } else if (in_metadata && std::strcmp(name, "meta") == 0) {
            const char* n = Attribute(atts, "name");
            const char* c = Attribute(atts, "content");
            if (n && c && std::strcmp(n, "cover") == 0) cover_id = c;
        } else if (in_manifest && std::strcmp(name, "item") == 0) {
            ManifestItem item;
            const char* id = Attribute(atts, "id");
            const char* href = Attribute(atts, "href");
            const char* type = Attribute(atts, "media-type");
            const char* props = Attribute(atts, "properties");
            if (!id || !href) return;
            item.id = id;
            item.href = ResolvePath(opf_path_, href);
            if (type) item.media_type = type;
            if (props) item.properties = props;
            if (HasToken(item.properties, "nav")) nav_path_ = item.href;
            if (HasToken(item.properties, "cover-image")) cover_image_ = item.href;
            if (item.media_type == "application/x-dtbncx+xml") ncx_path_ = item.href;
            manifest_.push_back(std::move(item));
        } else if (in_spine && std::strcmp(name, "itemref") == 0) {
            const char* idref = Attribute(atts, "idref");
            if (idref) spine_ids.push_back(idref);
        } else if (std::strcmp(name, "reference") == 0) {
            const char* type = Attribute(atts, "type");
            const char* href = Attribute(atts, "href");
            if (type && href && guide_cover.empty() && (std::strcmp(type, "cover") == 0)) guide_cover = href;
        }
    };
    walk.on_text = [&](const char* s, int len) {
        if (in != In::None) text.append(s, static_cast<size_t>(len));
    };
    walk.on_end = [&](const char* qname) {
        const char* name = LocalName(qname);
        if (in == In::Title && std::strcmp(qname, "dc:title") == 0) title_ = Collapse(text), in = In::None;
        else if (in == In::Creator && std::strcmp(qname, "dc:creator") == 0) author_ = Collapse(text), in = In::None;
        else if (in == In::Language && std::strcmp(qname, "dc:language") == 0) language_ = Collapse(text), in = In::None;
        else if (std::strcmp(name, "metadata") == 0) in_metadata = false;
        else if (std::strcmp(name, "manifest") == 0) in_manifest = false;
        else if (std::strcmp(name, "spine") == 0) in_spine = false;
    };
    if (!walk.Parse(xml)) {
        error_ = "bad OPF XML";
        return false;
    }
    for (const std::string& id : spine_ids) {
        for (const ManifestItem& m : manifest_) {
            if (m.id == id) {
                spine_.push_back(m.href);
                break;
            }
        }
    }
    for (const ManifestItem& m : manifest_) {
        if (cover_image_.empty() && !cover_id.empty() && m.id == cover_id) cover_image_ = m.href;
        if (ncx_path_.empty() && !toc_id.empty() && m.id == toc_id) ncx_path_ = m.href;
    }
    if (spine_.empty()) error_ = "empty spine";
    return !spine_.empty();
}

void Book::ReadNav(const std::string& path) {
    std::string xml;
    if (!ReadFile(path, &xml)) return;
    int nav_depth = -1;  // element depth of <nav epub:type="toc">
    int depth = 0;
    int list_depth = 0;
    bool in_link = false;
    std::string text, href;
    XmlWalk walk;
    walk.on_start = [&](const char* qname, const char** atts) {
        const char* name = LocalName(qname);
        ++depth;
        if (std::strcmp(name, "nav") == 0 && nav_depth < 0) {
            const char* type = Attribute(atts, "epub:type");
            if (type && HasToken(type, "toc")) nav_depth = depth;
        } else if (nav_depth >= 0 && std::strcmp(name, "ol") == 0) {
            ++list_depth;
        } else if (nav_depth >= 0 && std::strcmp(name, "a") == 0) {
            const char* h = Attribute(atts, "href");
            in_link = true;
            text.clear();
            href = h ? h : "";
        }
    };
    walk.on_text = [&](const char* s, int len) {
        if (in_link) text.append(s, static_cast<size_t>(len));
    };
    walk.on_end = [&](const char* qname) {
        const char* name = LocalName(qname);
        if (in_link && std::strcmp(name, "a") == 0) {
            in_link = false;
            TocEntry e;
            e.title = Collapse(text);
            e.href = ResolvePath(path, href);
            const size_t hash = href.find('#');
            if (hash != std::string::npos) e.fragment = href.substr(hash + 1);
            e.depth = list_depth > 0 ? list_depth - 1 : 0;
            toc_.push_back(std::move(e));
        } else if (nav_depth >= 0 && std::strcmp(name, "ol") == 0) {
            --list_depth;
        }
        if (depth == nav_depth) nav_depth = -2;  // only the first toc nav
        --depth;
    };
    walk.Parse(xml);
}

void Book::ReadNcx(const std::string& path) {
    std::string xml;
    if (!ReadFile(path, &xml)) return;
    int depth = 0;
    bool in_text = false;
    std::string text;
    std::vector<size_t> open;  // toc_ index of each open navPoint
    XmlWalk walk;
    walk.on_start = [&](const char* qname, const char** atts) {
        const char* name = LocalName(qname);
        if (std::strcmp(name, "navPoint") == 0) {
            TocEntry e;
            e.depth = depth++;
            open.push_back(toc_.size());
            toc_.push_back(std::move(e));
        } else if (std::strcmp(name, "text") == 0 && !open.empty()) {
            in_text = true;
            text.clear();
        } else if (std::strcmp(name, "content") == 0 && !open.empty()) {
            const char* src = Attribute(atts, "src");
            if (src) {
                TocEntry& e = toc_[open.back()];
                e.href = ResolvePath(path, src);
                const std::string s = src;
                const size_t hash = s.find('#');
                if (hash != std::string::npos) e.fragment = s.substr(hash + 1);
            }
        }
    };
    walk.on_text = [&](const char* s, int len) {
        if (in_text) text.append(s, static_cast<size_t>(len));
    };
    walk.on_end = [&](const char* qname) {
        const char* name = LocalName(qname);
        if (std::strcmp(name, "text") == 0 && in_text) {
            in_text = false;
            if (!open.empty() && toc_[open.back()].title.empty()) toc_[open.back()].title = Collapse(text);
        } else if (std::strcmp(name, "navPoint") == 0 && !open.empty()) {
            open.pop_back();
            --depth;
        }
    };
    walk.Parse(xml);
}

std::vector<std::string> Book::StyleSheets() const {
    std::vector<std::string> out;
    for (const ManifestItem& m : manifest_) {
        if (m.media_type == "text/css") out.push_back(m.href);
    }
    return out;
}

bool Book::PrefersVertical() const {
    const bool cjk = language_.compare(0, 2, "ja") == 0 || language_.compare(0, 2, "zh") == 0;
    return rtl_ && cjk;
}

}  // namespace epub
