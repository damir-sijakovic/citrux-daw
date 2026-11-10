#include "ui/GeqView.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr int kBands = 10;
constexpr float kRange = 12, kLeft = 30, kRight = 8, kTop = 22, kBottom = 12;
const char* kLabels[kBands] = {"31", "63", "125", "250", "500", "1.0K", "2.0K", "4.0K", "8.0K", "16.0K"};
} // namespace

void GeqView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    Effect* e = Audio().Fx(chain, index);
    fx_ = e && std::string(e->TypeId()) == "geq" ? e : nullptr;
    drag_ = -1;
}

Effect* GeqView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void GeqView::Tick(double)
{
    Effect* fx = target();
    if (!fx) return;
    std::string sig = std::to_string(drag_) + "/" + std::to_string(hover_);
    for (int b = 0; b < kBands; ++b) sig += "," + std::to_string(fx->Get(b));
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

float GeqView::columnX(int b) const
{
    const float span = w_ - kLeft - kRight;
    return kLeft + span * (b + .5f) / kBands;
}

int GeqView::bandAt(float x) const
{
    const float span = w_ - kLeft - kRight;
    if (x < kLeft || x > kLeft + span) return -1;
    return std::clamp(int((x - kLeft) / span * kBands), 0, kBands - 1);
}

float GeqView::valueAt(float y) const
{
    const float t = (y - kTop) / std::max(1.f, h_ - kTop - kBottom); // 0 top .. 1 bottom
    float v = kRange - std::clamp(t, 0.f, 1.f) * 2 * kRange;
    v = std::round(v * 10) / 10;           // 0.1 dB steps
    return std::fabs(v) < .3f ? 0.f : v;   // a little detent at 0
}

void GeqView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, rgb(24, 26, 28)); nvgFill(vg);
    Effect* fx = target();
    if (!fx) return;
    const float top = kTop, bottom = h - kBottom;
    auto yAt = [&](float db) { return top + (kRange - db) / (2 * kRange) * (bottom - top); };

    // guide lines (+12 / +6 / 0 / -6 / -12) and the scale
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9);
    for (int k = 0; k < 5; ++k) {
        const float db = kRange - k * kRange / 2, y = yAt(db);
        nvgBeginPath(vg); nvgMoveTo(vg, kLeft - 6, y); nvgLineTo(vg, w - kRight, y);
        nvgStrokeColor(vg, db == 0 ? rgb(70, 160, 200) : rgb(45, 110, 150)); nvgStrokeWidth(vg, db == 0 ? 2.f : 1.5f); nvgStroke(vg);
        char t[8];
        std::snprintf(t, sizeof t, "%+.0f", db);
        nvgFillColor(vg, text3()); nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgText(vg, kLeft - 9, y, db == 0 ? "0" : t, nullptr);
    }
    const float span = w - kLeft - kRight, trackW = std::clamp(span / kBands * .32f, 8.f, 18.f);
    const float knobW = std::clamp(span / kBands * .5f, 14.f, 24.f), knobH = std::clamp(knobW * 1.3f, 18.f, 30.f);
    for (int b = 0; b < kBands; ++b) {
        const float cx = columnX(b);
        // track (drawn over the guides, like a fader slot)
        nvgBeginPath(vg); nvgRoundedRect(vg, cx - trackW / 2, top - 6, trackW, bottom - top + 12, trackW / 2);
        nvgFillPaint(vg, nvgLinearGradient(vg, cx - trackW / 2, 0, cx + trackW / 2, 0, rgb(8, 9, 10), rgb(30, 32, 35)));
        nvgFill(vg);
        // label
        nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
        nvgFillColor(vg, b == hover_ || b == drag_ ? text() : text2());
        nvgText(vg, cx, 3, kLabels[b], nullptr);
        // knob: white, red while dragged
        const float v = fx->Get(b), ky = yAt(v);
        const bool hot = b == drag_;
        nvgBeginPath(vg); nvgRoundedRect(vg, cx - knobW / 2 + 1, ky - knobH / 2 + 2, knobW, knobH, 4); // shadow
        nvgFillColor(vg, rgb(0, 0, 0, 110)); nvgFill(vg);
        nvgBeginPath(vg); nvgRoundedRect(vg, cx - knobW / 2, ky - knobH / 2, knobW, knobH, 4);
        nvgFillPaint(vg, hot ? nvgLinearGradient(vg, 0, ky - knobH / 2, 0, ky + knobH / 2, rgb(240, 70, 60), rgb(150, 20, 20))
                             : nvgLinearGradient(vg, 0, ky - knobH / 2, 0, ky + knobH / 2, rgb(250, 250, 250), rgb(165, 168, 172)));
        nvgFill(vg);
        nvgBeginPath(vg); nvgMoveTo(vg, cx - knobW / 2 + 3, ky); nvgLineTo(vg, cx + knobW / 2 - 3, ky); // grip line
        nvgStrokeColor(vg, hot ? rgb(255, 200, 190) : rgb(110, 112, 116)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        if (hot || b == hover_) { // value while touched
            char t[12];
            std::snprintf(t, sizeof t, "%+.1f", v);
            nvgFontSize(vg, 10); nvgFillColor(vg, hot ? rgb(255, 150, 140) : text2());
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
            nvgText(vg, cx, h - 1, t, nullptr);
        }
    }
}

void GeqView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    Effect* fx = target();
    if (!fx) return;
    const Rml::Vector2f p = LocalMouse(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown:
        drag_ = bandAt(p.x);
        [[fallthrough]];
    case Rml::EventId::Drag:
        if (drag_ >= 0) fx->Set(drag_, valueAt(p.y));
        MarkDirty();
        break;
    case Rml::EventId::Mouseup:
    case Rml::EventId::Dragend:
        drag_ = -1;
        MarkDirty();
        break;
    case Rml::EventId::Mousemove: hover_ = bandAt(p.x); break;
    case Rml::EventId::Mouseout: hover_ = -1; break;
    case Rml::EventId::Dblclick:
        if (int b = bandAt(p.x); b >= 0) fx->Set(b, 0.f);
        break;
    case Rml::EventId::Mousescroll:
        if (int b = bandAt(p.x); b >= 0) {
            fx->Set(b, fx->Get(b) + (e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? .5f : -.5f));
            e.StopPropagation();
        }
        break;
    default: break;
    }
}

} // namespace daw
