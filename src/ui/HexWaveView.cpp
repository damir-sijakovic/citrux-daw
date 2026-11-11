#include "ui/HexWaveView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

void HexWaveView::Tick(double)
{
    const int ch = State().channel;
    if (!Audio().IsHexSynth(ch)) return;
    const HexParams& p = Audio().hex[ch];
    char b[96];
    std::snprintf(b, sizeof b, "%d|%g|%g|%g|%g", ch, p.Get(HexParams::kReflect), p.Get(HexParams::kPeak), p.Get(HexParams::kHalf),
                  p.Get(HexParams::kZero));
    if (sig_ != b) { sig_ = b; cycle_.clear(); MarkDirty(); }
}

void HexWaveView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = State().channel;
    if (!Audio().IsHexSynth(ch)) return;
    if (cycle_.empty()) { cycle_.resize(256); HexWavePreview(Audio().hex[ch], cycle_.data(), int(cycle_.size())); }
    float peak = .01f;
    for (float v : cycle_) peak = std::max(peak, std::fabs(v));
    const float mid = h / 2, amp = (h / 2 - 6) / std::max(1.f, peak);
    nvgStrokeWidth(vg, 1);
    for (float y : {mid - amp, mid, mid + amp}) { // +1 / 0 / -1
        nvgBeginPath(vg); nvgMoveTo(vg, 0, y); nvgLineTo(vg, w, y);
        nvgStrokeColor(vg, y == mid ? rgb(58, 77, 64) : rgb(36, 47, 41)); nvgStroke(vg);
    }
    // two cycles side by side, so the joint is visible too
    const int n = int(cycle_.size());
    nvgBeginPath(vg);
    for (int i = 0; i <= 2 * n; ++i) {
        const float x = w * i / (2.f * n), y = mid - cycle_[size_t(i % n)] * amp;
        i ? nvgLineTo(vg, x, y) : nvgMoveTo(vg, x, y);
    }
    nvgStrokeColor(vg, rgb(183, 222, 167)); nvgStrokeWidth(vg, 2); nvgStroke(vg);
    nvgBeginPath(vg); nvgMoveTo(vg, w / 2, 0); nvgLineTo(vg, w / 2, h); nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
}

} // namespace daw
