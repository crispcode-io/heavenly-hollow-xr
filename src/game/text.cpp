#include "game/text.h"
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include "core/assets.h"
#include "core/log.h"

namespace {

struct Table {
    bool ok = false;
    std::unordered_map<std::string, std::string> text;
    std::vector<std::string> order;
};

// Tables are loaded once and never freed or changed, so the pointers tr() hands out stay valid across language switches.
std::map<std::string, Table> gTables;
std::string gLang = "en";
const Table* gActive = nullptr;
const Table* gEnglish = nullptr;
int gVersion = 0;
std::mutex gMissingLock;
std::set<std::string> gMissing;

std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t"), e = s.find_last_not_of(" \t");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
}

void parse(const std::string& src, Table& t) {
    size_t pos = 0;
    if (src.size() >= 3 && uint8_t(src[0]) == 0xEF && uint8_t(src[1]) == 0xBB && uint8_t(src[2]) == 0xBF) pos = 3;   // BOM
    int lineNo = 0;
    while (pos <= src.size()) {
        size_t nl = src.find('\n', pos);
        if (nl == std::string::npos) nl = src.size();
        std::string line = src.substr(pos, nl - pos);
        pos = nl + 1;
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string l = trim(line);
        if (l.empty() || l[0] == '#') continue;
        size_t eq = l.find('=');
        if (eq == std::string::npos) { LOGW("Text: line %d has no '=': %s", lineNo, l.c_str()); continue; }
        std::string key = trim(l.substr(0, eq)), raw = trim(l.substr(eq + 1));
        if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') raw = raw.substr(1, raw.size() - 2);
        std::string v;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size()) {
                char c = raw[++i];
                v += c == 'n' ? '\n' : c;   // \n a line break, \\ a backslash, \" a quote
            } else {
                v += raw[i];
            }
        }
        if (!t.text.count(key)) t.order.push_back(key);
        else LOGW("Text: key %s appears twice (line %d); the last one wins", key.c_str(), lineNo);
        t.text[key] = v;
    }
}

const Table* load(const std::string& lang) {
    auto it = gTables.find(lang);
    if (it != gTables.end()) return it->second.ok ? &it->second : nullptr;
    Table& t = gTables[lang];
    std::vector<uint8_t> bytes;
    std::string path = "text/" + lang + ".txt";
    if (!loadAsset(path.c_str(), bytes)) { LOGW("Text: %s not found", path.c_str()); return nullptr; }
    parse(std::string(bytes.begin(), bytes.end()), t);
    t.ok = true;
    LOGI("Text: %s, %zu strings", path.c_str(), t.text.size());
    return &t;
}

void ensure() {
    if (gEnglish) return;
    gEnglish = load("en");
    if (!gActive) gActive = gEnglish;
}

}  // namespace

const char* tr(const char* key) {
    ensure();
    if (gActive) {
        auto it = gActive->text.find(key);
        if (it != gActive->text.end()) return it->second.c_str();
    }
    {
        std::lock_guard<std::mutex> lk(gMissingLock);
        if (gMissing.insert(gLang + ":" + key).second) LOGW("Text: no \"%s\" in %s%s", key, gLang.c_str(), gLang == "en" ? "" : " (using English)");
    }
    if (gEnglish && gEnglish != gActive) {
        auto it = gEnglish->text.find(key);
        if (it != gEnglish->text.end()) return it->second.c_str();
    }
    return key;
}

std::string trf(const char* key, std::initializer_list<std::string> args) {
    const char* f = tr(key);
    std::string out;
    for (const char* p = f; *p; ++p) {
        if (p[0] == '{' && p[1] >= '0' && p[1] <= '9' && p[2] == '}' && size_t(p[1] - '0') < args.size()) {
            out += *(args.begin() + (p[1] - '0'));
            p += 2;
        } else {
            out += *p;
        }
    }
    return out;
}

bool setLanguage(const std::string& lang) {
    ensure();
    const Table* t = load(lang);
    if (!t) { LOGW("Text: language %s unavailable, staying on %s", lang.c_str(), gLang.c_str()); return false; }
    if (t != gActive || lang != gLang) {
        gActive = t;
        gLang = lang;
        ++gVersion;
        LOGI("Text: language %s", lang.c_str());
    }
    return true;
}

const std::string& language() { return gLang; }
bool languageIsEnglish() { return gLang == "en"; }
int textVersion() { return gVersion; }

std::string languageForSystem(const char* code) {
    if (code && (code[0] == 'z' || code[0] == 'Z') && (code[1] == 'h' || code[1] == 'H')) return "zh-Hans";
    return "en";
}

uint32_t utf8Next(const char*& p, const char* end) {
    const uint8_t c = uint8_t(*p);
    int n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
    if (n < 0 || p + n >= end + (n ? 0 : 1)) { ++p; return n == 0 ? c : 0xFFFD; }
    uint32_t cp = n == 0 ? c : n == 1 ? (c & 0x1F) : n == 2 ? (c & 0x0F) : (c & 0x07);
    for (int k = 1; k <= n; ++k) {
        const uint8_t d = uint8_t(p[k]);
        if ((d & 0xC0) != 0x80) { ++p; return 0xFFFD; }
        cp = (cp << 6) | (d & 0x3F);
    }
    p += n + 1;
    return cp;
}

bool isCjk(uint32_t c) {
    return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) ||
           (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3FFFF);
}

int textColumns(const std::string& s) {
    int n = 0;
    const char* p = s.c_str();
    const char* e = p + s.size();
    while (p < e) n += isCjk(utf8Next(p, e)) ? 2 : 1;
    return n;
}

const std::vector<std::string>& textKeys() {
    ensure();
    static const std::vector<std::string> none;
    return gEnglish ? gEnglish->order : none;
}

const char* trIn(const std::string& lang, const char* key) {
    ensure();
    const Table* t = load(lang);
    if (!t) return nullptr;
    auto it = t->text.find(key);
    return it == t->text.end() ? nullptr : it->second.c_str();
}
