/*
 * An EPUB: the ZIP (miniz), META-INF/container.xml, the package document
 * (OPF: title, author, language, manifest, spine, page progression, cover)
 * and the table of contents (EPUB 3 nav or NCX).
 *
 * The OPF, container and TOC reading follows crosspoint-jp's parsers
 * (lib/Epub/Epub/parsers/{ContainerParser,ContentOpfParser,TocNavParser,
 * TocNcxParser}.cpp, e38baec; MIT, LICENSE-crosspoint-jp), rewritten for
 * a book read whole into memory (no cache files, no 1 KB streaming).
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace epub {

struct ManifestItem {
    std::string id;
    std::string href;        // path in the ZIP (resolved against the OPF)
    std::string media_type;
    std::string properties;
};

struct TocEntry {
    std::string title;
    std::string href;        // path in the ZIP, without the fragment
    std::string fragment;
    int depth = 0;
    int spine_index = -1;    // -1: not in the spine
};

/** @brief `href` (relative, maybe %-escaped, maybe with #fragment) against the file `base`. */
std::string ResolvePath(const std::string& base, const std::string& href);

class Book {
public:
    Book();
    ~Book();
    Book(const Book&) = delete;
    Book& operator=(const Book&) = delete;

    /** @brief Open the file and read its structure; false (and Error()) when it is not a readable EPUB. */
    bool Open(const std::string& path);
    void Close();

    /** @brief A file of the book by its path in the ZIP. */
    bool ReadFile(const std::string& path, std::string* out) const;
    bool HasFile(const std::string& path) const;
    /** @brief The first `max_bytes` (or fewer) of a file, unpacked only that far (a picture's header). */
    bool ReadHead(const std::string& path, size_t max_bytes, std::string* out) const;
    /** @brief A file's size (uncompressed), 0 when there is none. */
    size_t FileSize(const std::string& path) const;

    const std::string& Title() const { return title_; }
    const std::string& Author() const { return author_; }
    const std::string& Language() const { return language_; }
    /** @brief The spine's page-progression-direction is rtl. */
    bool RightToLeft() const { return rtl_; }
    /** @brief Japanese or Chinese, bound right to left: set vertically unless the reader says otherwise. */
    bool PrefersVertical() const;
    const std::string& CoverImage() const { return cover_image_; }
    const std::string& OpfPath() const { return opf_path_; }

    /** @brief Spine items (paths in the ZIP), in reading order. */
    const std::vector<std::string>& Spine() const { return spine_; }
    const std::vector<ManifestItem>& Manifest() const { return manifest_; }
    const std::vector<TocEntry>& Toc() const { return toc_; }
    /** @brief The style sheets the manifest lists (paths in the ZIP), in manifest order. */
    std::vector<std::string> StyleSheets() const;

    const std::string& Error() const { return error_; }

    /**
     * @brief META-INF/encryption.xml encrypts something other than fonts
     *        (copy protection, DRM). Font obfuscation alone does not count.
     */
    bool ContentEncrypted() const { return content_encrypted_; }
    /** @brief The rule of ContentEncrypted() on the text of an encryption.xml. */
    static bool EncryptsContent(const std::string& encryption_xml);

private:
    bool ReadContainer(std::string* opf);
    bool ReadOpf(const std::string& xml);
    void ReadNav(const std::string& path);
    void ReadNcx(const std::string& path);

    struct Zip;
    std::unique_ptr<Zip> zip_;
    std::string opf_path_;
    std::string title_, author_, language_;
    bool rtl_ = false;
    std::string cover_image_;
    bool content_encrypted_ = false;
    std::string nav_path_, ncx_path_;
    std::vector<ManifestItem> manifest_;
    std::vector<std::string> spine_;
    std::vector<TocEntry> toc_;
    std::string error_;
};

}  // namespace epub
