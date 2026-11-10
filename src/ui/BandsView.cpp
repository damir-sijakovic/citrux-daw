#include "ui/BandsView.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr float kLo = -72, kHi = 0; // dB shown
}

void BandsView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<Squash*>(Audio().Fx(chain, index));
}

Squash* BandsView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void BandsView::Tick(double)
{
    if (target()) MarkDirty();
}

void BandsView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    Squash* s = target();
    if (!s) return;
    const float labelW = 54, tagW = 18, x0 = labelW, bw = w - labelW - tagW - 6, rowH = (h - 16) / 3; // room for the scale below
    auto xAt = [&](float db) { return x0 + (std::clamp(db, kLo, kHi) - kLo) / (kHi - kLo) * bw; };
    static const char* names[3] = {"H", "M", "L"};
    static const int bandOf[3] = {2, 1, 0}; // rows top to bottom: high, mid, low
    nvgFontFace(vg, kMonoFont);
    for (int row = 0; row < 3; ++row) {
        const int b = bandOf[row];
        const float y = 4 + row * rowH, bh = rowH - 6;
        // background, lift zone (blue), squash zone (red)
        nvgBeginPath(vg); nvgRect(vg, x0, y, bw, bh); nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
        nvgBeginPath(vg); nvgRect(vg, x0, y, xAt(Squash::kUpThresh) - x0, bh); nvgFillColor(vg, rgb(40, 70, 110, 90)); nvgFill(vg);
        nvgBeginPath(vg); nvgRect(vg, xAt(Squash::kDownThresh), y, x0 + bw - xAt(Squash::kDownThresh), bh);
        nvgFillColor(vg, rgb(120, 50, 40, 90)); nvgFill(vg);
        // input level (meter fall ~ 30 dB/s at 60 fps)
        const float lev = s->LevelDb(b);
        shown_[b] = std::max(lev, shown_[b] - .5f);
        const float lx = xAt(shown_[b]);
        nvgBeginPath(vg); nvgRect(vg, x0, y + bh * .3f, lx - x0, bh * .4f);
        nvgFillColor(vg, rgb(183, 222, 167, 210)); nvgFill(vg);
        // output marker: level + gain
        const float gain = s->GainDb(b), ox = xAt(shown_[b] + gain);
        if (shown_[b] > kLo) {
            nvgBeginPath(vg); nvgRect(vg, ox - 1.5f, y + 2, 3, bh - 4);
            nvgFillColor(vg, gain >= 0 ? rgb(143, 208, 255) : rgb(255, 150, 110)); nvgFill(vg);
        }
        // gain readout, band letter
        char t[16];
        std::snprintf(t, sizeof t, "%+.1f", gain);
        nvgFontSize(vg, 12); nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, std::fabs(gain) < .05f ? text3() : gain > 0 ? rgb(143, 208, 255) : rgb(255, 150, 110));
        nvgText(vg, labelW - 8, y + bh / 2, t, nullptr);
        nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE); nvgFillColor(vg, text2());
        nvgText(vg, x0 + bw + 6, y + bh / 2, names[row], nullptr);
    }
    // scale under the rows
    nvgFontSize(vg, 8); nvgFillColor(vg, text3()); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
    for (float db : {-60.f, -42.f, -24.f, -12.f, 0.f}) {
        char t[8];
        std::snprintf(t, sizeof t, "%.0f", db);
        nvgText(vg, xAt(db), h, t, nullptr);
    }
}

} // namespace daw
