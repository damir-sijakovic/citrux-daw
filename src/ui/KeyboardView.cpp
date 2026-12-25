#include "ui/KeyboardView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
bool isBlack(int n) { const int k = n % 12; return k == 1 || k == 3 || k == 6 || k == 8 || k == 10; }
int whiteIndex(int n) // white keys before n, counted from kLo (a C)
{
    static const int w[12] = {0, 1, 1, 2, 2, 3, 4, 4, 5, 5, 6, 6};
    const int rel = n - KeyboardView::kLo;
    return rel / 12 * 7 + w[rel % 12];
}
} // namespace

KeyboardView::KeyRect KeyboardView::keyRect(int note, float w, float h) const
{
    const int whites = whiteIndex(kHi) + 1;
    const float ww = w / whites, kh = h - kTopH;
    if (!isBlack(note)) return {whiteIndex(note) * ww, kTopH, ww, kh, false};
    // black keys sit on the boundary, nudged like a real keyboard
    static const float off[12] = {0, -.15f, 0, .15f, 0, 0, -.18f, 0, 0, 0, .18f, 0};
    const float bw = ww * .62f;
    const float cx = whiteIndex(note) * ww + off[note % 12] * bw;
    return {cx - bw / 2, kTopH, bw, kh * .62f, true};
}

int KeyboardView::noteAt(Rml::Vector2f p, int* velocity) const
{
    const Rml::Vector2f s = ContentSize();
    if (p.y < kTopH) return -1;
    auto vel = [&](const KeyRect& r) { return std::clamp(int(30 + 97 * (p.y - r.y) / r.h), 1, 127); };
    for (int n = kLo; n <= kHi; ++n)
        if (isBlack(n)) {
            const KeyRect r = keyRect(n, s.x, s.y);
            if (p.x >= r.x && p.x < r.x + r.w && p.y < r.y + r.h) { if (velocity) *velocity = vel(r); return n; }
        }
    for (int n = kLo; n <= kHi; ++n)
        if (!isBlack(n)) {
            const KeyRect r = keyRect(n, s.x, s.y);
            if (p.x >= r.x && p.x < r.x + r.w) { if (velocity) *velocity = vel(r); return n; }
        }
    return -1;
}

void KeyboardView::Tick(double)
{
    const AppState& st = State();
    const int kch = KeyboardChannel();
    bool changed = kch != lastChannel_ || st.octave != lastOctave_;
    lastChannel_ = kch;
    lastOctave_ = st.octave;
    for (int n = kLo; n <= kHi; ++n) {
        const uint8_t v = uint8_t(Audio().KeyVelocity(kch, n));
        if (v != shown_[n]) { shown_[n] = v; changed = true; }
    }
    if (changed) MarkDirty();
}

void KeyboardView::Draw(NVGcontext* vg, float w, float h)
{
    const AppState& st = State();
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);

    // top strip: computer-keyboard range (Default: 29 notes, Z.. / Q..; Alternative: 40, Z to 0; Blues: 40 scale notes, 78 semitones)
    const int base = (st.octave + 1) * 12;
    {
        const KeyRect a = keyRect(std::clamp(base, kLo, kHi), w, h);
        const KeyRect b = keyRect(std::clamp(base + (st.keyLayout == 2 ? 78 : st.keyLayout == 1 ? 39 : 28), kLo, kHi), w, h);
        const float boxY = 2.5f, boxH = kTopH - 5;
        nvgBeginPath(vg); nvgRect(vg, a.x + .5f, boxY, b.x + b.w - a.x - 1, boxH);
        nvgFillColor(vg, rgb(183, 222, 167, 60)); nvgFill(vg);
        nvgStrokeColor(vg, points()); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        // capitals centred in the box: the baseline from the cap height (ALIGN_MIDDLE centres the whole line, too high)
        const float fs = 10, cap = fs * .72f;
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, fs); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
        nvgFillColor(vg, points()); nvgText(vg, a.x + 4, std::round(boxY + (boxH + cap) / 2), "PC KEYS", nullptr);
    }

    auto pressedColor = [](int vel) { const float t = vel / 127.f; return nvgLerpRGBA(rgb(120, 190, 100), led(), t); };

    for (int n = kLo; n <= kHi; ++n) {
        if (isBlack(n)) continue;
        const KeyRect r = keyRect(n, w, h);
        nvgBeginPath(vg); nvgRect(vg, r.x + .5f, r.y, r.w - 1, r.h - .5f);
        if (shown_[n]) nvgFillPaint(vg, nvgLinearGradient(vg, 0, r.y, 0, r.y + r.h, pressedColor(shown_[n]), rgb(60, 120, 50)));
        else nvgFillPaint(vg, nvgLinearGradient(vg, 0, r.y, 0, r.y + r.h, rgb(214, 220, 222), rgb(250, 252, 250)));
        nvgFill(vg);
        nvgStrokeColor(vg, rgb(26, 32, 36)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        if (n % 12 == 0 && r.w > 9) {
            char lbl[8];
            std::snprintf(lbl, sizeof lbl, "C%d", n / 12 - 1);
            nvgFontFace(vg, kLabelFont); nvgFontSize(vg, std::min(10.f, r.w * .8f)); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
            nvgFillColor(vg, shown_[n] ? text() : rgb(86, 103, 109)); nvgText(vg, r.x + r.w / 2, r.y + r.h - 4, lbl, nullptr);
        }
    }
    for (int n = kLo; n <= kHi; ++n) {
        if (!isBlack(n)) continue;
        const KeyRect r = keyRect(n, w, h);
        nvgBeginPath(vg); nvgRoundedRectVarying(vg, r.x, r.y, r.w, r.h, 0, 0, 2, 2);
        if (shown_[n]) nvgFillPaint(vg, nvgLinearGradient(vg, 0, r.y, 0, r.y + r.h, rgb(40, 90, 30), pressedColor(shown_[n])));
        else nvgFillPaint(vg, nvgLinearGradient(vg, 0, r.y, 0, r.y + r.h, rgb(20, 22, 24), rgb(60, 70, 76))); // (not the screens' color: light schemes keep black keys black)
        nvgFill(vg);
        nvgStrokeColor(vg, rgb(0, 0, 0)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    // shadow under the top edge
    nvgBeginPath(vg); nvgRect(vg, 0, kTopH, w, 6);
    nvgFillPaint(vg, nvgLinearGradient(vg, 0, kTopH, 0, kTopH + 6, rgb(0, 0, 0, 120), rgb(0, 0, 0, 0))); nvgFill(vg);
}

void KeyboardView::press(int note, int vel)
{
    if (note == mouseNote_) return;
    release();
    if (note < 0) return;
    mouseNote_ = note;
    mouseChannel_ = KeyboardChannel();
    Audio().NoteOn(mouseChannel_, note, vel);
}

void KeyboardView::release()
{
    if (mouseNote_ >= 0) Audio().NoteOff(mouseChannel_, mouseNote_);
    mouseNote_ = -1;
}

void KeyboardView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        if (e.GetParameter<int>("button", 0) != 0) break;
        int vel = 100;
        const int n = noteAt(LocalMouse(e), &vel);
        press(n, vel);
        break;
    }
    case Rml::EventId::Drag:
        if (mouseNote_ >= 0) {
            int vel = 100;
            const int n = noteAt(LocalMouse(e), &vel);
            if (n >= 0) press(n, vel);
        }
        break;
    case Rml::EventId::Mouseup:
    case Rml::EventId::Dragend:
        release();
        break;
    default: break;
    }
}

} // namespace daw
