#include "ui/WavetableView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

void WavetableView::Tick(double)
{
    const int ch = State().channel;
    if (!Audio().IsWavetable(ch)) return;
    const int osc = GetAttribute<int>("osc", 0) ? 1 : 0;
    const WtParams& p = Audio().wt[ch];
    const int b = osc ? WtParams::kOscB : WtParams::kOscA;
    char s[64];
    std::snprintf(s, sizeof s, "%d|%g|%g|", ch, p.Get(b + WtParams::kPos), p.Get(b + WtParams::kLevel));
    const std::string sig = s + p.table[osc];
    if (sig != sig_) {
        if (!table_ || table_->id != p.table[osc]) { // the cache has it (the engine loaded it)
            std::string err;
            table_ = WavetableGet(State().root, p.table[osc], err);
        }
        sig_ = sig;
        MarkDirty();
    }
}

void WavetableView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = State().channel;
    if (!Audio().IsWavetable(ch) || !table_ || table_->frames < 1) return;
    const int osc = GetAttribute<int>("osc", 0) ? 1 : 0;
    const WtParams& p = Audio().wt[ch];
    const int b = osc ? WtParams::kOscB : WtParams::kOscA;
    const Wavetable& t = *table_;
    const float pos = p.Get(b + WtParams::kPos) / 100.f;
    const bool muted = p.Get(b + WtParams::kLevel) <= 0;
    const int level = 3, len = t.len[level]; // 128 harmonics: smooth enough to look at
    // the stack: back (last frame) at the top right, front (first frame) at the bottom left
    const int shown = std::min(t.frames, 32);
    const float depthX = w * .22f, depthY = h * .42f;
    const float fw = w - depthX - 8, amp = (h - depthY) * .38f;
    auto frameAt = [&](float k) { return std::min(t.frames - 1, int(std::lround(k * float(t.frames - 1)))); };
    auto plot = [&](int f, float z, NVGcolor c, float width) { // z: 0 front .. 1 back
        const float x0 = 4 + depthX * z, y0 = h - 6 - amp - depthY * z;
        const float* cy = t.Cycle(f, level);
        nvgBeginPath(vg);
        for (int i = 0; i <= 128; ++i) {
            const float x = x0 + fw * float(i) / 128.f, y = y0 - cy[(i * len / 128) % len] * amp;
            i ? nvgLineTo(vg, x, y) : nvgMoveTo(vg, x, y);
        }
        nvgStrokeColor(vg, c); nvgStrokeWidth(vg, width); nvgStroke(vg);
    };
    for (int k = shown - 1; k >= 0; --k) { // back to front
        const float z = shown > 1 ? float(k) / float(shown - 1) : 0;
        NVGcolor c = rgb(70, 110, 90);
        c.a = .35f + .4f * (1 - z);
        plot(frameAt(z), z, c, 1);
    }
    plot(frameAt(pos), pos, muted ? rgb(110, 120, 115) : rgb(183, 222, 167), 2); // the current frame
    char s[48];
    std::snprintf(s, sizeof s, "%d / %d", frameAt(pos) + 1, t.frames);
    nvgFontSize(vg, 11); nvgFontFace(vg, kMonoFont); nvgFillColor(vg, rgb(120, 150, 130));
    nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP); nvgText(vg, w - 4, 3, s, nullptr);
}

} // namespace daw
