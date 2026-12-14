#include "ui/DrumCircleView.h"
#include "AppState.h"
#include "audio/DrumCircle.h"
#include "audio/DrumSynth.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
using DC = DrumCircle;
constexpr float kTwoPi = 6.28318530718f, kPad = 6, kBarH = 20, kNoteH = 30, kHole = .2f;
const char* const kTop[] = {"8", "16", "32", "<", ">", "RANDOM", "CLEAR"};
constexpr int kTopButtons = 7;
const char* const kNames[12] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};
// one color per ring
const int kRingRgb[DC::kRings][3] = {{255, 92, 72}, {255, 176, 60}, {240, 226, 80}, {110, 220, 120}, {80, 190, 255}, {190, 130, 255}};
NVGcolor ringCol(int r, float k = 1, int a = 255)
{
    return rgb(int(kRingRgb[r][0] * k), int(kRingRgb[r][1] * k), int(kRingRgb[r][2] * k), a);
}
float notesTop() { return kPad * 2 + kBarH; }
float circleTop() { return notesTop() + kNoteH + kPad; }
} // namespace

void DrumCircleView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<DrumCircle*>(Audio().Fx(chain, index));
    paintValue_ = noteDrag_ = -1;
}

DrumCircle* DrumCircleView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

int DrumCircleView::topButtonAt(float x, float y) const
{
    if (y < kPad || y > kPad + kBarH) return -1;
    const float bw = (w_ - 2 * kPad) / kTopButtons;
    const int i = int(std::floor((x - kPad) / bw));
    return i >= 0 && i < kTopButtons ? i : -1;
}

int DrumCircleView::noteButtonAt(float x, float y) const
{
    if (y < notesTop() || y > notesTop() + kNoteH) return -1;
    const float bw = (w_ - 2 * kPad) / DC::kRings;
    const int i = int(std::floor((x - kPad) / bw));
    return i >= 0 && i < DC::kRings ? i : -1;
}

bool DrumCircleView::cellAt(float x, float y, int& ring, int& step) const
{
    const DrumCircle* fx = target();
    if (!fx) return false;
    const float dx = x - cx_, dy = y - cy_, d = std::hypot(dx, dy);
    const float inner = R_ * kHole;
    if (d >= R_ || d < inner) return false;
    ring = std::clamp(int((R_ - d) / (R_ - inner) * DC::kRings), 0, DC::kRings - 1); // outermost first
    float a = std::atan2(dx, -dy) / kTwoPi; // turns clockwise from the top
    if (a < 0) a += 1;
    const int n = fx->Steps();
    step = std::clamp(int(a * n), 0, n - 1);
    return true;
}

void DrumCircleView::changeNote(int ring, int by)
{
    DrumCircle* fx = target();
    if (!fx) return;
    fx->Set(DC::kFirstNote + ring, float(std::clamp(fx->Note(ring) + by, 0, 127)));
    State().touch();
    MarkDirty();
}

void DrumCircleView::Tick(double)
{
    DrumCircle* fx = target();
    if (!fx) return;
    uint64_t s = uint64_t(int64_t(fx->shownPos.load() * 64)) * 1315423911u;
    for (int r = 0; r < DC::kRings; ++r) s = s * 31 + fx->hit[r].load();
    for (int i = 0; i < DC::kCount; ++i) s = s * 1099511628211ull ^ uint64_t(fx->Get(i) * 100);
    s = s * 31 + uint64_t(hoverRing_ + 7) * 131 + uint64_t(hoverStep_ + 7) * 17 + uint64_t(hoverNote_ + 3);
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

void DrumCircleView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    DrumCircle* fx = target();
    if (!fx) return;
    const int n = fx->Steps(), stepsChoice = std::clamp(int(std::lround(fx->Get(DC::kSteps))), 0, 2);
    nvgFontFace(vg, kLabelFont); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    // the top row
    const float bw = (w - 2 * kPad) / kTopButtons;
    nvgFontSize(vg, 9);
    for (int i = 0; i < kTopButtons; ++i) {
        const float x = kPad + i * bw;
        const bool on = i == stepsChoice;
        nvgBeginPath(vg); nvgRoundedRect(vg, x + 1, kPad, bw - 2, kBarH, 2);
        nvgFillColor(vg, on ? rgb(183, 222, 167) : rgb(86, 103, 109)); nvgFill(vg);
        nvgFillColor(vg, on ? rgb(10, 12, 13) : rgb(236, 242, 238));
        nvgText(vg, x + bw * .5f, kPad + kBarH * .5f, kTop[i], nullptr);
    }
    // the note buttons (a ring's color strip on top)
    const float nw = (w - 2 * kPad) / DC::kRings, ny = notesTop();
    for (int r = 0; r < DC::kRings; ++r) {
        const float x = kPad + r * nw;
        nvgBeginPath(vg); nvgRoundedRect(vg, x + 1, ny, nw - 2, kNoteH, 2);
        nvgFillColor(vg, r == hoverNote_ || r == noteDrag_ ? rgb(104, 124, 131) : rgb(66, 80, 86)); nvgFill(vg);
        nvgBeginPath(vg); nvgRect(vg, x + 1, ny, nw - 2, 3);
        nvgFillColor(vg, fx->hit[r].load() ? rgb(255, 255, 255) : ringCol(r)); nvgFill(vg);
        const int key = fx->Note(r);
        char t[16];
        std::snprintf(t, sizeof t, key < 12 ? "%s_" : "%s%d", kNames[key % 12], key / 12 - 1);
        nvgFontSize(vg, 11); nvgFillColor(vg, rgb(236, 242, 238));
        nvgText(vg, x + nw * .5f, ny + 12, t, nullptr);
        if (const char* g = DrumPadParams::GmName(key)) {
            nvgFontSize(vg, 8); nvgFillColor(vg, rgb(170, 180, 186));
            nvgSave(vg); nvgScissor(vg, x + 2, ny, nw - 4, kNoteH);
            nvgText(vg, x + nw * .5f, ny + 23, g, nullptr);
            nvgRestore(vg);
        }
    }
    // the circle
    const float top = circleTop();
    R_ = std::max(10.f, std::min(w - 2 * kPad, h - top - kPad) * .5f);
    cx_ = w * .5f;
    cy_ = top + (h - top - kPad) * .5f;
    const float inner = R_ * kHole, rw = (R_ - inner) / DC::kRings;
    auto sector = [&](float a0, float a1, float r0, float r1) { // turns from the top, clockwise
        const float t0 = a0 * kTwoPi - kTwoPi / 4, t1 = a1 * kTwoPi - kTwoPi / 4;
        nvgArc(vg, cx_, cy_, r1, t0, t1, NVG_CW);
        nvgArc(vg, cx_, cy_, r0, t1, t0, NVG_CCW);
        nvgClosePath(vg);
    };
    const float pos = fx->shownPos.load();
    const int cur = pos >= 0 ? int(pos) % n : -1;
    const float gap = std::min(.004f, .12f / n);
    for (int s = 0; s < n; ++s) {
        const float a0 = float(s) / n + gap, a1 = float(s + 1) / n - gap;
        for (int r = 0; r < DC::kRings; ++r) {
            const float r1 = R_ - r * rw - 1, r0 = R_ - (r + 1) * rw + 1;
            const int c = fx->CellAt(r, s);
            NVGcolor col = c == 2 ? ringCol(r) : c == 1 ? ringCol(r, .62f) : (s % 4 == 0 ? rgb(44, 52, 56) : rgb(33, 39, 42));
            if (s == cur) col = c ? (c == 2 ? rgb(255, 255, 255) : ringCol(r, .9f)) : rgb(62, 72, 76);
            if (r == hoverRing_ && s == hoverStep_ && paintValue_ < 0) col = c ? ringCol(r, c == 2 ? 1.f : .8f) : rgb(80, 92, 98);
            nvgBeginPath(vg); sector(a0, a1, r0, r1); nvgFillColor(vg, col); nvgFill(vg);
            if (c == 2) { // the accent: a dot
                const float am = (s + .5f) / n * kTwoPi, rm = (r0 + r1) * .5f;
                nvgBeginPath(vg); nvgCircle(vg, cx_ + rm * std::sin(am), cy_ - rm * std::cos(am), std::min(rw, R_ * kTwoPi / n) * .12f);
                nvgFillColor(vg, rgb(20, 20, 20, 200)); nvgFill(vg);
            }
        }
    }
    // the beats: a line every 4 steps
    nvgStrokeColor(vg, rgb(150, 160, 166, 110)); nvgStrokeWidth(vg, 1);
    for (int s = 0; s < n; s += 4) {
        const float a = float(s) / n * kTwoPi;
        nvgBeginPath(vg); nvgMoveTo(vg, cx_ + inner * std::sin(a), cy_ - inner * std::cos(a));
        nvgLineTo(vg, cx_ + R_ * std::sin(a), cy_ - R_ * std::cos(a)); nvgStroke(vg);
    }
    // the playhead
    if (pos >= 0) {
        const float a = pos / n * kTwoPi;
        nvgBeginPath(vg); nvgMoveTo(vg, cx_ + inner * .6f * std::sin(a), cy_ - inner * .6f * std::cos(a));
        nvgLineTo(vg, cx_ + (R_ + 3) * std::sin(a), cy_ - (R_ + 3) * std::cos(a));
        nvgStrokeColor(vg, rgb(255, 255, 255, 200)); nvgStrokeWidth(vg, 2); nvgStroke(vg);
    }
    // the middle: the step
    nvgFontSize(vg, 12); nvgFillColor(vg, rgb(200, 210, 214));
    char t[24];
    if (cur >= 0) std::snprintf(t, sizeof t, "%d/%d", cur + 1, n);
    else std::snprintf(t, sizeof t, "%d", n);
    nvgText(vg, cx_, cy_, t, nullptr);
}

void DrumCircleView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    DrumCircle* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        if (const int b = topButtonAt(m.x, m.y); b >= 0) {
            if (button != 0) break;
            if (b <= 2) fx->Set(DC::kSteps, float(b));
            else if (b == 3) fx->Shift(-1);
            else if (b == 4) fx->Shift(1);
            else if (b == 5) fx->Randomize();
            else fx->Clear();
            State().touch();
            MarkDirty();
            break;
        }
        if (const int r = noteButtonAt(m.x, m.y); r >= 0) {
            noteDrag_ = r;
            dragY_ = m.y;
            break;
        }
        int ring, step;
        if (!cellAt(m.x, m.y, ring, step)) break;
        const int c = fx->CellAt(ring, step);
        if (button == 1) fx->SetCellAt(ring, step, c == 2 ? 1 : 2); // right: accent on / off
        else {
            paintValue_ = c ? 0 : 1;
            fx->SetCellAt(ring, step, paintValue_);
        }
        State().touch();
        MarkDirty();
        break;
    }
    case Rml::EventId::Mousemove:
    case Rml::EventId::Drag: {
        if (noteDrag_ >= 0) {
            const float d = dragY_ - m.y;
            if (std::fabs(d) >= 8) { changeNote(noteDrag_, int(d / 8)); dragY_ = m.y; }
            break;
        }
        int ring = -1, step = -1;
        const bool in = cellAt(m.x, m.y, ring, step);
        hoverRing_ = in ? ring : -1;
        hoverStep_ = in ? step : -1;
        hoverNote_ = noteButtonAt(m.x, m.y);
        if (paintValue_ >= 0 && in && fx->CellAt(ring, step) != paintValue_ && !(paintValue_ == 1 && fx->CellAt(ring, step) == 2)) {
            fx->SetCellAt(ring, step, paintValue_);
            State().touch();
        }
        MarkDirty();
        break;
    }
    case Rml::EventId::Mouseup:
    case Rml::EventId::Dragend:
        paintValue_ = noteDrag_ = -1;
        MarkDirty();
        break;
    case Rml::EventId::Mousescroll: {
        const int r = noteButtonAt(m.x, m.y);
        if (r < 0) break;
        const float d = e.GetParameter<float>("wheel_delta_y", 0.f);
        const int step = e.GetParameter<int>("shift_key", 0) ? 12 : 1;
        changeNote(r, d < 0 ? step : d > 0 ? -step : 0);
        e.StopPropagation();
        break;
    }
    case Rml::EventId::Mouseout:
        hoverRing_ = hoverStep_ = hoverNote_ = -1;
        MarkDirty();
        break;
    default: break;
    }
}

} // namespace daw
