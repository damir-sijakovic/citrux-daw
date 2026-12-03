#include "ui/StepsView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/ModFx.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <string>

namespace daw {
using namespace theme;

namespace {
constexpr float kPad = 6;
}

void StepsView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = Audio().Fx(chain, index);
    if (!StepsCount(fx_)) fx_ = nullptr;
    MarkDirty();
}

Effect* StepsView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void StepsView::Tick(double)
{
    Effect* fx = target();
    if (!fx) return;
    std::string sig = std::to_string(StepsPlaying(fx)) + "|" + std::to_string(StepsCount(fx));
    for (int i = 0; i < 16; ++i) sig += "," + std::to_string(int(StepsValue(fx, i) * 1000));
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void StepsView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    Effect* fx = target();
    if (!fx) return;
    const int n = StepsCount(fx), play = StepsPlaying(fx);
    const float cw = (w - 2 * kPad) / float(n), bh = h - 2 * kPad - 12;
    for (int i = 0; i < n; ++i) {
        const float x = kPad + i * cw;
        nvgBeginPath(vg); nvgRect(vg, x + 1, kPad, cw - 2, bh);
        nvgFillColor(vg, i == play ? rgb(48, 70, 44) : i % 4 == 0 ? rgb(38, 45, 49) : rgb(30, 35, 38)); nvgFill(vg);
        const float v = StepsValue(fx, i);
        nvgBeginPath(vg); nvgRect(vg, x + 3, kPad + bh * (1 - v), cw - 6, bh * v);
        nvgFillColor(vg, i == play ? rgb(255, 200, 110) : rgb(255, 160, 70)); nvgFill(vg);
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
        nvgFillColor(vg, i == play ? led() : text3());
        if (cw >= 16 || i % 4 == 0) nvgText(vg, x + cw / 2, kPad + bh + 2, std::to_string(i + 1).c_str(), nullptr);
    }
}

void StepsView::drawAt(float x, float y, bool zero)
{
    Effect* fx = target();
    if (!fx) return;
    const int n = StepsCount(fx);
    const float cw = (w_ - 2 * kPad) / float(n), bh = h_ - 2 * kPad - 12;
    const int i = int(std::floor((x - kPad) / cw));
    if (i < 0 || i >= n) return;
    const float v = zero ? 0.f : std::clamp(1 - (y - kPad) / bh, 0.f, 1.f);
    if (std::fabs(StepsValue(fx, i) - v) < 1e-4f) return;
    StepsSetValue(fx, i, v);
    State().touch();
    MarkDirty();
}

void StepsView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    const Rml::Vector2f m = LocalMouse(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown:
        dragging_ = true;
        zero_ = e.GetParameter<int>("button", 0) == 1;
        drawAt(m.x, m.y, zero_);
        break;
    case Rml::EventId::Drag:
        if (dragging_) drawAt(m.x, m.y, zero_);
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        dragging_ = false;
        break;
    default: break;
    }
}

} // namespace daw
