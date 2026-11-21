#include "ui/PitchView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/PitchFx.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>

namespace daw {
using namespace theme;

namespace {
constexpr float kBtn = 34; // the - / + buttons
}

void PitchView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<PitchFx*>(Audio().Fx(chain, index));
}

PitchFx* PitchView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void PitchView::Tick(double)
{
    PitchFx* fx = target();
    if (!fx) return;
    const std::string sig = fx->PitchText() + "|" + std::to_string(int(fx->Get(PitchFx::kStep))) + "|" + std::to_string(hover_);
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void PitchView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    PitchFx* fx = target();
    if (!fx) return;
    const float cy = h / 2;
    auto button = [&](float x, int which, const char* label) {
        nvgBeginPath(vg); nvgRoundedRect(vg, x, cy - kBtn / 2, kBtn, kBtn, 4);
        nvgFillColor(vg, hover_ == which ? rgb(78, 96, 102) : rgb(48, 60, 64)); nvgFill(vg);
        nvgStrokeColor(vg, rgb(90, 108, 114)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 22); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, text()); nvgText(vg, x + kBtn / 2, cy + 1, label, nullptr);
    };
    button(10, -1, "-");
    button(w - 10 - kBtn, 1, "+");
    nvgFontFace(vg, kMonoFont);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFontSize(vg, std::min(30.f, h * .45f));
    nvgFillColor(vg, led());
    nvgText(vg, w / 2, cy - 6, fx->PitchText().c_str(), nullptr);
    const std::string step = "step " + std::to_string(int(fx->Get(PitchFx::kStep)) + 1) + (fx->Degrees() ? " deg" : " st");
    nvgFontSize(vg, 11);
    nvgFillColor(vg, text3());
    nvgText(vg, w / 2, cy + 18, step.c_str(), nullptr);
}

void PitchView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    PitchFx* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    const int which = m.x < 10 + kBtn + 4 ? -1 : m.x > w_ - 10 - kBtn - 4 ? 1 : 0;
    switch (e.GetId()) {
    case Rml::EventId::Mousedown:
        if (e.GetParameter<int>("button", 0) == 0 && which != 0) {
            fx->Step(which);
            State().touch();
            MarkDirty();
        }
        break;
    case Rml::EventId::Mousemove:
        if (which != hover_) { hover_ = which; MarkDirty(); }
        break;
    case Rml::EventId::Mouseout:
        hover_ = 0;
        MarkDirty();
        break;
    case Rml::EventId::Mousescroll: { // +-1
        const float d = e.GetParameter<float>("wheel_delta_y", 0.f);
        fx->Set(PitchFx::kPitch, float(fx->Amount() + (d < 0 ? 1 : -1)));
        if (fx->Degrees()) fx->Set(PitchFx::kPitch, float(fx->Amount()));
        State().touch();
        e.StopPropagation();
        break;
    }
    default: break;
    }
}

} // namespace daw
