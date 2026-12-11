#include "ui/NoteCircleView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/NoteCircle.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
using NC = NoteCircle;
constexpr float kTwoPi = 6.28318530718f, kBarH = 20, kPad = 6;
const char* const kLabels[] = {"BRUSH", "LINE", "BOX", "DISC", "ERASE", "-", "+", "RANDOM", "CLEAR"};
constexpr int kButtons = 9;
}

void NoteCircleView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<NoteCircle*>(Audio().Fx(chain, index));
    down_ = false;
}

NoteCircle* NoteCircleView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

int NoteCircleView::buttonAt(float x, float y) const
{
    if (y < kPad || y > kPad + kBarH) return -1;
    const float bw = (w_ - 2 * kPad) / kButtons;
    const int i = int((x - kPad) / bw);
    return i >= 0 && i < kButtons ? i : -1;
}

void NoteCircleView::Tick(double)
{
    NoteCircle* fx = target();
    if (!fx) return;
    uint64_t s = uint64_t(fx->shownTurn.load() * 100000) * 1315423911u;
    for (int k = 0; k < NC::kMaxKeys; ++k) s = s * 31 + fx->sounding[k].load();
    for (int a = 0; a < NC::kAngles; a += 7) s = s * 1099511628211ull ^ fx->Cell(a);
    for (int i = 0; i < NC::kCount; ++i) s = s * 31 + uint64_t(fx->Get(i) * 100);
    s = s * 31 + uint64_t(down_) * 7 + uint64_t(mx_) * 131 + uint64_t(my_) * 17 + uint64_t(tool_) + uint64_t(brush_ * 3);
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

template <class F> void NoteCircleView::paint(bool on, F inside)
{
    NoteCircle* fx = target();
    if (!fx) return;
    const float turn = fx->shownTurn.load();
    for (int a = 0; a < NC::kAngles; ++a) {
        const float th = ((a + .5f) / NC::kAngles + turn) * kTwoPi; // where this drawing angle is on screen now
        const float s = std::sin(th), c = std::cos(th);
        uint64_t m = fx->Cell(a);
        const uint64_t before = m;
        for (int r = 0; r < NC::kRadii; ++r) {
            const float rr = R_ * (NC::kInner + (1 - NC::kInner) * (r + .5f) / NC::kRadii);
            if (inside(cx_ + rr * s, cy_ - rr * c)) m = on ? m | (uint64_t(1) << r) : m & ~(uint64_t(1) << r);
        }
        if (m != before) fx->SetCell(a, m);
    }
    State().touch();
}

void NoteCircleView::stamp(float x, float y, bool on)
{
    const float rad = brush_;
    paint(on, [&](float px, float py) { return (px - x) * (px - x) + (py - y) * (py - y) <= rad * rad; });
}

void NoteCircleView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    NoteCircle* fx = target();
    if (!fx) return;
    // the buttons
    const float bw = (w - 2 * kPad) / kButtons;
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    for (int i = 0; i < kButtons; ++i) {
        const float x = kPad + i * bw;
        const bool on = i == tool_;
        nvgBeginPath(vg); nvgRoundedRect(vg, x + 1, kPad, bw - 2, kBarH, 2);
        nvgFillColor(vg, on ? rgb(183, 222, 167) : rgb(86, 103, 109)); nvgFill(vg);
        nvgFillColor(vg, on ? rgb(10, 12, 13) : rgb(236, 242, 238));
        char t[16];
        if (i == 5 || i == 6) std::snprintf(t, sizeof t, "%s", kLabels[i]);
        else std::snprintf(t, sizeof t, "%s", kLabels[i]);
        nvgText(vg, x + bw * .5f, kPad + kBarH * .5f, t, nullptr);
    }
    // the disc
    const float top = kPad * 2 + kBarH;
    R_ = std::max(10.f, std::min(w - 2 * kPad, h - top - kPad) * .5f);
    cx_ = w * .5f;
    cy_ = top + (h - top - kPad) * .5f;
    const int rings = std::clamp(int(std::lround(fx->Get(NC::kRings))), 2, NC::kMaxRings);
    const float inner = R_ * NC::kInner, span = R_ - inner;
    auto sector = [&](float a0, float a1, float r0, float r1) { // angles in turns from the top, clockwise
        const float t0 = a0 * kTwoPi - kTwoPi / 4, t1 = a1 * kTwoPi - kTwoPi / 4;
        nvgArc(vg, cx_, cy_, r1, t0, t1, NVG_CW);
        nvgArc(vg, cx_, cy_, r0, t1, t0, NVG_CCW);
        nvgClosePath(vg);
    };
    static const int kWhite[7] = {0, 2, 4, 5, 7, 9, 11};
    static const int kBlackAfter[7] = {1, 3, -1, 6, 8, 10, -1};
    for (int ring = 0; ring < rings; ++ring) {
        const float r0 = inner + span * (ring + .04f) / rings, r1 = inner + span * (ring + .96f) / rings, rb = inner + span * (ring + .42f) / rings;
        for (int k = 0; k < 7; ++k) { // white keys
            const bool lit = fx->sounding[ring * 12 + kWhite[k]].load();
            nvgBeginPath(vg); sector(k / 7.f + .002f, (k + 1) / 7.f - .002f, r0, r1);
            nvgFillColor(vg, lit ? rgb(92, 255, 60) : rgb(226, 230, 228)); nvgFill(vg);
        }
        for (int k = 0; k < 7; ++k) { // black keys, in the outer part, across the boundary after white key k
            if (kBlackAfter[k] < 0) continue;
            const bool lit = fx->sounding[ring * 12 + kBlackAfter[k]].load();
            nvgBeginPath(vg); sector((k + .7f) / 7.f, (k + 1.3f) / 7.f, rb, r1);
            nvgFillColor(vg, lit ? rgb(60, 200, 40) : rgb(24, 28, 30)); nvgFill(vg);
        }
    }
    // the drawing, turned: runs of drawn cells per angle, merged across equal neighbours
    const float turn = fx->shownTurn.load();
    nvgBeginPath(vg);
    for (int a = 0; a < NC::kAngles;) {
        const uint64_t m = fx->Cell(a);
        int b = a + 1;
        while (b < NC::kAngles && fx->Cell(b) == m) ++b;
        if (m) {
            const float a0 = float(a) / NC::kAngles + turn, a1 = float(b) / NC::kAngles + turn;
            for (int r = 0; r < NC::kRadii;) {
                if (!((m >> r) & 1)) { ++r; continue; }
                int e = r;
                while (e < NC::kRadii && ((m >> e) & 1)) ++e;
                sector(a0, a1, inner + span * r / NC::kRadii, inner + span * e / NC::kRadii);
                r = e;
            }
        }
        a = b;
    }
    nvgFillColor(vg, rgb(255, 176, 80, 120)); nvgFill(vg);
    // a mark at the top: where the disc's start is now
    const float tm = turn * kTwoPi;
    nvgBeginPath(vg); nvgCircle(vg, cx_ + (inner - 6) * std::sin(tm), cy_ - (inner - 6) * std::cos(tm), 3);
    nvgFillColor(vg, rgb(255, 176, 80)); nvgFill(vg);
    // the tool being dragged / the brush under the mouse
    nvgStrokeColor(vg, rgb(255, 255, 255, 170)); nvgStrokeWidth(vg, 1);
    if (down_ && !erasing_ && tool_ == kLine) { nvgBeginPath(vg); nvgMoveTo(vg, ax_, ay_); nvgLineTo(vg, mx_, my_); nvgStrokeWidth(vg, brush_ * 2); nvgStrokeColor(vg, rgb(255, 255, 255, 60)); nvgStroke(vg); }
    else if (down_ && !erasing_ && tool_ == kBox) { nvgBeginPath(vg); nvgRect(vg, std::min(ax_, mx_), std::min(ay_, my_), std::fabs(mx_ - ax_), std::fabs(my_ - ay_)); nvgStroke(vg); }
    else if (down_ && !erasing_ && tool_ == kDisc) { nvgBeginPath(vg); nvgCircle(vg, ax_, ay_, std::hypot(mx_ - ax_, my_ - ay_)); nvgStroke(vg); }
    else if (my_ > top) { nvgBeginPath(vg); nvgCircle(vg, mx_, my_, brush_); nvgStroke(vg); }
}

void NoteCircleView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    NoteCircle* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        const int b = buttonAt(m.x, m.y);
        if (b >= 0 && button == 0) {
            if (b < kToolCount) tool_ = b;
            else if (b == 5) brush_ = std::max(2.f, brush_ - 2);
            else if (b == 6) brush_ = std::min(40.f, brush_ + 2);
            else if (b == 7) { fx->Randomize(); State().touch(); }
            else if (b == 8) { fx->Clear(); State().touch(); }
            MarkDirty();
            break;
        }
        if (m.y < kPad * 2 + kBarH) break;
        down_ = true;
        erasing_ = button == 1 || tool_ == kErase;
        ax_ = lastX_ = m.x;
        ay_ = lastY_ = m.y;
        if (erasing_ || tool_ == kBrush) stamp(m.x, m.y, !erasing_);
        break;
    }
    case Rml::EventId::Mousemove:
    case Rml::EventId::Drag:
        mx_ = m.x;
        my_ = m.y;
        if (down_ && (erasing_ || tool_ == kBrush)) { // along the way, so fast strokes leave no gaps
            const float d = std::hypot(m.x - lastX_, m.y - lastY_);
            const int n = std::max(1, int(d / std::max(2.f, brush_ * .5f)));
            for (int i = 1; i <= n; ++i) stamp(lastX_ + (m.x - lastX_) * i / n, lastY_ + (m.y - lastY_) * i / n, !erasing_);
            lastX_ = m.x;
            lastY_ = m.y;
        }
        MarkDirty();
        break;
    case Rml::EventId::Mouseup:
    case Rml::EventId::Dragend:
        if (down_ && !erasing_) {
            const float x0 = ax_, y0 = ay_, x1 = m.x, y1 = m.y, rad = brush_;
            if (tool_ == kLine)
                paint(true, [&](float px, float py) { // within the brush of the segment
                    const float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
                    const float t = l2 > 0 ? std::clamp(((px - x0) * dx + (py - y0) * dy) / l2, 0.f, 1.f) : 0.f;
                    const float qx = x0 + t * dx - px, qy = y0 + t * dy - py;
                    return qx * qx + qy * qy <= rad * rad;
                });
            else if (tool_ == kBox)
                paint(true, [&](float px, float py) { return px >= std::min(x0, x1) && px <= std::max(x0, x1) && py >= std::min(y0, y1) && py <= std::max(y0, y1); });
            else if (tool_ == kDisc) {
                const float r2 = (x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0);
                paint(true, [&](float px, float py) { return (px - x0) * (px - x0) + (py - y0) * (py - y0) <= r2; });
            }
        }
        down_ = false;
        MarkDirty();
        break;
    case Rml::EventId::Mousescroll:
        brush_ = std::clamp(brush_ - e.GetParameter<float>("wheel_delta_y", 0.f) * 2, 2.f, 40.f);
        e.StopPropagation();
        MarkDirty();
        break;
    case Rml::EventId::Mouseout:
        mx_ = my_ = -100;
        MarkDirty();
        break;
    default: break;
    }
}

} // namespace daw
