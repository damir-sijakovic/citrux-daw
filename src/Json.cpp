#include "Json.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace daw {

const Json* Json::get(const std::string& key) const
{
    if (type != Object) return nullptr;
    for (const auto& m : members)
        if (m.first == key) return &m.second;
    return nullptr;
}

namespace {

struct Parser {
    const std::string& t;
    size_t i = 0;
    std::string err;
    int depth = 0;

    void ws()
    {
        while (i < t.size() && std::isspace(static_cast<unsigned char>(t[i]))) ++i;
    }
    bool fail(const char* what)
    {
        if (err.empty()) err = std::string(what) + " at offset " + std::to_string(i);
        return false;
    }
    void utf8(unsigned cp, std::string& o)
    {
        if (cp < 0x80) o += char(cp);
        else if (cp < 0x800) { o += char(0xC0 | (cp >> 6)); o += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += char(0xE0 | (cp >> 12)); o += char(0x80 | ((cp >> 6) & 0x3F)); o += char(0x80 | (cp & 0x3F)); }
        else { o += char(0xF0 | (cp >> 18)); o += char(0x80 | ((cp >> 12) & 0x3F)); o += char(0x80 | ((cp >> 6) & 0x3F)); o += char(0x80 | (cp & 0x3F)); }
    }
    bool hex4(unsigned& v)
    {
        if (i + 4 > t.size()) return fail("short \\u escape");
        v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = t[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= unsigned(c - '0');
            else if (c >= 'a' && c <= 'f') v |= unsigned(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= unsigned(c - 'A' + 10);
            else return fail("bad \\u escape");
        }
        return true;
    }
    bool str(std::string& o)
    {
        ++i; // "
        while (i < t.size() && t[i] != '"') {
            char c = t[i++];
            if (c != '\\') { o += c; continue; }
            if (i >= t.size()) break;
            c = t[i++];
            switch (c) {
            case 'n': o += '\n'; break;
            case 't': o += '\t'; break;
            case 'r': o += '\r'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'u': {
                unsigned v = 0;
                if (!hex4(v)) return false;
                if (v >= 0xD800 && v < 0xDC00 && i + 6 <= t.size() && t[i] == '\\' && t[i + 1] == 'u') { // a surrogate pair
                    i += 2;
                    unsigned lo = 0;
                    if (!hex4(lo)) return false;
                    v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                }
                utf8(v, o);
                break;
            }
            default: o += c; // \" \\ \/
            }
        }
        if (i >= t.size()) return fail("unterminated string");
        ++i;
        return true;
    }
    bool value(Json& v)
    {
        if (++depth > 200) return fail("nested too deep");
        ws();
        if (i >= t.size()) return fail("unexpected end");
        const char c = t[i];
        bool ok = true;
        if (c == '{') {
            v.type = Json::Object;
            ++i;
            ws();
            if (i < t.size() && t[i] == '}') ++i;
            else
                for (;;) {
                    ws();
                    if (i >= t.size() || t[i] != '"') { ok = fail("expected a key"); break; }
                    std::string key;
                    if (!str(key)) { ok = false; break; }
                    ws();
                    if (i >= t.size() || t[i] != ':') { ok = fail("expected ':'"); break; }
                    ++i;
                    v.members.emplace_back(std::move(key), Json{});
                    if (!value(v.members.back().second)) { ok = false; break; }
                    ws();
                    if (i < t.size() && t[i] == ',') { ++i; continue; }
                    if (i < t.size() && t[i] == '}') { ++i; break; }
                    ok = fail("expected ',' or '}'");
                    break;
                }
        } else if (c == '[') {
            v.type = Json::Array;
            ++i;
            ws();
            if (i < t.size() && t[i] == ']') ++i;
            else
                for (;;) {
                    v.items.emplace_back();
                    if (!value(v.items.back())) { ok = false; break; }
                    ws();
                    if (i < t.size() && t[i] == ',') { ++i; continue; }
                    if (i < t.size() && t[i] == ']') { ++i; break; }
                    ok = fail("expected ',' or ']'");
                    break;
                }
        } else if (c == '"') {
            v.type = Json::String;
            ok = str(v.s);
        } else if (t.compare(i, 4, "true") == 0) { v.type = Json::Bool; v.b = true; i += 4; }
        else if (t.compare(i, 5, "false") == 0) { v.type = Json::Bool; v.b = false; i += 5; }
        else if (t.compare(i, 4, "null") == 0) { v.type = Json::Null; i += 4; }
        else if (c == '-' || (c >= '0' && c <= '9')) {
            char* end = nullptr;
            v.type = Json::Number;
            v.n = std::strtod(t.c_str() + i, &end);
            if (end == t.c_str() + i) ok = fail("bad number");
            else i = size_t(end - t.c_str());
        } else ok = fail("unexpected character");
        --depth;
        return ok;
    }
};

void dump(const Json& v, std::string& o)
{
    switch (v.type) {
    case Json::Null: o += "null"; break;
    case Json::Bool: o += v.b ? "true" : "false"; break;
    case Json::Number: {
        char b[32];
        std::snprintf(b, sizeof b, "%.9g", v.n);
        o += b;
        break;
    }
    case Json::String:
        o += '"';
        for (char c : v.s) {
            if (c == '"' || c == '\\') { o += '\\'; o += c; }
            else if (c == '\n') o += "\\n";
            else if (c == '\r') o += "\\r";
            else if (c == '\t') o += "\\t";
            else if (static_cast<unsigned char>(c) < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
            else o += c;
        }
        o += '"';
        break;
    case Json::Array:
        o += '[';
        for (size_t k = 0; k < v.items.size(); ++k) { if (k) o += ','; dump(v.items[k], o); }
        o += ']';
        break;
    case Json::Object:
        o += '{';
        for (size_t k = 0; k < v.members.size(); ++k) {
            if (k) o += ',';
            Json key;
            key.type = Json::String;
            key.s = v.members[k].first;
            dump(key, o);
            o += ':';
            dump(v.members[k].second, o);
        }
        o += '}';
        break;
    }
}

} // namespace

bool Json::Parse(const std::string& text, Json& out, std::string& error)
{
    Parser p{text};
    out = Json{};
    if (!p.value(out)) { error = p.err; return false; }
    p.ws();
    if (p.i != text.size()) { error = "trailing text at offset " + std::to_string(p.i); return false; }
    return true;
}

std::string Json::Dump() const
{
    std::string o;
    dump(*this, o);
    return o;
}

} // namespace daw
