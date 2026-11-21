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
    char b[128];
    std::snprintf(b, sizeof b, "%d|%g|%g|%g|%g|%g|%g", ch, p.Get(HexParams::kReflect), p.Get(HexParams::kPeak), p.Get(HexParams::kHalf),
                  p.Get(HexParams::kZero), p.Get(HexParams::kWaveB), p.Get(HexParams::kLevelB));
    if (sig_ != b) { sig_ = b; cycle_.clear(); MarkDirty(); }
}

void HexWaveView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = State().channel;
    if (!Audio().IsHexSynth(ch)) return;
    const HexParams& hp = Audio().hex[ch];
    const bool showB = int(hp.Get(HexParams::kWaveB)) > 0 && hp.Get(HexParams::kLevelB) > 0; // B with its own wave
    if (cycle_.empty()) {
        cycle_.resize(256);
        HexWavePreview(hp, cycle_.data(), int(cycle_.size()));
        cycleB_.assign(256, 0.f);
        if (showB) HexWavePreview(hp, cycleB_.data(), int(cycleB_.size()), 1);
    }
    float peak = .01f;
    for (float v : cycle_) peak = std::max(peak, std::fabs(v));
    if (showB) for (float v : cycleB_) peak = std::max(peak, std::fabs(v));
    const float mid = h / 2, amp = (h / 2 - 6) / std::max(1.f, peak);
    nvgStrokeWidth(vg, 1);
    for (float y : {mid - amp, mid, mid + amp}) { // +1 / 0 / -1
        nvgBeginPath(vg); nvgMoveTo(vg, 0, y); nvgLineTo(vg, w, y);
        nvgStrokeColor(vg, y == mid ? rgb(58, 77, 64) : rgb(36, 47, 41)); nvgStroke(vg);
    }
    // two cycles side by side, so the joint is visible too; B (its own wave) dimmer, behind
    const int n = int(cycle_.size());
    if (showB) {
        nvgBeginPath(vg);
        for (int i = 0; i <= 2 * n; ++i) {
            const float x = w * i / (2.f * n), y = mid - cycleB_[size_t(i % n)] * amp;
            i ? nvgLineTo(vg, x, y) : nvgMoveTo(vg, x, y);
        }
        nvgStrokeColor(vg, rgb(96, 128, 112)); nvgStrokeWidth(vg, 1.5f); nvgStroke(vg);
    }
    nvgBeginPath(vg);
    for (int i = 0; i <= 2 * n; ++i) {
        const float x = w * i / (2.f * n), y = mid - cycle_[size_t(i % n)] * amp;
        i ? nvgLineTo(vg, x, y) : nvgMoveTo(vg, x, y);
    }
    nvgStrokeColor(vg, rgb(183, 222, 167)); nvgStrokeWidth(vg, 2); nvgStroke(vg);
    nvgBeginPath(vg); nvgMoveTo(vg, w / 2, 0); nvgLineTo(vg, w / 2, h); nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
}

} // namespace daw
