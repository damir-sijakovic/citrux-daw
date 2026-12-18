#include "ui/SpectralCanvas.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include "stb_image.h" // (the implementation is in nanovg)
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace daw {
using namespace theme;

namespace {

constexpr int W = SpectralParams::kW, H = SpectralParams::kH;
constexpr size_t kUndo = 40;

std::map<int, std::vector<std::vector<uint8_t>>>& undoStack() { static std::map<int, std::vector<std::vector<uint8_t>>> m; return m; }
std::map<int, std::vector<std::vector<uint8_t>>>& redoStack() { static std::map<int, std::vector<std::vector<uint8_t>>> m; return m; }
SpectralCanvas* g_hovered = nullptr;

// the brush's falloff: d = distance / radius (0 centre .. 1 edge)
float falloff(float d, int softness)
{
    if (d >= 1) return 0;
    if (softness == 0) return 1;
    if (softness == 1) { const float t = 1 - d * d; return t * t; }
    return std::exp(-5.f * d * d) * (1 - d);
}

// brightness -> colour: black, deep blue, sky blue, white
void colour(uint8_t v, unsigned char* px)
{
    static const float k[4][3] = {{18, 21, 23}, {38, 64, 120}, {90, 170, 232}, {240, 250, 255}};
    const float t = float(v) / 255.f * 3.f;
    const int i = std::min(2, int(t));
    const float f = t - float(i);
    for (int c = 0; c < 3; ++c) px[c] = (unsigned char)(k[i][c] + (k[i + 1][c] - k[i][c]) * f);
    px[3] = 255;
}

} // namespace

SpectralCanvas::~SpectralCanvas()
{
    if (g_hovered == this) g_hovered = nullptr;
    if (image_ && vg_) nvgDeleteImage(vg_, image_);
}

SpectralCanvas::Tools& SpectralCanvas::Settings()
{
    static Tools t;
    return t;
}

void SpectralCanvas::PushUndo(int ch)
{
    if (ch < 0 || ch >= kChannels) return;
    auto& u = undoStack()[ch];
    u.push_back(Audio().spectral[ch].Picture());
    if (u.size() > kUndo) u.erase(u.begin());
    redoStack()[ch].clear();
}

bool SpectralCanvas::Undo(int ch)
{
    auto& u = undoStack()[ch];
    if (u.empty()) return false;
    redoStack()[ch].push_back(Audio().spectral[ch].Picture());
    Audio().spectral[ch].SetPicture(u.back());
    u.pop_back();
    State().touch();
    return true;
}

bool SpectralCanvas::Redo(int ch)
{
    auto& r = redoStack()[ch];
    if (r.empty()) return false;
    undoStack()[ch].push_back(Audio().spectral[ch].Picture());
    Audio().spectral[ch].SetPicture(r.back());
    r.pop_back();
    State().touch();
    return true;
}

bool SpectralCanvas::Hovered() { return g_hovered && Audio().IsSpectral(State().channel); }

bool SpectralCanvas::LoadPicture(int ch, const std::string& path, std::string& error)
{
    int w = 0, h = 0, n = 0;
    unsigned char* src = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (!src || w <= 0 || h <= 0) {
        if (src) stbi_image_free(src);
        error = "can't read the picture (PNG, JPG, BMP, GIF, TGA)";
        return false;
    }
    std::vector<uint8_t> px(size_t(W) * H);
    for (int y = 0; y < H; ++y) { // each pixel: the average brightness of its patch of the source (top = high)
        const int sy0 = int(float(H - 1 - y) * h / H), sy1 = std::max(sy0 + 1, int(float(H - y) * h / H));
        for (int x = 0; x < W; ++x) {
            const int sx0 = int(float(x) * w / W), sx1 = std::max(sx0 + 1, int(float(x + 1) * w / W));
            float sum = 0;
            int cnt = 0;
            for (int sy = sy0; sy < std::min(sy1, h); ++sy)
                for (int sx = sx0; sx < std::min(sx1, w); ++sx) {
                    const unsigned char* p = src + (size_t(sy) * w + sx) * 4;
                    sum += (.2126f * p[0] + .7152f * p[1] + .0722f * p[2]) * p[3] / 255.f;
                    ++cnt;
                }
            px[size_t(y) * W + x] = uint8_t(std::lround(cnt ? sum / cnt : 0));
        }
    }
    stbi_image_free(src);
    PushUndo(ch);
    Audio().spectral[ch].SetPicture(px);
    State().touch();
    return true;
}

void SpectralCanvas::Tick(double)
{
    const int ch = State().channel;
    const Rml::Vector2f cs = ContentSize();
    char b[160];
    std::snprintf(b, sizeof b, "%d|%.0f|%.0f|%.0f|%.0f|%d|%d|%d", ch, cs.x, cs.y, mouseX_, mouseY_, painting_, Settings().tool, Settings().size);
    std::string s = b;
    if (Audio().IsSpectral(ch)) {
        const SpectralParams& p = Audio().spectral[ch];
        s += "|" + std::to_string(p.Revision());
        for (int k : {SpectralParams::kLoop, SpectralParams::kLoopStart, SpectralParams::kLoopEnd, SpectralParams::kRange}) s += "," + std::to_string(p.Get(k));
        for (int v = 0; v < SpectralSynth::kVoices; ++v) s += "," + std::to_string(int(Audio().SpectralPosition(ch, v) * 2000));
    }
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

void SpectralCanvas::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = State().channel;
    if (!Audio().IsSpectral(ch)) return;
    const SpectralParams& p = Audio().spectral[ch];
    // the picture (row 0 at the bottom)
    if (!image_ || vg_ != vg) {
        if (image_ && vg_) nvgDeleteImage(vg_, image_);
        vg_ = vg;
        rgba_.assign(size_t(W) * H * 4, 0);
        image_ = nvgCreateImageRGBA(vg, W, H, 0, rgba_.data());
        shownRev_ = ~0u;
    }
    if (p.Revision() != shownRev_ || ch != shownCh_) {
        shownRev_ = p.Revision();
        shownCh_ = ch;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) colour(p.Px(x, y), &rgba_[(size_t(H - 1 - y) * W + x) * 4]);
        nvgUpdateImage(vg, image_, rgba_.data());
    }
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, 0, 0, w, h, 0, image_, 1)); nvgFill(vg);
    // octave lines (the note, +1 oct, ...)
    const float range = p.Get(SpectralParams::kRange);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BOTTOM);
    char b[32];
    for (int k = 1; k <= int(range); ++k) {
        const float y = h - h * float(k) / range;
        nvgBeginPath(vg); nvgMoveTo(vg, 0, y); nvgLineTo(vg, w, y);
        nvgStrokeColor(vg, rgb(255, 255, 255, 34)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        std::snprintf(b, sizeof b, "+%d oct", k);
        nvgFillColor(vg, rgb(155, 164, 174, 160)); nvgText(vg, 3, y - 1, b, nullptr);
    }
    // the loop section
    if (int(p.Get(SpectralParams::kLoop)) == SpectralParams::kLoopSection) {
        float a = p.Get(SpectralParams::kLoopStart) / 100.f, z = p.Get(SpectralParams::kLoopEnd) / 100.f;
        if (a > z) std::swap(a, z);
        nvgBeginPath(vg); nvgRect(vg, a * w, 0, std::max(1.f, (z - a) * w), h); nvgFillColor(vg, rgb(226, 196, 110, 18)); nvgFill(vg);
        for (float x : {a * w, z * w}) {
            nvgBeginPath(vg); nvgMoveTo(vg, x, 0); nvgLineTo(vg, x, h);
            nvgStrokeColor(vg, rgb(226, 196, 110, 150)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
    }
    // the playing notes
    for (int v = 0; v < SpectralSynth::kVoices; ++v) {
        const float pos = Audio().SpectralPosition(ch, v);
        if (pos < 0) continue;
        nvgBeginPath(vg); nvgMoveTo(vg, pos * w, 0); nvgLineTo(vg, pos * w, h);
        nvgStrokeColor(vg, rgb(183, 222, 167, 200)); nvgStrokeWidth(vg, 1.5f); nvgStroke(vg);
    }
    // the line being drawn, the brush outline
    const Tools& t = Settings();
    if (painting_ && t.tool == Line) {
        nvgBeginPath(vg); nvgMoveTo(vg, downX_ / W * w, h - downY_ / H * h); nvgLineTo(vg, lastX_ / W * w, h - lastY_ / H * h);
        nvgStrokeColor(vg, erasing_ ? rgb(255, 120, 120, 200) : rgb(255, 255, 255, 200)); nvgStrokeWidth(vg, std::max(1.f, t.size * w / W)); nvgStroke(vg);
    }
    if (mouseX_ >= 0) {
        const float rx = std::max(1.5f, t.size * .5f * w / W), ry = std::max(1.5f, t.size * .5f * h / H);
        nvgBeginPath(vg); nvgEllipse(vg, mouseX_, mouseY_, t.tool == Spray ? rx * 1.5f : rx, t.tool == Spray ? ry * 1.5f : ry);
        nvgStrokeColor(vg, rgb(255, 255, 255, 120)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
}

void SpectralCanvas::toPicture(float x, float y, float& px, float& py) const
{
    const Rml::Vector2f cs = ContentSize();
    px = x / std::max(1.f, cs.x) * W;
    py = (1 - y / std::max(1.f, cs.y)) * H;
}

void SpectralCanvas::stamp(float cx, float cy, bool erase)
{
    const int ch = State().channel;
    SpectralParams& p = Audio().spectral[ch];
    const Tools& t = Settings();
    const float r = std::max(.5f, t.size * .5f);
    const float s = t.strength / 100.f;
    // one dab of paint: brighter (never darker) where it lands, or erased
    auto dab = [&](float x0, float y0, float level) { // level: 0..255 at the centre
        for (int y = int(std::floor(y0 - r)); y <= int(std::ceil(y0 + r)); ++y) {
            if (y < 0 || y >= H) continue;
            for (int x = int(std::floor(x0 - r)); x <= int(std::ceil(x0 + r)); ++x) {
                if (x < 0 || x >= W) continue;
                const float dx = float(x) + .5f - x0, dy = float(y) + .5f - y0;
                const float f = r <= .5f ? (std::fabs(dx) <= .5f && std::fabs(dy) <= .5f ? 1.f : 0.f) : falloff(std::sqrt(dx * dx + dy * dy) / r, t.softness);
                if (f <= 0) continue;
                const uint8_t old = p.Px(x, y);
                if (erase) p.SetPx(x, y, uint8_t(std::lround(old * (1 - s * f * level / 255.f))));
                else p.SetPx(x, y, std::max(old, uint8_t(std::lround(level * f))));
            }
        }
    };
    switch (t.tool) {
    case Brush:
    case Line: dab(cx, cy, 255 * s); break;
    case Harmonics: { // the note's harmonics above the brush, each quieter (1/n, like a saw)
        const float rowsPerSemi = float(H - 1) / (p.Get(SpectralParams::kRange) * 12.f);
        for (int n = 1; n <= 64; ++n) {
            const float y = cy + 12.f * std::log2(float(n)) * rowsPerSemi;
            if (y - r >= H) break;
            const float level = erase ? 255.f : 255.f * s - 106.25f * std::log10(float(n)); // -20 log n dB, 48 dB = 255
            if (level > 0) dab(cx, y, level);
        }
        break;
    }
    case Spray: { // scattered dots
        const float sr = std::max(2.f, r * 1.5f);
        for (int k = 0; k < std::max(2, t.size); ++k) {
            seed_ = seed_ * 1664525u + 1013904223u;
            const float a = float(seed_ >> 8) / 16777216.f * 6.2831853f;
            seed_ = seed_ * 1664525u + 1013904223u;
            const float d = std::sqrt(float(seed_ >> 8) / 16777216.f) * sr;
            seed_ = seed_ * 1664525u + 1013904223u;
            const int x = int(cx + std::cos(a) * d), y = int(cy + std::sin(a) * d);
            if (x < 0 || x >= W || y < 0 || y >= H) continue;
            const float lv = 255.f * s * (.35f + .65f * float(seed_ >> 8) / 16777216.f);
            p.SetPx(x, y, erase ? 0 : std::max(p.Px(x, y), uint8_t(std::lround(lv))));
        }
        break;
    }
    case Smudge: { // blur under the brush (the same on both buttons)
        const int x0 = std::max(0, int(cx - r) - 1), x1 = std::min(W - 1, int(cx + r) + 1);
        const int y0 = std::max(0, int(cy - r) - 1), y1 = std::min(H - 1, int(cy + r) + 1);
        std::vector<uint8_t> src;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) src.push_back(p.Px(x, y));
        const int bw = x1 - x0 + 1;
        auto at = [&](int x, int y) { return float(src[size_t(std::clamp(y, y0, y1) - y0) * bw + size_t(std::clamp(x, x0, x1) - x0)]); };
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float dx = float(x) + .5f - cx, dy = float(y) + .5f - cy;
                const float f = falloff(std::sqrt(dx * dx + dy * dy) / std::max(1.f, r), std::max(1, t.softness)) * s * .6f;
                if (f <= 0) continue;
                float avg = 0;
                for (int j = -1; j <= 1; ++j)
                    for (int i = -1; i <= 1; ++i) avg += at(x + i, y + j);
                p.SetPx(x, y, uint8_t(std::lround(at(x, y) + (avg / 9.f - at(x, y)) * f)));
            }
        break;
    }
    }
}

void SpectralCanvas::strokeTo(float px, float py, bool erase)
{
    const Tools& t = Settings();
    const float d = std::hypot(px - lastX_, py - lastY_);
    const float step = std::max(.5f, t.size * .25f);
    const int n = std::max(1, int(std::ceil(d / step)));
    for (int i = 1; i <= n; ++i) stamp(lastX_ + (px - lastX_) * i / n, lastY_ + (py - lastY_) * i / n, erase);
    lastX_ = px;
    lastY_ = py;
}

void SpectralCanvas::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    const int ch = State().channel;
    if (!Audio().IsSpectral(ch)) return;
    const Rml::Vector2f m = LocalMouse(e);
    float px, py;
    toPicture(m.x, m.y, px, py);
    const Tools& t = Settings();
    switch (e.GetId()) {
    case Rml::EventId::Mouseover: g_hovered = this; break;
    case Rml::EventId::Mouseout: if (g_hovered == this) g_hovered = nullptr; mouseX_ = mouseY_ = -1; break;
    case Rml::EventId::Mousemove: mouseX_ = m.x; mouseY_ = m.y; break;
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        if (button != 0 && button != 1) break;
        PushUndo(ch);
        painting_ = true;
        erasing_ = button == 1;
        downX_ = lastX_ = px;
        downY_ = lastY_ = py;
        if (t.tool != Line) { stamp(px, py, erasing_); Audio().spectral[ch].Bump(); State().touch(); }
        break;
    }
    case Rml::EventId::Drag:
        mouseX_ = m.x;
        mouseY_ = m.y;
        if (!painting_) break;
        if (t.tool == Line) { lastX_ = px; lastY_ = py; MarkDirty(); break; } // (drawn on release)
        if (t.tool == Spray || t.tool == Smudge) { stamp(px, py, erasing_); lastX_ = px; lastY_ = py; }
        else strokeTo(px, py, erasing_);
        Audio().spectral[ch].Bump();
        State().touch();
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        if (painting_ && t.tool == Line) {
            lastX_ = downX_;
            lastY_ = downY_;
            stamp(downX_, downY_, erasing_);
            strokeTo(px, py, erasing_);
            Audio().spectral[ch].Bump();
            State().touch();
        }
        painting_ = false;
        break;
    default: break;
    }
}

} // namespace daw
