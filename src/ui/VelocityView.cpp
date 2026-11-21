#include "ui/VelocityView.h"
#include "audio/Engine.h"
#include "audio/VelocityFx.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace daw {
using namespace theme;

void VelocityView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<VelocityFx*>(Audio().Fx(chain, index));
}

VelocityFx* VelocityView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void VelocityView::Tick(double)
{
    VelocityFx* fx = target();
    if (!fx) return;
    std::string sig = fx->BlockedRecently() ? "B|" : "-|";
    for (int i = 0; i < VelocityFx::kCount; ++i) sig += std::to_string(fx->Get(i)) + ",";
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void VelocityView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    VelocityFx* fx = target();
    if (!fx) return;
    // the square graph, the light under it
    const float led = 14, size = std::min(w - 16, h - 16 - led), x0 = std::floor((w - size) / 2), y0 = 8;
    auto px = [&](float v) { return x0 + (v - 1) / 126 * size; };
    auto py = [&](float v) { return y0 + size - (v - 1) / 126 * size; };
    nvgBeginPath(vg); nvgRect(vg, x0, y0, size, size); nvgFillColor(vg, rgb(54, 62, 68)); nvgFill(vg);
    // the input outside the range: darker
    const float lo = std::round(fx->Get(VelocityFx::kLowest)), hi = std::min(127.f, lo + std::round(fx->Get(VelocityFx::kRange)));
    if (int(fx->Get(VelocityFx::kMode)) != VelocityFx::kFixed) {
        nvgBeginPath(vg);
        if (lo > 1) nvgRect(vg, x0, y0, px(lo) - x0, size);
        if (hi < 127) nvgRect(vg, px(hi), y0, x0 + size - px(hi), size);
        nvgFillColor(vg, rgb(32, 37, 41)); nvgFill(vg);
    }
    for (int k = 1; k < 8; ++k) { // grid
        const float t = float(k) / 8 * size;
        nvgBeginPath(vg); nvgMoveTo(vg, x0 + t, y0); nvgLineTo(vg, x0 + t, y0 + size); nvgMoveTo(vg, x0, y0 + t); nvgLineTo(vg, x0 + size, y0 + t);
        nvgStrokeColor(vg, rgb(70, 80, 86)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    // Random: a band around the curve, inside the output range
    const float r = fx->Get(VelocityFx::kRandom);
    const float outLo = std::round(fx->Get(VelocityFx::kOutLow)), outHi = std::round(fx->Get(VelocityFx::kOutHi));
    const float bandLo = std::min(outLo, outHi), bandHi = std::max(outLo, outHi);
    if (r > 0) {
        nvgBeginPath(vg);
        bool open = false;
        std::vector<float> top;
        for (int v = 1; v <= 127; ++v) {
            const float y = fx->Curve(v);
            if (y < 0) continue;
            const float a = std::clamp(y - r, bandLo, bandHi);
            open ? nvgLineTo(vg, px(float(v)), py(a)) : nvgMoveTo(vg, px(float(v)), py(a));
            open = true;
            top.push_back(float(v));
            top.push_back(std::clamp(y + r, bandLo, bandHi));
        }
        for (size_t i = top.size(); i >= 2; i -= 2) nvgLineTo(vg, px(top[i - 2]), py(top[i - 1]));
        nvgClosePath(vg);
        nvgFillColor(vg, rgb(170, 175, 180, 70)); nvgFill(vg);
    }
    // the curve (gated velocities: none)
    nvgBeginPath(vg);
    bool open = false;
    for (int v = 1; v <= 127; ++v) {
        const float y = fx->Curve(v);
        if (y < 0) { open = false; continue; }
        open ? nvgLineTo(vg, px(float(v)), py(y)) : nvgMoveTo(vg, px(float(v)), py(y));
        open = true;
    }
    nvgStrokeColor(vg, rgb(230, 180, 60)); nvgStrokeWidth(vg, 2); nvgStroke(vg);
    // the light: Gate dropped a note
    nvgBeginPath(vg); nvgCircle(vg, w / 2, y0 + size + 4 + led / 2, 5);
    nvgFillColor(vg, fx->BlockedRecently() ? rgb(255, 120, 40) : rgb(50, 56, 60)); nvgFill(vg);
}

} // namespace daw
