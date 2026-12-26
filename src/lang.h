#pragma once
// Translations of Sherman's own text: its menus (the ADVANCED page and the F9 menu) and the setup.
// The translations are lang/<language>.txt (UTF-8, "English text = translation"), built in by
// tools/lang_build.py. The English text is the key: a text with no translation shows in English.
#include <string>

namespace lang {

// the language to show: "english", "french", "german" (any case); any other is English
void Set(const std::string& language);
const std::string& Current();

// the translation of an English text, or the text itself (in UTF-8)
const char* T(const char* english);
// T(format), then filled in as printf does (the build checks a translation keeps the placeholders)
std::string F(const char* englishFormat, ...);

// a player's own corrections, the contents of a lang\<language>.txt (same form): over the built-in
void AddText(const std::string& utf8);

// the computer's language ("french", "german" or "english"): the setup shows its text in it
std::string SystemLanguage();

// UTF-8 text in the game's bitmap fonts' characters: their 137 are the DOS character set's (code
// page 437) from 32 to 168, so a letter they lack is shown without its accent (French capitals
// À È Ê Ô ...)
std::string ForGameFont(const std::string& utf8);

} // namespace lang

// shorthands: TR("text") (a text to translate), TRF("format", ...) (and fill in)
#define TR(s) lang::T(s)
#define TRF(...) lang::F(__VA_ARGS__)
