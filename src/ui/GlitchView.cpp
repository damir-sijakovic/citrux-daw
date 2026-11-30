#include "ui/GlitchView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/GlitchFx.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <string>

namespace daw {
using namespace theme;

namespace {
constexpr float kBarH = 22, kHeadH = 16, kLabelW = 70;
struct Btn { float x, w; const char* label; };
const Btn kBtns[2] = {{kLabelW, 50, "CLEAR"}, {kLabelW + 56, 58, "RANDOM"}};
// a colour per lane
NVGcolor laneColor(int l)
{
    static const unsigned char c[GlitchFx::kLanes][3] = {{255, 150, 60}, {120, 180, 255}, {230, 90, 80}, {150, 220, 120}, {220, 200, 90}, {200, 130, 230}, {90, 210, 210}};
    return nvgRGB(c[l][0], c[l][1], c[l][2]);
}
} // namespace

void GlitchView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<GlitchFx*>(Audio().Fx(chain, index));
    MarkDirty();
}

GlitchFx* GlitchView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void GlitchView::Tick(double)
{
    GlitchFx* fx = target();
    if (!fx) return;
    std::string sig = std::to_string(fx->playing.load()) + "|" + std::to_string(fx->fired.load()) + "|" + std::to_string(hover_) + "|" + std::to_string(fx->Steps());
    for (int l = 0; l < GlitchFx::kLanes; ++l) sig += "," + std::to_string(int(fx->Get(GlitchFx::kFirstMask + l)));
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

int GlitchView::buttonAt(float x, float y) const
{
    if (y < 3 || y > 19) return -1;
    for (int b = 0; b < 2; ++b)
        if (x >= kBtns[b].x && x < kBtns[b].x + kBtns[b].w) return b;
    return -1;
}

bool GlitchView::cellAt(float x, float y, int& lane, int& step) const
{
    step = int(std::floor((x - x0_) / cw_));
    lane = int(std::floor((y - y0_) / rh_));
    return step >= 0 && step < steps_ && lane >= 0 && lane < GlitchFx::kLanes;
}

void GlitchView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    GlitchFx* fx = target();
    if (!fx) return;
    steps_ = fx->Steps();
    x0_ = kLabelW;
    y0_ = kBarH + kHeadH;
    cw_ = (w - x0_ - 6) / float(steps_);
    rh_ = std::max(10.f, (h - y0_ - 4) / GlitchFx::kLanes);
    const int play = fx->playing.load(), fired = fx->fired.load();
    // buttons
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 10);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    for (int b = 0; b < 2; ++b) {
        nvgBeginPath(vg); nvgRoundedRect(vg, kBtns[b].x, 3, kBtns[b].w, 16, 3);
        nvgFillColor(vg, hover_ == b ? rgb(78, 96, 102) : rgb(48, 60, 64)); nvgFill(vg);
        nvgStrokeColor(vg, rgb(90, 108, 114)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        nvgFillColor(vg, text());
        nvgText(vg, kBtns[b].x + kBtns[b].w / 2, 11.5f, kBtns[b].label, nullptr);
    }
    // columns: number, shading, the playing one
    for (int s = 0; s < steps_; ++s) {
        const float x = x0_ + s * cw_;
        nvgBeginPath(vg); nvgRect(vg, x + 1, kBarH, cw_ - 2, kHeadH + rh_ * GlitchFx::kLanes - 1);
        nvgFillColor(vg, s == play ? rgb(60, 92, 56) : s % 4 == 0 ? rgb(40, 47, 51) : rgb(30, 35, 38)); nvgFill(vg);
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10);
        nvgFillColor(vg, s == play ? led() : s % 4 == 0 ? text() : text3());
        if (cw_ >= 18 || s % 4 == 0 || s == play) // narrow: only the beats' numbers (and the one playing)
            nvgText(vg, x + cw_ / 2, kBarH + kHeadH / 2, std::to_string(s + 1).c_str(), nullptr);
    }
    // lanes
    for (int l = 0; l < GlitchFx::kLanes; ++l) {
        const float y = y0_ + l * rh_;
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, fired & (1 << l) ? laneColor(l) : text3());
        std::string name = GlitchFx::LaneName(l);
        for (char& c : name) c = char(std::toupper(c));
        nvgText(vg, 6, y + rh_ / 2, name.c_str(), nullptr);
        const NVGcolor col = laneColor(l);
        for (int s = 0; s < steps_; ++s) {
            if (!fx->Cell(l, s)) continue;
            const bool lit = s == play && (fired & (1 << l));
            const float x = x0_ + s * cw_;
            nvgBeginPath(vg); nvgRoundedRect(vg, x + 3, y + 2, cw_ - 6, rh_ - 4, 2);
            NVGcolor c = col;
            if (!lit) c.a = .55f;
            nvgFillColor(vg, c); nvgFill(vg);
            if (lit) { nvgStrokeColor(vg, rgb(255, 255, 255)); nvgStrokeWidth(vg, 1.5f); nvgStroke(vg); }
        }
        nvgBeginPath(vg); nvgMoveTo(vg, 4, y); nvgLineTo(vg, x0_ + steps_ * cw_, y);
        nvgStrokeColor(vg, rgb(50, 60, 64)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
}

void GlitchView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    GlitchFx* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    auto changed = [&] { State().touch(); MarkDirty(); };
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        if (e.GetParameter<int>("button", 0) != 0) break;
        if (const int b = buttonAt(m.x, m.y); b >= 0) {
            if (b == 0) fx->Clear(); else fx->Randomize();
            changed();
            break;
        }
        int l, s;
        if (!cellAt(m.x, m.y, l, s)) break;
        paint_ = !fx->Cell(l, s);
        dragLane_ = l;
        fx->SetCell(l, s, paint_);
        changed();
        break;
    }
    case Rml::EventId::Drag: { // paint across the lane
        if (dragLane_ < 0) break;
        int l, s;
        if (!cellAt(m.x, y0_ + (dragLane_ + .5f) * rh_, l, s)) break;
        if (fx->Cell(dragLane_, s) != paint_) { fx->SetCell(dragLane_, s, paint_); changed(); }
        break;
    }
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        dragLane_ = -1;
        break;
    case Rml::EventId::Mousemove: {
        const int b = buttonAt(m.x, m.y);
        if (b != hover_) { hover_ = b; MarkDirty(); }
        break;
    }
    case Rml::EventId::Mouseout:
        if (hover_ >= 0) { hover_ = -1; MarkDirty(); }
        break;
    default: break;
    }
}

} // namespace daw
