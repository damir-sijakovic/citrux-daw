#include "ui/Wt2StepsView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr int N = Wt2Params::kSteps;
constexpr float kLabelH = 12;
} // namespace

void Wt2StepsView::Tick(double)
{
    const int ch = State().channel;
    std::string s = std::to_string(ch) + "|" + std::to_string(ContentSize().x) + "|" + std::to_string(ContentSize().y);
    if (Audio().IsWt2(ch)) {
        const Wt2Params& p = Audio().wt2[ch];
        s += "|" + std::to_string(int(p.Get(Wt2Params::kStepCount)));
        for (int i = 0; i < N; ++i) s += "," + std::to_string(int(p.Get(Wt2Params::kStep1 + i)));
    }
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

void Wt2StepsView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = State().channel;
    if (!Audio().IsWt2(ch)) return;
    const Wt2Params& p = Audio().wt2[ch];
    const int count = int(p.Get(Wt2Params::kStepCount)) + 2;
    const float bw = w / N, top = 4, bot = h - kLabelH, mid = (top + bot) / 2, half = (bot - top) / 2;
    nvgBeginPath(vg); nvgMoveTo(vg, 0, mid); nvgLineTo(vg, w, mid); nvgStrokeColor(vg, rgb(60, 78, 68)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
    char b[8];
    for (int i = 0; i < N; ++i) {
        const bool on = i < count;
        const float v = p.Get(Wt2Params::kStep1 + i) / 100.f, x = bw * float(i) + 2;
        if (std::fabs(v) > .001f) {
            const float y0 = v > 0 ? mid - half * v : mid, bh = half * std::fabs(v);
            nvgBeginPath(vg); nvgRect(vg, x, y0, bw - 4, bh);
            nvgFillColor(vg, on ? rgb(143, 208, 255, 220) : rgb(90, 110, 125, 110)); nvgFill(vg);
        } else {
            nvgBeginPath(vg); nvgRect(vg, x, mid - 1, bw - 4, 2); nvgFillColor(vg, on ? rgb(143, 208, 255, 160) : rgb(90, 110, 125, 90)); nvgFill(vg);
        }
        std::snprintf(b, sizeof b, "%d", i + 1);
        nvgFillColor(vg, on ? text3() : rgb(70, 80, 76)); nvgText(vg, x + (bw - 4) / 2, h - 1, b, nullptr);
    }
}

void Wt2StepsView::paint(float x, float y, bool zero)
{
    const int ch = State().channel;
    const float w = std::max(1.f, ContentSize().x), h = ContentSize().y;
    const int i = std::clamp(int(x / w * N), 0, N - 1);
    const float top = 4, bot = h - kLabelH, mid = (top + bot) / 2, half = std::max(1.f, (bot - top) / 2);
    const float v = zero ? 0.f : std::round(std::clamp((mid - y) / half, -1.f, 1.f) * 100.f);
    Audio().wt2[ch].Set(Wt2Params::kStep1 + i, v);
    State().touch();
    MarkDirty();
}

void Wt2StepsView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    if (!Audio().IsWt2(State().channel)) return;
    const Rml::Vector2f m = LocalMouse(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        if (button == 1) paint(m.x, m.y, true);
        else if (button == 0) { painting_ = true; paint(m.x, m.y, false); }
        break;
    }
    case Rml::EventId::Drag:
        if (painting_) paint(m.x, m.y, false);
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        painting_ = false;
        break;
    default: break;
    }
}

} // namespace daw
