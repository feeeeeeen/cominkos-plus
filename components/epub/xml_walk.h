/**
 * @file xml_walk.h
 * @brief expat with std::function callbacks, for the small XML files of an
 *        EPUB (container, OPF, nav, NCX) and the chapters.
 *
 * HTML entities that XML does not define (&nbsp; and others) are expanded
 * by the default handler (as crosspoint-jp's ChapterHtmlSlimParser does).
 */
#pragma once

#include <functional>
#include <string>

namespace epub {

class XmlWalk {
public:
    std::function<void(const char* name, const char** atts)> on_start;
    std::function<void(const char* name)> on_end;
    std::function<void(const char* text, int len)> on_text;

    /** @brief Parse the whole document; false on an XML error (callbacks may have run). */
    bool Parse(const std::string& xml);
    /** @brief The last error ("line N: message"). */
    const std::string& Error() const { return error_; }
    /** @brief From a callback: stop the parse (Parse() then returns false, Error() "stopped"). */
    void Stop();

private:
    std::string error_;
    void* parser_ = nullptr;
    bool stopped_ = false;
};

/** @brief The name without a namespace prefix ("dc:title" -> "title"). */
const char* LocalName(const char* qname);
/** @brief An attribute's value, or nullptr. */
const char* Attribute(const char** atts, const char* name);
/** @brief The UTF-8 of an HTML entity name ("nbsp" -> U+00A0); empty when unknown. */
std::string HtmlEntity(const char* name, size_t len);

}  // namespace epub
