#include "xml_walk.h"

#include <cctype>
#include <cstring>

#include "expat.h"
#include "memory.h"
#include "utf8.h"

namespace epub {

namespace {

struct Entity {
    const char* name;
    uint32_t cp;
};

// The HTML entities seen in EPUBs (XML itself has amp, lt, gt, quot, apos).
constexpr Entity kEntities[] = {
    {"nbsp", 0xA0},    {"ensp", 0x2002},  {"emsp", 0x2003},  {"thinsp", 0x2009}, {"zwnj", 0x200C},
    {"zwj", 0x200D},   {"shy", 0xAD},     {"ndash", 0x2013}, {"mdash", 0x2014},  {"hellip", 0x2026},
    {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201C}, {"rdquo", 0x201D},  {"laquo", 0xAB},
    {"raquo", 0xBB},   {"copy", 0xA9},    {"reg", 0xAE},     {"trade", 0x2122},  {"middot", 0xB7},
    {"bull", 0x2022},  {"times", 0xD7},   {"divide", 0xF7},  {"deg", 0xB0},      {"para", 0xB6},
    {"sect", 0xA7},    {"yen", 0xA5},     {"euro", 0x20AC},  {"pound", 0xA3},    {"cent", 0xA2},
    {"larr", 0x2190},  {"rarr", 0x2192},  {"uarr", 0x2191},  {"darr", 0x2193},   {"prime", 0x2032},
    {"Prime", 0x2033}, {"minus", 0x2212}, {"frac12", 0xBD},  {"iexcl", 0xA1},    {"iquest", 0xBF},
};

bool IsXmlEntity(const char* s, size_t len) {
    static const char* kXml[] = {"amp", "lt", "gt", "quot", "apos"};
    for (const char* x : kXml) {
        if (std::strlen(x) == len && std::memcmp(s, x, len) == 0) return true;
    }
    return len > 0 && s[0] == '#';
}

// Replace the HTML entities expat would reject (no DTD declares them).
std::string ExpandHtmlEntities(const std::string& xml) {
    if (xml.find('&') == std::string::npos) return xml;
    std::string out;
    out.reserve(xml.size());
    size_t i = 0;
    while (i < xml.size()) {
        if (xml[i] == '&') {
            size_t j = i + 1;
            while (j < xml.size() && j - i < 12 && (std::isalnum(static_cast<unsigned char>(xml[j])) || xml[j] == '#')) ++j;
            if (j < xml.size() && xml[j] == ';' && !IsXmlEntity(xml.c_str() + i + 1, j - i - 1)) {
                const std::string u = HtmlEntity(xml.c_str() + i + 1, j - i - 1);
                if (!u.empty()) {
                    out += u;
                    i = j + 1;
                    continue;
                }
            }
        }
        out.push_back(xml[i++]);
    }
    return out;
}

void XMLCALL Start(void* ud, const XML_Char* name, const XML_Char** atts) {
    auto* w = static_cast<XmlWalk*>(ud);
    if (w->on_start) w->on_start(name, atts);
}

void XMLCALL End(void* ud, const XML_Char* name) {
    auto* w = static_cast<XmlWalk*>(ud);
    if (w->on_end) w->on_end(name);
}

void XMLCALL Text(void* ud, const XML_Char* s, int len) {
    auto* w = static_cast<XmlWalk*>(ud);
    if (w->on_text) w->on_text(s, len);
}

}  // namespace

std::string HtmlEntity(const char* name, size_t len) {
    for (const Entity& e : kEntities) {
        if (std::strlen(e.name) == len && std::memcmp(e.name, name, len) == 0) {
            std::string out;
            Utf8Append(out, e.cp);
            return out;
        }
    }
    return std::string();
}

const char* LocalName(const char* qname) {
    const char* colon = std::strrchr(qname, ':');
    return colon ? colon + 1 : qname;
}

const char* Attribute(const char** atts, const char* name) {
    if (!atts) return nullptr;
    for (int i = 0; atts[i]; i += 2) {
        if (std::strcmp(atts[i], name) == 0) return atts[i + 1];
    }
    return nullptr;
}

void XmlWalk::Stop() {
    if (parser_ && !stopped_) {
        stopped_ = true;
        XML_StopParser(static_cast<XML_Parser>(parser_), XML_FALSE);
    }
}

bool XmlWalk::Parse(const std::string& raw) {
    error_.clear();
    stopped_ = false;
    // The entities expanded into a copy of the whole document: only when it
    // can be had (see MemoryHooks::can_alloc).
    if (raw.find('&') != std::string::npos && !CanAlloc(raw.size())) {
        error_ = "no memory for the document";
        return false;
    }
    const std::string xml = ExpandHtmlEntities(raw);
    // expat's blocks through the memory hooks (PSRAM on the device).
    static const XML_Memory_Handling_Suite kMemory = {Alloc, Realloc, Free};
    XML_Parser p = XML_ParserCreate_MM("UTF-8", &kMemory, nullptr);
    if (!p) {
        error_ = "no memory";
        return false;
    }
    parser_ = p;
    XML_SetUserData(p, this);
    XML_SetElementHandler(p, Start, End);
    XML_SetCharacterDataHandler(p, Text);
    const XML_Status st = XML_Parse(p, xml.data(), static_cast<int>(xml.size()), XML_TRUE);
    const bool ok = st != XML_STATUS_ERROR && !stopped_;
    if (stopped_) {
        error_ = "stopped";
    } else if (!ok) {
        error_ = "line " + std::to_string(XML_GetCurrentLineNumber(p)) + ": " + XML_ErrorString(XML_GetErrorCode(p));
    }
    XML_ParserFree(p);
    parser_ = nullptr;
    return ok;
}

}  // namespace epub
