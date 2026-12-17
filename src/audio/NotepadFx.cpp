#include "audio/NotepadFx.h"
#include <cstdio>
#include <cstdlib>

namespace daw {

std::string NotepadFx::Status() const
{
    const std::string t = Text();
    if (t.empty()) return "empty";
    int lines = 1;
    for (char c : t) lines += c == '\n';
    return std::to_string(lines) + (lines == 1 ? " line" : " lines");
}

std::string NotepadFx::Data() const
{
    const std::string t = Text();
    std::string o;
    for (unsigned char c : t) {
        if (c == '%' || c == ':' || c == ';' || c == ',' || c == '\n' || c == '\r' || c == '=' || c < 32) {
            char b[4];
            std::snprintf(b, sizeof b, "%%%02X", c);
            o += b;
        } else o += char(c);
    }
    return o;
}

void NotepadFx::SetData(const std::string& s)
{
    std::string t;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const std::string hex = s.substr(i + 1, 2);
            char* end = nullptr;
            const long v = std::strtol(hex.c_str(), &end, 16);
            if (end && *end == 0) { t += char(v); i += 2; continue; }
        }
        t += s[i];
    }
    SetText(t);
}

std::unique_ptr<Effect> MakeNotepadFx() { return std::make_unique<NotepadFx>(); }

} // namespace daw
