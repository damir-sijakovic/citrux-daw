#include "ui/WavetableView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
// the selected channel's oscillator: Wavetable or Wavetable 2 (false: neither)
bool oscOf(int ch, int osc, float& pos, float& level, std::string& table)
{
    const Engine& eng = Audio();
    if (eng.IsWavetable(ch)) {
        const WtParams& p = eng.wt[ch];
        const int b = osc ? WtParams::kOscB : WtParams::kOscA;
        pos = p.Get(b + WtParams::kPos);
        level = p.Get(b + WtParams::kLevel);
        table = p.table[osc];
        return true;
    }
    if (eng.IsWt2(ch)) {
        const Wt2Params& p = eng.wt2[ch];
        const int b = Wt2Params::OscBase(osc);
        pos = p.Get(b + Wt2Params::kPos);
        level = p.Get(b + Wt2Params::kLevel);
        table = p.table[osc];
        return true;
    }
    return false;
}
} // namespace

void WavetableView::Tick(double)
{
    const int ch = State().channel;
    const int osc = std::clamp(GetAttribute<int>("osc", 0), 0, 2);
    float pos, level;
    std::string id;
    if (!oscOf(ch, osc, pos, level, id)) return;
    char s[64];
    std::snprintf(s, sizeof s, "%d|%g|%g|", ch, pos, level);
    const std::string sig = s + id;
    if (sig != sig_) {
        if (!table_ || table_->id != id) { // the cache has it (the engine loaded it)
            std::string err;
            table_ = WavetableGet(State().root, id, err);
        }
        sig_ = sig;
        MarkDirty();
    }
}

void WavetableView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = State().channel;
    const int osc = std::clamp(GetAttribute<int>("osc", 0), 0, 2);
    float posPct, oscLevel;
    std::string id;
    if (!oscOf(ch, osc, posPct, oscLevel, id) || !table_ || table_->frames < 1) return;
    const Wavetable& t = *table_;
    const float pos = posPct / 100.f;
    const bool muted = oscLevel <= 0;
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
