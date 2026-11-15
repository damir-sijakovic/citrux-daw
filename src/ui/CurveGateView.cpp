#include "ui/CurveGateView.h"
#include "AppState.h"
#include "audio/CurveGate.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr float kPad = 8, kTop = 6, kBottom = 6;

void writePoints(CurveGate& fx, CurveGate::Point* pts, int n) // sorted, into the parameters
{
    std::stable_sort(pts, pts + n, [](const CurveGate::Point& a, const CurveGate::Point& b) { return a.x < b.x; });
    fx.Set(CurveGate::kCountParam, float(n));
    for (int p = 0; p < n; ++p) {
        fx.Set(CurveGate::X(p), pts[p].x);
        fx.Set(CurveGate::Y(p), pts[p].y);
        fx.Set(CurveGate::Bend(p), pts[p].bend);
    }
    State().touch();
}
} // namespace

void CurveGateView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<CurveGate*>(Audio().Fx(chain, index));
    drag_ = hover_ = -1;
}

CurveGate* CurveGateView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

float CurveGateView::px(float x) const { return kPad + x * (w_ - 2 * kPad); }
float CurveGateView::py(float y) const { return kTop + (1 - y) * (h_ - kTop - kBottom); }

int CurveGateView::pointAt(float x, float y) const
{
    CurveGate* fx = target();
    if (!fx) return -1;
    CurveGate::Point pts[CurveGate::kMaxPoints];
    const int n = fx->Points(pts);
    int best = -1;
    float bd = 8 * 8;
    for (int p = 0; p < n; ++p) {
        const float dx = px(pts[p].x) - x, dy = py(pts[p].y) - y, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = p; }
    }
    return best;
}

void CurveGateView::Tick(double)
{
    CurveGate* fx = target();
    if (!fx) return;
    char b[64];
    std::snprintf(b, sizeof b, "%d/%d/%.3f|", drag_, hover_, fx->shownPhase.load());
    std::string sig = b;
    for (int i = 0; i < int(fx->Params().size()); ++i) sig += std::to_string(fx->Get(i)) + ",";
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void CurveGateView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    CurveGate* fx = target();
    if (!fx) return;
    // grid: 16ths of the cycle, quarters stronger; 0 / 50 / 100 %
    for (int k = 0; k <= 16; ++k) {
        const float x = std::floor(px(k / 16.f)) + .5f;
        nvgBeginPath(vg); nvgMoveTo(vg, x, kTop); nvgLineTo(vg, x, h - kBottom);
        nvgStrokeColor(vg, k % 4 == 0 ? rgb(52, 70, 58) : rgb(32, 42, 36)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    for (float y : {0.f, .5f, 1.f}) {
        const float yy = std::floor(py(y)) + .5f;
        nvgBeginPath(vg); nvgMoveTo(vg, kPad, yy); nvgLineTo(vg, w - kPad, yy); nvgStrokeColor(vg, rgb(40, 52, 45)); nvgStroke(vg);
    }
    CurveGate::Point pts[CurveGate::kMaxPoints];
    const int n = fx->Points(pts);
    const float depth = fx->Get(CurveGate::kDepth) / 100.f;
    // the curve, filled to the bottom (what Depth makes of it: dimmer)
    const int cols = std::max(2, int(w - 2 * kPad));
    nvgBeginPath(vg);
    nvgMoveTo(vg, px(0), py(0));
    for (int c = 0; c <= cols; ++c) {
        const float x = float(c) / float(cols);
        nvgLineTo(vg, px(x), py(CurveGate::Eval(pts, n, std::min(x, .99999f))));
    }
    nvgLineTo(vg, px(1), py(0));
    nvgClosePath(vg);
    nvgFillColor(vg, rgb(92, 255, 60, 40)); nvgFill(vg);
    nvgBeginPath(vg);
    for (int c = 0; c <= cols; ++c) {
        const float x = float(c) / float(cols);
        const float y = py(CurveGate::Eval(pts, n, std::min(x, .99999f)));
        c ? nvgLineTo(vg, px(x), y) : nvgMoveTo(vg, px(x), y);
    }
    nvgStrokeColor(vg, rgb(92, 255, 60)); nvgStrokeWidth(vg, 1.6f); nvgStroke(vg);
    if (depth < .999f) { // the level actually reached
        nvgBeginPath(vg);
        for (int c = 0; c <= cols; ++c) {
            const float x = float(c) / float(cols);
            const float y = py(1 - depth * (1 - CurveGate::Eval(pts, n, std::min(x, .99999f))));
            c ? nvgLineTo(vg, px(x), y) : nvgMoveTo(vg, px(x), y);
        }
        nvgStrokeColor(vg, rgb(226, 196, 110, 160)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    // points
    for (int p = 0; p < n; ++p) {
        const bool hot = p == drag_ || p == hover_;
        nvgBeginPath(vg); nvgCircle(vg, px(pts[p].x), py(pts[p].y), hot ? 5.f : 4.f);
        nvgFillColor(vg, hot ? rgb(255, 255, 255) : rgb(210, 240, 200)); nvgFill(vg);
        nvgStrokeColor(vg, rgb(20, 30, 24)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    // playhead
    const float ph = fx->shownPhase.load();
    if (ph >= 0) {
        const float x = px(ph), y = py(CurveGate::Eval(pts, n, ph));
        nvgBeginPath(vg); nvgMoveTo(vg, x, kTop); nvgLineTo(vg, x, h - kBottom); nvgStrokeColor(vg, rgb(255, 255, 255, 60)); nvgStroke(vg);
        nvgBeginPath(vg); nvgCircle(vg, x, y, 3.5f); nvgFillColor(vg, rgb(255, 200, 80)); nvgFill(vg);
    }
}

void CurveGateView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    CurveGate* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    auto toCurve = [&](bool snap) {
        float x = std::clamp((m.x - kPad) / std::max(1.f, w_ - 2 * kPad), 0.f, .999f);
        float y = std::clamp(1 - (m.y - kTop) / std::max(1.f, h_ - kTop - kBottom), 0.f, 1.f);
        if (snap) { x = std::min(.999f, std::round(x * 32) / 32); y = std::round(y * 20) / 20; }
        return CurveGate::Point{x, y, 0};
    };
    CurveGate::Point pts[CurveGate::kMaxPoints];
    int n = fx->Points(pts);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        const int hit = pointAt(m.x, m.y);
        if (button == 1) { // right: delete
            if (hit >= 0 && n > 1) {
                for (int p = hit; p + 1 < n; ++p) pts[p] = pts[p + 1];
                writePoints(*fx, pts, n - 1);
            }
            break;
        }
        if (button != 0) break;
        if (hit >= 0) { drag_ = hit; break; }
        if (n < CurveGate::kMaxPoints) { // a new point on the curve's line, where clicked
            CurveGate::Point np = toCurve(!e.GetParameter<int>("shift_key", 0));
            pts[n] = np;
            writePoints(*fx, pts, n + 1);
            n = fx->Points(pts);
            for (int p = 0; p < n; ++p)
                if (pts[p].x == np.x && pts[p].y == np.y) drag_ = p;
        }
        break;
    }
    case Rml::EventId::Drag:
        if (drag_ >= 0 && drag_ < n) {
            CurveGate::Point np = toCurve(!e.GetParameter<int>("shift_key", 0));
            const float lo = drag_ > 0 ? pts[drag_ - 1].x : 0.f, hi = drag_ + 1 < n ? pts[drag_ + 1].x : .999f;
            pts[drag_].x = std::clamp(np.x, lo, hi); // stays between its neighbours (order kept)
            pts[drag_].y = np.y;
            writePoints(*fx, pts, n);
        }
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        drag_ = -1;
        break;
    case Rml::EventId::Mousemove: {
        const int h = pointAt(m.x, m.y);
        if (h != hover_) { hover_ = h; MarkDirty(); }
        break;
    }
    case Rml::EventId::Dblclick: {
        const int hit = pointAt(m.x, m.y);
        if (hit >= 0) { pts[hit].bend = 0; writePoints(*fx, pts, n); }
        break;
    }
    case Rml::EventId::Mousescroll: { // bend the segment under the mouse
        const float x = std::clamp((m.x - kPad) / std::max(1.f, w_ - 2 * kPad), 0.f, .999f);
        int seg = n - 1;
        for (int p = 0; p < n; ++p)
            if (pts[p].x <= x) seg = p;
        const float d = e.GetParameter<float>("wheel_delta_y", 0.f);
        pts[seg].bend = std::clamp(pts[seg].bend - d * .1f, -1.f, 1.f);
        writePoints(*fx, pts, n);
        e.StopPropagation();
        break;
    }
    default: break;
    }
}

} // namespace daw
