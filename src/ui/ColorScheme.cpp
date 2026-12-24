#include "ui/ColorScheme.h"
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/StyleSheetContainer.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace daw {

namespace {

int scheme_ = kSchemeHornet, revision_ = 0;
std::unordered_map<uint32_t, uint32_t> cache_; // rgb -> mapped rgb (UI thread)

struct Rgb { float r, g, b; };
struct Stop { float at; uint32_t hex; };
struct Palette {
    std::vector<Stop> greys;     // lightness -> color
    std::vector<uint32_t> accents;
    uint32_t dark, light;        // what dark / light accents blend toward
    uint32_t muted = 0;          // muted colors (title bars) as this color; 0: the nearest accent
    std::vector<std::pair<uint32_t, uint32_t>> exact = {}; // these colors as these (what lightness alone gets wrong)
    bool lightBg = false;        // a light scheme: light accents (readouts, waveforms) darkened to stay readable
    bool mono = false;           // greys only: accents by their strength (bright: black; dark tints: light grey)
};

Rgb fromHex(uint32_t h) { return {float((h >> 16) & 255) / 255.f, float((h >> 8) & 255) / 255.f, float(h & 255) / 255.f}; }
Rgb mix(Rgb a, Rgb b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

void toHsl(Rgb c, float& h, float& s, float& l)
{
    const float mx = std::max({c.r, c.g, c.b}), mn = std::min({c.r, c.g, c.b});
    l = (mx + mn) / 2;
    const float d = mx - mn;
    if (d < 1e-6f) { h = s = 0; return; }
    s = l > .5f ? d / (2 - mx - mn) : d / (mx + mn);
    if (mx == c.r) h = std::fmod((c.g - c.b) / d + 6, 6.f);
    else if (mx == c.g) h = (c.b - c.r) / d + 2;
    else h = (c.r - c.g) / d + 4;
    h *= 60;
}

float hueDist(float a, float b)
{
    const float d = std::fabs(a - b);
    return std::min(d, 360 - d);
}

Rgb ramp(const std::vector<Stop>& stops, float l)
{
    if (l <= stops.front().at) return fromHex(stops.front().hex);
    for (size_t i = 1; i < stops.size(); ++i)
        if (l <= stops[i].at) {
            const float t = (l - stops[i - 1].at) / std::max(1e-6f, stops[i].at - stops[i - 1].at);
            return mix(fromHex(stops[i - 1].hex), fromHex(stops[i].hex), t);
        }
    return fromHex(stops.back().hex);
}

const Palette& palette(int s)
{
    static const Palette hc = {
        {{0, 0x000000}, {.22f, 0x000000}, {.34f, 0x141414}, {.45f, 0x404040}, {.55f, 0xa8a8a8}, {.70f, 0xf0f0f0}, {1, 0xffffff}},
        {0x00ff00, 0xffff00, 0xff9900, 0xff3030, 0xff00ff, 0x00ffff, 0x4d8dff},
        0x000000, 0xffffff};
    static const Palette monokai = {
        {{0, 0x1a1a16}, {.08f, 0x1e1f1c}, {.15f, 0x272822}, {.30f, 0x3e3d32}, {.45f, 0x49483e}, {.60f, 0x75715e}, {.80f, 0xcfcfc2}, {1, 0xf8f8f2}},
        {0xa6e22e, 0xe6db74, 0xfd971f, 0xf92672, 0x66d9ef, 0xae81ff},
        0x1e1f1c, 0xf8f8f2};
    static const Palette dracula = {
        {{0, 0x15161e}, {.08f, 0x191a21}, {.15f, 0x21222c}, {.25f, 0x282a36}, {.35f, 0x343746}, {.45f, 0x44475a}, {.60f, 0x6272a4}, {.80f, 0xbfc3d9}, {1, 0xf8f8f2}},
        {0x50fa7b, 0xf1fa8c, 0xffb86c, 0xff5555, 0xff79c6, 0x8be9fd, 0xbd93f9},
        0x191a21, 0xf8f8f2};
    static const Palette m2000 = { // navy grid and panels, brighter blue bars, silver bezels
        {{0, 0x02061a}, {.08f, 0x050c30}, {.15f, 0x0a1650}, {.25f, 0x0f2170}, {.35f, 0x1a2f8c}, {.45f, 0x4a5a90}, {.60f, 0x9aa0b4}, {.80f, 0xd0d4dc}, {1, 0xffffff}},
        {0x20b080, 0x3cd070, 0xa0f040, 0xf09020, 0xe03030, 0x40c0f0, 0x3060ff},
        0x050c30, 0xffffff};
    static const Palette cactus = { // Deep Teal 0a1f1a, Dark Green 113919, Green 32a548, Soft Green 8ed6b6, Soft Teal cfede1
        {{0, 0x06140f}, {.08f, 0x0a1f1a}, {.15f, 0x0e2b1b}, {.25f, 0x113919}, {.35f, 0x1c5a28}, {.45f, 0x2a7a3a}, {.60f, 0x5fb88a}, {.80f, 0x8ed6b6}, {.92f, 0xcfede1}, {1, 0xf0faf5}},
        {0x32a548, 0x8ed6b6, 0x3fc1a0, 0xc8e65a, 0xe8a040, 0xe05a4a},
        0x0a1f1a, 0xcfede1};
    static const Palette nightwatch = { // a dark maroon editor: red bars, pink-white text, warm syntax accents
        {{0, 0x160000}, {.08f, 0x220000}, {.15f, 0x2e0000}, {.25f, 0x3c0404}, {.35f, 0x560a0a}, {.45f, 0x8c1a1a}, {.60f, 0xb84a4a}, {.80f, 0xe8c4c4}, {1, 0xfff2f2}},
        {0x6fd36f, 0xf0c040, 0xff8a3a, 0xff4a4a, 0xff6a9a, 0x4aa8ff, 0x50d0e0},
        0x220000, 0xfff2f2, 0xa81c1c};
    static const Palette buzz = { // a hive at sunset: stripe brown-black, honey and amber, wax cream
        {{0, 0x120a03}, {.08f, 0x1c1006}, {.15f, 0x281708}, {.25f, 0x3a220b}, {.35f, 0x5a3410}, {.45f, 0x8a5016}, {.60f, 0xc8782a}, {.80f, 0xf0cc8c}, {1, 0xfff6e2}},
        {0xf2b632, 0xffd24d, 0xe8782a, 0xd8481e, 0xa8c04a, 0x7aa8c8},
        0x1c1006, 0xfff6e2, 0xa8601a};
    static const Palette grayAlien = { // light: the darks (backgrounds, screens) to Ableton greys, the lights (text) to black
        {{0, 0xcfcfcf}, {.05f, 0xc6c6c6}, {.10f, 0xb4b4b4}, {.18f, 0xbdbdbd}, {.28f, 0xc8c8c8}, {.40f, 0xd3d3d3}, {.55f, 0xe2e2e2},
         {.56f, 0x6c6c6c}, {.65f, 0x484848}, {.80f, 0x242424}, {1, 0x000000}},
        {0xff9f1a, 0xf2c200, 0x5cb82e, 0x18a8a0, 0x3a78d6, 0xe0402c, 0xc8449c},
        0xc8c8c8, 0x1a1a1a, 0x8fa4b8,
        {{0x121517, 0xdadada},  // screens: light fields
         {0x111416, 0xa8a8a8},  // the workspace behind the windows: a darker grey
         {0x000000, 0x6a6a6a}, {0x1a2024, 0x7c7c7c}, // borders: mid greys
         {0xe2e6e4, 0xf4f4f4}, {0xd6dcde, 0xe8e8e8}, {0xfafcfa, 0xffffff}, // white keys stay white
         {0x181c1e, 0x2c2c2c}, {0x141618, 0x2c2c2c}, {0x3c464c, 0x505050}, // black keys stay black
         {0xb7dea7, 0x3a6a26}, {0x5cff3c, 0x2a8a14}, {0x8fd0ff, 0x2a6aaa}}, // readouts, waveforms: dark enough
        true};
    static const Palette hornet = { // black / charcoal (the poster's panels), signal yellow, warm white
        {{0, 0x0a0a0a}, {.08f, 0x111111}, {.15f, 0x181818}, {.25f, 0x202020}, {.35f, 0x2b2b2b}, {.45f, 0x3d3d3b}, {.60f, 0x86847a}, {.80f, 0xe2ddc8}, {1, 0xfffbea}},
        {0xf6d32e, 0xffe14a, 0xf2a71b, 0xe8562a, 0xd9c23a},
        0x111111, 0xfff6d0, 0x9a7f0c,
        {{0x121517, 0x0c0c0c},  // screens: black
         {0x111416, 0x161616},  // the workspace behind the windows
         {0xb7dea7, 0xf6d32e}, {0x5cff3c, 0xffe14a}, {0x8fd0ff, 0xf6d32e}}}; // readouts, LEDs, waveforms: yellow
    static const Palette hcLight = { // white fields, black ink; the darks fold to white, the lights to black
        {{0, 0xffffff}, {.10f, 0xf4f4f4}, {.20f, 0xe8e8e8}, {.30f, 0xdcdcdc}, {.42f, 0xc8c8c8}, {.52f, 0xb0b0b0},
         {.53f, 0x303030}, {.65f, 0x101010}, {1, 0x000000}},
        {0x000000},
        0xffffff, 0x000000, 0,
        {{0x121517, 0xffffff},  // screens: white
         {0x111416, 0xbcbcbc},  // the workspace behind the windows: grey, the windows stand out
         {0x000000, 0x000000}, {0x1a2024, 0x000000}, // borders: black
         {0xe2e6e4, 0xffffff}, {0xd6dcde, 0xf0f0f0}, {0xfafcfa, 0xffffff}, // white keys stay white
         {0x181c1e, 0x000000}, {0x141618, 0x000000}, {0x3c464c, 0x303030}, // black keys stay black
         {0x8fb784, 0x000000}, {0x9fc794, 0x000000}, {0x6f9a63, 0x000000}, // lit buttons, sliders: solid black
         {0x82959a, 0xa0a0a0}, {0x7c8e93, 0x8a8a8a}}, // button hover, scrollbar thumb: even greys
        true, true};
    static const Palette fruity = { // a classic DAW look: blue-slate panels, light grey text, lime LEDs, orange highlights
        {{0, 0x1e262b}, {.08f, 0x263036}, {.15f, 0x2f3a41}, {.25f, 0x39454c}, {.35f, 0x445159}, {.45f, 0x56646d}, {.60f, 0x8896a0}, {.80f, 0xc8d0d4}, {1, 0xf2f5f6}},
        {0x9bd94c, 0xb8e05a, 0xf0a032, 0xe0623c, 0xd04848, 0x5ac6d4, 0x5a96e0, 0xb07ae0},
        0x263036, 0xf2f5f6, 0x5d6c75,
        {{0x121517, 0x2a343a},  // screens: dark slate
         {0x111416, 0x46535b},  // the workspace behind the windows: mid slate
         {0xb7dea7, 0xd0dee4}, {0x5cff3c, 0x9be04c}, {0x8fd0ff, 0xa8dc68}}}; // readouts light grey, LEDs and waveforms lime
    return s == kSchemeFruity ? fruity : s == kSchemeHighContrastLight ? hcLight : s == kSchemeHornet ? hornet : s == kSchemeHighContrast ? hc : s == kSchemeMonokai ? monokai : s == kSchemeDracula ? dracula : s == kSchemeM2000 ? m2000 : s == kSchemeCactus ? cactus : s == kSchemeNightwatch ? nightwatch : s == kSchemeGrayAlien ? grayAlien : buzz;
}

Rgb mapAccent(Rgb c, const Palette& p, float h, float sat, float l);

Rgb mapRgb(Rgb c, int s)
{
    if (s == kSchemeSkale) return c; // the stylesheet's own colors
    float h, sat, l;
    toHsl(c, h, sat, l);
    const Palette& p = palette(s);
    if (!p.exact.empty()) {
        auto to8 = [](float v) { return uint32_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
        const uint32_t key = (to8(c.r) << 16) | (to8(c.g) << 8) | to8(c.b);
        for (const auto& [from, to] : p.exact)
            if (from == key) return fromHex(to);
    }
    if (sat < .22f || l < .03f || l > .97f) return ramp(p.greys, l);
    if (p.mono) { // an accent as a grey: muted ones (title bars) light, dark tints (selections) mid, bright ones black
        if (sat < .45f) return fromHex(0xd4d4d4);
        if (l < .22f) return fromHex(0xc4c4c4);
        if (l < .38f) return fromHex(0x808080);
        return fromHex(0x000000);
    }
    Rgb a = mapAccent(c, p, h, sat, l);
    if (p.lightBg) { // on light greys: a light accent darkened (text, lines, readouts)
        float ah, as, al;
        toHsl(a, ah, as, al);
        if (al > .5f) a = mix(a, Rgb{0, 0, 0}, std::min(.55f, (al - .5f) * 1.4f));
    }
    return a;
}

Rgb mapAccent(Rgb c, const Palette& p, float h, float sat, float l)
{
    (void)c;
    // an accent: the palette's nearest hue, as dark / light as the original
    uint32_t best = p.accents.front();
    float bd = 1e9f;
    for (uint32_t a : p.accents) {
        float ah, as, al;
        toHsl(fromHex(a), ah, as, al);
        const float d = hueDist(h, ah);
        if (d < bd) { bd = d; best = a; }
    }
    const Rgb acc = fromHex(best);
    if (sat < .45f && p.muted) return mix(fromHex(p.dark), fromHex(p.muted), std::clamp(l * 1.6f, .3f, 1.f));
    if (sat < .45f) return mix(fromHex(p.dark), acc, std::clamp(l * 1.1f, .2f, .65f)); // a muted color (title bars): a darker accent, text stays readable
    if (l < .35f) return mix(fromHex(p.dark), acc, std::max(.15f, l / .35f));
    if (l > .72f) return mix(acc, fromHex(p.light), std::min(.6f, (l - .72f) / .28f));
    return acc;
}

} // namespace

const std::vector<const char*>& ColorSchemeNames()
{
    static const std::vector<const char*> n = {"Hornet", "High contrast", "Monokai", "Dracula", "M2000", "Cactus", "Nightwatch", "Buzz", "Gray Alien", "High contrast light", "Fruity", "Skale"};
    return n;
}

int ColorScheme() { return scheme_; }
int ColorSchemeRevision() { return revision_; }

void SetColorScheme(int scheme)
{
    scheme = std::clamp(scheme, 0, kSchemeCount - 1);
    if (scheme == scheme_) return;
    scheme_ = scheme;
    cache_.clear();
    ++revision_;
}

void MapColor(int& r, int& g, int& b)
{
    const uint32_t key = (uint32_t(r & 255) << 16) | (uint32_t(g & 255) << 8) | uint32_t(b & 255);
    auto it = cache_.find(key);
    if (it == cache_.end()) {
        const Rgb m = mapRgb({float(r) / 255.f, float(g) / 255.f, float(b) / 255.f}, scheme_);
        auto to8 = [](float v) { return uint32_t(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
        it = cache_.emplace(key, (to8(m.r) << 16) | (to8(m.g) << 8) | to8(m.b)).first;
    }
    r = int((it->second >> 16) & 255);
    g = int((it->second >> 8) & 255);
    b = int(it->second & 255);
}

bool ApplyColorScheme(Rml::ElementDocument* doc, const std::string& root)
{
    if (!doc) return false;
    std::ifstream in(root + "/assets/ui/citrux.rcss");
    if (!in) return false;
    std::stringstream ss;
    ss << in.rdbuf();
    std::string src = ss.str(), out;
    out.reserve(src.size());
    // every #rrggbb / #rrggbbaa through the scheme (alpha as it was)
    for (size_t i = 0; i < src.size();) {
        if (src[i] == '#') {
            size_t j = i + 1;
            while (j < src.size() && std::isxdigit(static_cast<unsigned char>(src[j]))) ++j;
            const size_t n = j - i - 1;
            if (n == 6 || n == 8) {
                int r = std::stoi(src.substr(i + 1, 2), nullptr, 16), g = std::stoi(src.substr(i + 3, 2), nullptr, 16),
                    b = std::stoi(src.substr(i + 5, 2), nullptr, 16);
                MapColor(r, g, b);
                char hex[10];
                std::snprintf(hex, sizeof hex, "#%02x%02x%02x", r, g, b);
                out += hex;
                if (n == 8) out += src.substr(i + 7, 2);
                i = j;
                continue;
            }
        }
        out += src[i++];
    }
    auto sheet = Rml::Factory::InstanceStyleSheetString(out);
    if (!sheet) return false;
    doc->SetStyleSheetContainer(sheet);
    return true;
}

} // namespace daw
