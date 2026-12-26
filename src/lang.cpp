// Translations of Sherman's own text (lang.h). The tables are lang/<language>.txt, built in as
// build/lang_tables.inc by tools/lang_build.py.
#include "lang.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#ifdef _WIN32
#include <windows.h>
#endif

namespace {
struct LangPair { const char* en; const char* tr; };
struct LangTable { const char* name; const LangPair* pairs; };
#include "lang_tables.inc"

std::mutex s_lock;
std::string s_current = "english";
std::unordered_map<std::string, const char*> s_map;
std::deque<std::string> s_own;                   // a player's own texts (kept for the map's pointers)

std::string Lower(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); return s; }
}

namespace lang {

void Set(const std::string& language) {
    std::lock_guard<std::mutex> lk(s_lock);
    s_map.clear();
    s_current = "english";
    std::string l = Lower(language);
    for (const LangTable* t = kLangTables; t->name; t++)
        if (l == t->name) {
            s_current = t->name;
            for (const LangPair* p = t->pairs; p->en; p++) s_map[p->en] = p->tr;
        }
}

const std::string& Current() { return s_current; }

const char* T(const char* english) {
    if (!english || !*english) return english;
    std::lock_guard<std::mutex> lk(s_lock);
    if (s_map.empty()) return english;
    auto it = s_map.find(english);
    return it == s_map.end() ? english : it->second;
}

std::string F(const char* englishFormat, ...) {
    const char* fmt = T(englishFormat);
    va_list a, b;
    va_start(a, englishFormat);
    va_copy(b, a);
    int n = vsnprintf(nullptr, 0, fmt, a);
    va_end(a);
    std::string s;
    if (n > 0) { s.resize((size_t)n + 1); vsnprintf(&s[0], s.size(), fmt, b); s.resize((size_t)n); }
    va_end(b);
    return s;
}

void AddText(const std::string& utf8) {
    if (s_current == "english") return;
    std::lock_guard<std::mutex> lk(s_lock);
    size_t i = 0;
    if (utf8.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;      // (a byte-order mark)
    while (i < utf8.size()) {
        size_t e = utf8.find('\n', i);
        std::string line = utf8.substr(i, e == std::string::npos ? std::string::npos : e - i);
        i = e == std::string::npos ? utf8.size() : e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t k = line.find_first_not_of(" \t");
        if (k == std::string::npos || line[k] == '#') continue;
        size_t eq = line.find(" = ");
        if (eq == std::string::npos) continue;
        std::string en = line.substr(0, eq), tr = line.substr(eq + 3);
        for (std::string* s : { &en, &tr })                  // \n: a line break
            for (size_t p; (p = s->find("\\n")) != std::string::npos;) s->replace(p, 2, "\n");
        // a translation that does not keep the English text's placeholders is left out (it could
        // crash): the same % signs, in the same order
        auto marks = [](const std::string& s) { std::string m; for (size_t p = 0; p < s.size(); p++) if (s[p] == '%' && p + 1 < s.size()) { size_t q = p + 1; while (q < s.size() && strchr("-+ #0123456789.*hlLzjt", s[q])) q++; if (q < s.size()) m += s.substr(p, q - p + 1); p = q; } return m; };
        if (marks(en) != marks(tr)) continue;
        s_own.push_back(en); const std::string& k2 = s_own.back();
        s_own.push_back(tr);
        s_map[k2] = s_own.back().c_str();
    }
}

std::string SystemLanguage() {
#ifdef _WIN32
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
    case LANG_FRENCH: return "french";
    case LANG_GERMAN: return "german";
    default: return "english";
    }
#else
    // the first of LANGUAGE (a list), LC_ALL, LC_MESSAGES and LANG that is set
    for (const char* v : { "LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG" }) {
        const char* e = getenv(v);
        if (!e || !*e || !strcmp(e, "C") || !strcmp(e, "POSIX")) continue;
        if (!strncmp(e, "fr", 2)) return "french";
        if (!strncmp(e, "de", 2)) return "german";
        return "english";
    }
    return "english";
#endif
}

std::string ForGameFont(const std::string& utf8) {
    // the DOS character set's letters from 128 to 168, as Unicode
    static const unsigned short kCp437[41] = {
        0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC, 0xC4, 0xC5,
        0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9, 0xFF, 0xD6, 0xDC, 0xA2, 0xA3, 0xA5, 0x20A7, 0x192,
        0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF };
    std::string out;
    for (size_t i = 0; i < utf8.size();) {
        unsigned char c = (unsigned char)utf8[i];
        unsigned cp; int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) { cp = ((c & 0x1F) << 6) | (utf8[i + 1] & 0x3F); n = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) { cp = ((c & 0x0F) << 12) | ((utf8[i + 1] & 0x3F) << 6) | (utf8[i + 2] & 0x3F); n = 3; }
        else { cp = '?'; n = 1; }
        i += n;
        if (cp < 0x80) { out += (char)cp; continue; }
        int k = -1;
        for (int j = 0; j < 41; j++) if (kCp437[j] == cp) k = j;
        if (k >= 0) { out += (char)(128 + k); continue; }
        // not in the fonts: the letter without its accent
        const char* base = nullptr;
        switch (cp) {
        case 0xC0: case 0xC1: case 0xC2: case 0xC3: base = "A"; break;
        case 0xC8: case 0xCA: case 0xCB: base = "E"; break;
        case 0xCC: case 0xCD: case 0xCE: case 0xCF: base = "I"; break;
        case 0xD2: case 0xD3: case 0xD4: case 0xD5: base = "O"; break;
        case 0xD9: case 0xDA: case 0xDB: base = "U"; break;
        case 0xDD: case 0x178: base = "Y"; break;
        case 0xE3: base = "a"; break; case 0xF5: base = "o"; break; case 0xFD: base = "y"; break;
        case 0xDF: base = "ss"; break; case 0x1E9E: base = "SS"; break;
        case 0x152: base = "OE"; break; case 0x153: base = "oe"; break;
        case 0xAB: case 0xBB: case 0x201C: case 0x201D: case 0x201E: base = "\""; break;
        case 0x2018: case 0x2019: base = "'"; break;
        case 0x2013: case 0x2014: base = "-"; break;
        case 0x2026: base = "..."; break;
        case 0xA0: case 0x202F: base = " "; break;
        default: base = "?"; break;
        }
        out += base;
    }
    return out;
}

} // namespace lang
