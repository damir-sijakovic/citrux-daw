#include "ui/WaveShaperView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/WaveShaper.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr float kPad = 10;

void writePoints(WaveShaper& fx, WaveShaper::Point* pts, int n) // sorted, into the parameters
{
    std::stable_sort(pts, pts + n, [](const WaveShaper::Point& a, const WaveShaper::Point& b) { return a.x < b.x; });
    fx.Set(WaveShaper::kCountParam, float(n));
    for (int p = 0; p < n; ++p) {
        fx.Set(WaveShaper::X(p), pts[p].x);
        fx.Set(WaveShaper::Y(p), pts[p].y);
        fx.Set(WaveShaper::Bend(p), pts[p].bend);
    }
    State().touch();
}
} // namespace

void WaveShaperView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<WaveShaper*>(Audio().Fx(chain, index));
    drag_ = hover_ = -1;
}

WaveShaper* WaveShaperView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

float WaveShaperView::px(float x) const { return kPad + x * (w_ - 2 * kPad); }
float WaveShaperView::py(float y) const { return kPad + (1 - y) * (h_ - 2 * kPad); }

int WaveShaperView::pointAt(float x, float y) const
{
    WaveShaper* fx = target();
    if (!fx) return -1;
    WaveShaper::Point pts[WaveShaper::kMaxPoints];
    const int n = fx->Points(pts);
    int best = -1;
    float bd = 8 * 8;
    for (int p = 0; p < n; ++p) {
        const float dx = px(pts[p].x) - x, dy = py(pts[p].y) - y, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = p; }
    }
    return best;
}

void WaveShaperView::Tick(double)
{
    WaveShaper* fx = target();
    if (!fx) return;
    char b[64];
    std::snprintf(b, sizeof b, "%d/%d/%.2f|", drag_, hover_, std::min(1.f, fx->shownIn.load()));
    std::string sig = b;
    for (int i = 0; i < int(fx->Params().size()); ++i) sig += std::to_string(fx->Get(i)) + ",";
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void WaveShaperView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    WaveShaper* fx = target();
    if (!fx) return;
    const bool bipolar = fx->Get(WaveShaper::kMode) >= .5f;
    // grid: eighths, the middle (bipolar: the zero lines) stronger; the straight diagonal faint
    for (int k = 0; k <= 8; ++k) {
        const bool strong = bipolar ? k == 4 : k == 0;
        const float x = std::floor(px(k / 8.f)) + .5f, y = std::floor(py(k / 8.f)) + .5f;
        const NVGcolor c = strong ? rgb(70, 92, 78) : rgb(32, 42, 36);
        nvgBeginPath(vg); nvgMoveTo(vg, x, kPad); nvgLineTo(vg, x, h - kPad); nvgStrokeColor(vg, c); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        nvgBeginPath(vg); nvgMoveTo(vg, kPad, y); nvgLineTo(vg, w - kPad, y); nvgStrokeColor(vg, c); nvgStroke(vg);
    }
    nvgBeginPath(vg); nvgMoveTo(vg, px(0), py(0)); nvgLineTo(vg, px(1), py(1));
    nvgStrokeColor(vg, rgb(90, 110, 98, 90)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9);
    nvgFillColor(vg, rgb(110, 130, 118));
    nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BOTTOM); nvgText(vg, w - kPad - 2, h - kPad - 2, "IN", nullptr);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP); nvgText(vg, kPad + 3, kPad + 2, "OUT", nullptr);
    // the input's level now: where the sound reaches on the curve
    const float in = std::min(1.f, fx->shownIn.load());
    if (in > .002f) {
        const float xs[2] = {bipolar ? .5f + in * .5f : in, bipolar ? .5f - in * .5f : -1};
        for (float x : xs) {
            if (x < 0) continue;
            const float xx = std::floor(px(x)) + .5f;
            nvgBeginPath(vg); nvgMoveTo(vg, xx, kPad); nvgLineTo(vg, xx, h - kPad);
            nvgStrokeColor(vg, rgb(255, 200, 80, 110)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
    }
    WaveShaper::Point pts[WaveShaper::kMaxPoints];
    const int n = fx->Points(pts);
    const int cols = std::max(2, int(w - 2 * kPad));
    nvgBeginPath(vg);
    for (int c = 0; c <= cols; ++c) {
        const float x = float(c) / float(cols);
        const float y = py(WaveShaper::Eval(pts, n, x));
        c ? nvgLineTo(vg, px(x), y) : nvgMoveTo(vg, px(x), y);
    }
    nvgStrokeColor(vg, rgb(92, 255, 60)); nvgStrokeWidth(vg, 1.8f); nvgStroke(vg);
    for (int p = 0; p < n; ++p) {
        const bool hot = p == drag_ || p == hover_, end = p == 0 || p == n - 1;
        nvgBeginPath(vg);
        if (end) nvgRect(vg, px(pts[p].x) - (hot ? 4.5f : 3.5f), py(pts[p].y) - (hot ? 4.5f : 3.5f), hot ? 9.f : 7.f, hot ? 9.f : 7.f);
        else nvgCircle(vg, px(pts[p].x), py(pts[p].y), hot ? 5.f : 4.f);
        nvgFillColor(vg, hot ? rgb(255, 255, 255) : rgb(210, 240, 200)); nvgFill(vg);
        nvgStrokeColor(vg, rgb(20, 30, 24)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
}

void WaveShaperView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    WaveShaper* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    auto toCurve = [&](bool snap) {
        float x = std::clamp((m.x - kPad) / std::max(1.f, w_ - 2 * kPad), 0.f, 1.f);
        float y = std::clamp(1 - (m.y - kPad) / std::max(1.f, h_ - 2 * kPad), 0.f, 1.f);
        if (snap) { x = std::round(x * 32) / 32; y = std::round(y * 32) / 32; }
        return WaveShaper::Point{x, y, 0};
    };
    WaveShaper::Point pts[WaveShaper::kMaxPoints];
    int n = fx->Points(pts);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        const int hit = pointAt(m.x, m.y);
        if (button == 1) { // right: delete (the two ends stay)
            if (hit > 0 && hit < n - 1) {
                for (int p = hit; p + 1 < n; ++p) pts[p] = pts[p + 1];
                writePoints(*fx, pts, n - 1);
            }
            break;
        }
        if (button != 0) break;
        if (hit >= 0) { drag_ = hit; break; }
        if (n < WaveShaper::kMaxPoints) { // a new point where clicked (between the ends)
            WaveShaper::Point np = toCurve(!e.GetParameter<int>("shift_key", 0));
            np.x = std::clamp(np.x, .001f, .999f);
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
            const WaveShaper::Point np = toCurve(!e.GetParameter<int>("shift_key", 0));
            if (drag_ == 0) pts[0].x = 0; // the ends: only up / down
            else if (drag_ == n - 1) pts[drag_].x = 1;
            else pts[drag_].x = std::clamp(np.x, pts[drag_ - 1].x + .001f, pts[drag_ + 1].x - .001f); // stays between its neighbours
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
        const float x = std::clamp((m.x - kPad) / std::max(1.f, w_ - 2 * kPad), 0.f, 1.f);
        int seg = 0;
        for (int p = 0; p < n - 1; ++p)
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
