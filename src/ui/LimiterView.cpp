#include "ui/LimiterView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/Limiter.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr float kRange = 36;              // the meters show 0 .. -36 dB
constexpr float kTop = 22, kBottom = 16;  // room for the value / labels
float toDb(float g) { return g > 1e-6f ? 20.f * std::log10(g) : -120.f; }
} // namespace

void LimiterView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<Limiter*>(Audio().Fx(chain, index));
    drag_ = -1;
}

Limiter* LimiterView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

float LimiterView::yOf(float db) const { return kTop + std::clamp(-db / kRange, 0.f, 1.f) * (h_ - kTop - kBottom); }
float LimiterView::dbAt(float y) const { return -std::clamp((y - kTop) / std::max(1.f, h_ - kTop - kBottom), 0.f, 1.f) * kRange; }

int LimiterView::zoneAt(float x) const
{
    if (x >= inX_ - 6 && x <= inX_ + inW_ + 14) return 0;
    if (x >= outX_ - 6 && x <= outX_ + outW_ + 14) return 1;
    return -1;
}

void LimiterView::Tick(double)
{
    Limiter* fx = target();
    if (!fx) return;
    char b[160];
    std::snprintf(b, sizeof b, "%.1f %.1f %.1f %.1f %.2f|%.2f %.2f %d %d", toDb(fx->inPeak[0].load()), toDb(fx->inPeak[1].load()),
                  toDb(fx->outPeak[0].load()), toDb(fx->outPeak[1].load()), fx->reduction.load(), fx->Get(Limiter::kThreshold),
                  fx->Get(Limiter::kOutput), int(fx->Get(Limiter::kMaximize)), drag_);
    if (sig_ != b) { sig_ = b; MarkDirty(); }
}

void LimiterView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    Limiter* fx = target();
    if (!fx) return;
    const float thr = fx->Get(Limiter::kThreshold), out = fx->Get(Limiter::kOutput);
    const bool maximize = fx->Get(Limiter::kMaximize) >= .5f;
    const float ceil = maximize ? out : std::min(thr, out);

    // layout: scale | Input L R + arrow | GR | Output L R + arrow
    const float barW = std::clamp(w * .045f, 8.f, 16.f), gap = 3;
    const float pairW = 2 * barW + gap;
    const float scaleW = 26;
    const float free = w - scaleW - 3 * pairW - 3 * 18;
    inX_ = scaleW + std::max(8.f, free * .2f);
    inW_ = pairW;
    grW_ = pairW;
    grX_ = inX_ + inW_ + 18 + std::max(10.f, free * .3f);
    outW_ = pairW;
    outX_ = grX_ + grW_ + std::max(10.f, free * .3f);
    const float y0 = yOf(0), y1 = yOf(-kRange);

    // the scale: lines every 6 dB across the meters, numbers on the left
    nvgFontFace(vg, kMonoFont);
    nvgFontSize(vg, 9.5f);
    nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
    char buf[32];
    for (int db = 0; db <= int(kRange); db += 6) {
        const float y = std::floor(yOf(-float(db))) + .5f;
        nvgBeginPath(vg); nvgMoveTo(vg, scaleW, y); nvgLineTo(vg, w - 4, y); nvgStrokeColor(vg, grid()); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        std::snprintf(buf, sizeof buf, "%d", -db);
        nvgFillColor(vg, text3()); nvgText(vg, scaleW - 4, y, buf, nullptr);
    }

    auto meter = [&](float x, float peak, float limitDb) { // a peak meter: green, amber over the limit line
        nvgBeginPath(vg); nvgRect(vg, x, y0, barW, y1 - y0); nvgFillColor(vg, rgb(10, 13, 14)); nvgFill(vg);
        const float db = toDb(peak);
        if (db <= -kRange) return;
        const float top = yOf(db), lim = yOf(limitDb);
        nvgBeginPath(vg); nvgRect(vg, x, std::max(top, lim), barW, y1 - std::max(top, lim)); nvgFillColor(vg, rgb(92, 220, 60)); nvgFill(vg);
        if (top < lim) { nvgBeginPath(vg); nvgRect(vg, x, top, barW, lim - top); nvgFillColor(vg, rgb(255, 196, 70)); nvgFill(vg); }
    };
    auto arrow = [&](float x, float y, NVGcolor c) { // a pointer, tip on the left
        nvgBeginPath(vg); nvgMoveTo(vg, x, y); nvgLineTo(vg, x + 10, y - 6); nvgLineTo(vg, x + 10, y + 6); nvgClosePath(vg);
        nvgFillColor(vg, c); nvgFill(vg);
    };
    auto label = [&](float cx, const char* s) {
        nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM); nvgFillColor(vg, text3());
        nvgText(vg, cx, h - 2, s, nullptr);
    };
    auto value = [&](float cx, const char* s, NVGcolor c) {
        nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP); nvgFillColor(vg, c);
        nvgText(vg, cx, 3, s, nullptr);
    };

    // Input (before the Maximize gain) with the Threshold arrow: limiting starts where it crosses
    const float inLimit = maximize ? thr : ceil;
    meter(inX_, fx->inPeak[0].load(), inLimit);
    meter(inX_ + barW + gap, fx->inPeak[1].load(), inLimit);
    const float ty = std::floor(yOf(inLimit)) + .5f;
    nvgBeginPath(vg); nvgMoveTo(vg, inX_ - 3, ty); nvgLineTo(vg, inX_ + inW_ + 3, ty);
    nvgStrokeColor(vg, rgb(255, 255, 255, 200)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    arrow(inX_ + inW_ + 3, ty, drag_ == 0 ? text() : rgb(226, 196, 110));
    std::snprintf(buf, sizeof buf, "%.1f", thr);
    value(inX_ + inW_ / 2 + 5, buf, text2());
    label(inX_ + inW_ / 2, "Threshold");

    // gain reduction: an orange bar growing down from 0
    const float gr = fx->reduction.load();
    nvgBeginPath(vg); nvgRect(vg, grX_, y0, grW_, y1 - y0); nvgFillColor(vg, rgb(10, 13, 14)); nvgFill(vg);
    if (gr < -.05f) {
        nvgBeginPath(vg); nvgRect(vg, grX_, y0, grW_, yOf(gr) - y0); nvgFillColor(vg, rgb(255, 140, 30)); nvgFill(vg);
    }
    std::snprintf(buf, sizeof buf, "%.2f", gr);
    value(grX_ + grW_ / 2, buf, rgb(255, 160, 60));
    label(grX_ + grW_ / 2, "GR");

    // Output with the ceiling
    meter(outX_, fx->outPeak[0].load(), ceil);
    meter(outX_ + barW + gap, fx->outPeak[1].load(), ceil);
    const float cy = std::floor(yOf(ceil)) + .5f;
    nvgBeginPath(vg); nvgMoveTo(vg, outX_ - 3, cy); nvgLineTo(vg, outX_ + outW_ + 3, cy);
    nvgStrokeColor(vg, rgb(255, 255, 255, 200)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    arrow(outX_ + outW_ + 3, cy, drag_ == 1 ? text() : rgb(150, 200, 255));
    std::snprintf(buf, sizeof buf, "%.1f", out);
    value(outX_ + outW_ / 2 + 5, buf, text2());
    label(outX_ + outW_ / 2, "Output");
}

void LimiterView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    Limiter* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    auto setFrom = [&](int zone) {
        float db = std::round(dbAt(m.y) * 10) / 10;
        if (zone == 0) fx->Set(Limiter::kThreshold, db);
        else fx->Set(Limiter::kOutput, db);
        State().touch();
        MarkDirty();
    };
    switch (e.GetId()) {
    case Rml::EventId::Mousedown:
        if (e.GetParameter<int>("button", 0) != 0) break;
        drag_ = zoneAt(m.x);
        if (drag_ >= 0) setFrom(drag_);
        break;
    case Rml::EventId::Drag:
        if (drag_ >= 0) setFrom(drag_);
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        drag_ = -1;
        break;
    case Rml::EventId::Dblclick: {
        const int z = zoneAt(m.x);
        const int p = z == 0 ? Limiter::kThreshold : z == 1 ? Limiter::kOutput : -1;
        if (p >= 0) { fx->Set(p, fx->Params()[size_t(p)].def); State().touch(); MarkDirty(); }
        break;
    }
    default: break;
    }
}

} // namespace daw
