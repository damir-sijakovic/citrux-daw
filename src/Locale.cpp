#include "Locale.h"
#include "AppState.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace daw {

namespace {
namespace fs = std::filesystem;

std::unordered_map<std::string, std::string> gTable;
std::string gCode = "en";

std::vector<fs::path> localeDirs() { return {fs::path(UserFilesDir()) / "locale", fs::path(State().root) / "resources" / "locale"}; }

// a flat JSON object of strings -> the map (other values are skipped); false: not JSON
bool readJson(const std::string& text, std::unordered_map<std::string, std::string>& out)
{
    size_t i = 0;
    auto ws = [&] { while (i < text.size() && std::isspace((unsigned char)text[i])) ++i; };
    auto str = [&](std::string& s) -> bool {
        if (i >= text.size() || text[i] != '"') return false;
        ++i;
        s.clear();
        while (i < text.size() && text[i] != '"') {
            char c = text[i++];
            if (c != '\\') { s += c; continue; }
            if (i >= text.size()) return false;
            const char e = text[i++];
            switch (e) {
            case 'n': s += '\n'; break;
            case 't': s += '\t'; break;
            case 'r': s += '\r'; break;
            case 'b': s += '\b'; break;
            case 'f': s += '\f'; break;
            case 'u': { // \uXXXX (and a surrogate pair) -> UTF-8
                auto hex4 = [&](unsigned& v) {
                    if (i + 4 > text.size()) return false;
                    v = unsigned(std::stoul(text.substr(i, 4), nullptr, 16));
                    i += 4;
                    return true;
                };
                unsigned cp = 0;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= text.size() && text[i] == '\\' && text[i + 1] == 'u') {
                    i += 2;
                    unsigned lo = 0;
                    if (!hex4(lo)) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                if (cp < 0x80) s += char(cp);
                else if (cp < 0x800) { s += char(0xC0 | (cp >> 6)); s += char(0x80 | (cp & 63)); }
                else if (cp < 0x10000) { s += char(0xE0 | (cp >> 12)); s += char(0x80 | ((cp >> 6) & 63)); s += char(0x80 | (cp & 63)); }
                else { s += char(0xF0 | (cp >> 18)); s += char(0x80 | ((cp >> 12) & 63)); s += char(0x80 | ((cp >> 6) & 63)); s += char(0x80 | (cp & 63)); }
                break;
            }
            default: s += e; // " \ /
            }
        }
        if (i >= text.size()) return false;
        ++i;
        return true;
    };
    ws();
    if (i >= text.size() || text[i] != '{') return false;
    ++i;
    while (true) {
        ws();
        if (i < text.size() && text[i] == '}') return true;
        std::string k, v;
        if (!str(k)) return false;
        ws();
        if (i >= text.size() || text[i] != ':') return false;
        ++i;
        ws();
        if (i < text.size() && text[i] == '"') {
            if (!str(v)) return false;
            if (!v.empty()) out[k] = v;
        } else { // not a string: skip to the next , or }
            int depth = 0;
            while (i < text.size() && !(depth == 0 && (text[i] == ',' || text[i] == '}'))) {
                if (text[i] == '{' || text[i] == '[') ++depth;
                if (text[i] == '}' || text[i] == ']') --depth;
                ++i;
            }
        }
        ws();
        if (i < text.size() && text[i] == ',') { ++i; continue; }
        if (i < text.size() && text[i] == '}') return true;
        return false;
    }
}

std::string trim(const std::string& s, size_t& a, size_t& b)
{
    a = 0;
    b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}
} // namespace

bool LoadLocale(const std::string& code)
{
    gTable.clear();
    gCode = code.empty() ? "en" : code;
    if (gCode == "en") return true;
    bool found = false;
    auto dirs = localeDirs();
    std::reverse(dirs.begin(), dirs.end()); // the shipped file first, the user's on top
    for (const fs::path& d : dirs) {
        std::ifstream in(d / (gCode + ".json"));
        if (!in) continue;
        std::stringstream ss;
        ss << in.rdbuf();
        std::unordered_map<std::string, std::string> t;
        if (!readJson(ss.str(), t)) { std::fprintf(stderr, "locale: %s is not valid JSON (a flat object of strings)\n", (d / (gCode + ".json")).c_str()); continue; }
        for (auto& [k, v] : t) gTable[k] = v;
        found = true;
    }
    if (!found) gCode = "en";
    return found;
}

const std::string& LocaleCode() { return gCode; }

const std::string* LocaleFind(const std::string& english)
{
    if (gTable.empty()) return nullptr;
    auto it = gTable.find(english);
    return it == gTable.end() ? nullptr : &it->second;
}

std::string NoTr(const std::string& text) { return kNoTrMark + text; }

std::string Tr(const std::string& english)
{
    // markup (RmlUi hands over a whole SetInnerRML first, then each of its texts): the texts, later
    if (english.find('<') != std::string::npos) return english;
    if (english.find(kNoTrMark) != std::string::npos) { // marked: as it is, without the marks
        std::string out = english;
        for (size_t p; (p = out.find(kNoTrMark)) != std::string::npos;) out.erase(p, 3);
        return out;
    }
    if (gTable.empty()) return english;
    size_t a, b;
    const std::string key = trim(english, a, b);
    const std::string* t = LocaleFind(key);
    return t ? english.substr(0, a) + *t + english.substr(b) : english;
}

std::string TrF(const std::string& english, std::initializer_list<std::pair<const char*, std::string>> values)
{
    std::string out = Tr(english);
    for (const auto& [key, value] : values) {
        const std::string ph = std::string("{") + key + "}";
        for (size_t p = 0; (p = out.find(ph, p)) != std::string::npos; p += value.size()) out.replace(p, ph.size(), value);
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> LocaleLanguages()
{
    std::vector<std::pair<std::string, std::string>> out = {{"en", "English"}};
    std::error_code ec;
    for (const fs::path& d : localeDirs())
        for (const auto& e : fs::directory_iterator(d, ec)) {
            if (e.path().extension() != ".json") continue;
            const std::string code = e.path().stem().string();
            if (code == "en" || std::any_of(out.begin(), out.end(), [&](const auto& x) { return x.first == code; })) continue;
            std::ifstream in(e.path());
            std::stringstream ss;
            ss << in.rdbuf();
            std::unordered_map<std::string, std::string> t;
            readJson(ss.str(), t);
            out.push_back({code, t.count("_language") ? t["_language"] : code});
        }
    return out;
}

} // namespace daw
