// Player-facing text. Every string the player reads lives in assets/text/<language>.txt (UTF-8, one `key = text` per
// line, `\n` for a line break, `#` starts a comment line; a value in double quotes keeps its spaces). tr("key") gives
// the active language's text, falls back to English when the key is missing there (logged once), and to the key itself
// when English lacks it too. The files load through core/assets.h, like the UI atlas.
//
// Languages: "en" and "zh-Hans". Change it at run time with setLanguage(); textVersion() goes up so cached text
// (the guide card, the journal, the bench labels) can be rebuilt. Call it from the thread that runs Game::update.
#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

const char* tr(const char* key);
// tr(key) with {0}, {1}, ... replaced by args (a translation can reorder them; a bad index is left as it is).
std::string trf(const char* key, std::initializer_list<std::string> args);

bool setLanguage(const std::string& lang);   // false (and nothing changes) if the language's file can't be read
const std::string& language();
bool languageIsEnglish();
int textVersion();
// The language to use for a system language code ("zh", "zh-CN", "en", ...): zh gives zh-Hans, anything else English.
std::string languageForSystem(const char* code);

// UTF-8: the codepoint at p (advancing p; a broken sequence gives U+FFFD and moves one byte), and whether a codepoint
// is CJK (ideographs, CJK punctuation, kana, full-width forms): lines may break between CJK characters, and they get
// no letter spacing.
uint32_t utf8Next(const char*& p, const char* end);
bool isCjk(uint32_t cp);

// Width of text in columns for rough wrapping: a CJK character counts two, anything else one.
int textColumns(const std::string& s);

// For the text check (desktop --script textcheck): every key in en.txt in file order, and a lookup in one language
// with no fallback (nullptr if the key is missing there or the language can't be read).
const std::vector<std::string>& textKeys();
const char* trIn(const std::string& lang, const char* key);
