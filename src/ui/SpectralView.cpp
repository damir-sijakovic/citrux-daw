#include "ui/SpectralView.h"
#include "audio/Effects.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

void SpectralView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    Effect* e = Audio().Fx(chain, index);
    fx_ = e && std::string(e->TypeId()) == "spectral" ? e : nullptr;
    sig_.clear();
}

Effect* SpectralView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void SpectralView::Tick(double)
{
    Effect* fx = target();
    if (!fx) return;
    char b[64];
    std::snprintf(b, sizeof b, "%g|%g", fx->Get(0), fx->Get(1));
    if (sig_ != b) { sig_ = b; MarkDirty(); }
}

void SpectralView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    Effect* fx = target();
    if (!fx) return;
    const float depth = fx->Get(0) / 100.f, width = fx->Get(1);
    SpectralKernel(width, kernel_);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    nvgFillColor(vg, rgb(92, 200, 92));
    nvgText(vg, 6, 4, "Spectral convolution matrix", nullptr);
    char b[64];
    std::snprintf(b, sizeof b, "%s  %.0f bands", depth > 0 ? "toward noise" : depth < 0 ? "toward tones" : "bypassed", width);
    nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BOTTOM);
    nvgFillColor(vg, rgb(120, 150, 130));
    nvgText(vg, w - 6, h - 4, b, nullptr);
    const float base = h * .62f, amp = h * .34f * std::fabs(depth) * (depth < 0 ? -1.f : 1.f);
    nvgBeginPath(vg); nvgMoveTo(vg, 0, base); nvgLineTo(vg, w, base);
    nvgStrokeColor(vg, rgb(36, 60, 40)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    const int n = int(kernel_.size());
    nvgBeginPath(vg);
    for (int i = 0; i < n; i += 2) {
        const float x = w * float(i) / float(n - 1), y = base - kernel_[size_t(i)] * amp;
        i ? nvgLineTo(vg, x, y) : nvgMoveTo(vg, x, y);
    }
    nvgStrokeColor(vg, rgb(92, 200, 92)); nvgStrokeWidth(vg, 2); nvgStroke(vg);
}

} // namespace daw
