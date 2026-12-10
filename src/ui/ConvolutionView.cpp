#include "ui/ConvolutionView.h"
#include "AppState.h"
#include "audio/Convolution.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr float kPad = 8, kBtnW = 92, kBtnH = 18;
}

void ConvolutionView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<Convolution*>(Audio().Fx(chain, index));
    sig_.clear();
}

Convolution* ConvolutionView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

bool ConvolutionView::overButton(float x, float y) const
{
    return x >= w_ - kPad - kBtnW && x <= w_ - kPad && y >= kPad && y <= kPad + kBtnH;
}

void ConvolutionView::Tick(double)
{
    Convolution* fx = target();
    if (!fx) return;
    const std::string sig = fx->Status() + "|" + std::to_string(hot_) + "|" + std::to_string(fx->Get(Convolution::kSource)) + "|" +
                            std::to_string(fx->Get(Convolution::kLength)) + "|" + std::to_string(fx->Get(Convolution::kReverse));
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void ConvolutionView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    Convolution* fx = target();
    if (!fx) return;
    const Convolution::Shape s = fx->GetShape();
    const float top = kPad + kBtnH + 6, bottom = h - kPad, left = kPad, right = w - kPad;
    // the IR: two channels as an upper and a lower half (mono: mirrored)
    if (s.channels > 0) {
        const float mid = (top + bottom) * .5f, half = (bottom - top) * .5f;
        nvgBeginPath(vg); nvgMoveTo(vg, left, std::floor(mid) + .5f); nvgLineTo(vg, right, std::floor(mid) + .5f);
        nvgStrokeColor(vg, rgb(40, 52, 45)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        const int n = Convolution::kPeaks;
        nvgBeginPath(vg);
        for (int i = 0; i < n; ++i) {
            const float x = left + (right - left) * float(i) / float(n - 1);
            const float y = mid - s.peaks[0][size_t(i)] * half;
            i ? nvgLineTo(vg, x, y) : nvgMoveTo(vg, x, y);
        }
        for (int i = n - 1; i >= 0; --i) {
            const float x = left + (right - left) * float(i) / float(n - 1);
            const float y = mid + s.peaks[s.channels == 2 ? 1 : 0][size_t(i)] * half;
            nvgLineTo(vg, x, y);
        }
        nvgClosePath(vg);
        nvgFillColor(vg, rgb(92, 255, 60, 90)); nvgFill(vg);
        nvgStrokeColor(vg, rgb(92, 255, 60)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    // the name, the length
    char b[200];
    if (!s.error.empty()) std::snprintf(b, sizeof b, "%s", s.error.c_str());
    else if (s.channels == 0) std::snprintf(b, sizeof b, "loading...");
    else std::snprintf(b, sizeof b, "%s   %.2f s%s", s.name.c_str(), s.seconds, s.channels == 2 ? "   stereo" : "");
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 10);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, s.error.empty() ? rgb(210, 240, 200) : rgb(255, 120, 100));
    nvgSave(vg);
    nvgScissor(vg, kPad, kPad, w - 3 * kPad - kBtnW, kBtnH);
    nvgText(vg, kPad, kPad + kBtnH * .5f, b, nullptr);
    nvgRestore(vg);
    // LOAD SAMPLE
    const float bx = w - kPad - kBtnW;
    nvgBeginPath(vg); nvgRoundedRect(vg, bx, kPad, kBtnW, kBtnH, 2);
    nvgFillColor(vg, hot_ ? rgb(130, 150, 156) : rgb(86, 103, 109)); nvgFill(vg);
    nvgStrokeColor(vg, rgb(0, 0, 0)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, rgb(236, 242, 238));
    nvgText(vg, bx + kBtnW * .5f, kPad + kBtnH * .5f, "LOAD SAMPLE", nullptr);
}

void ConvolutionView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    if (!target()) return;
    const Rml::Vector2f m = LocalMouse(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousemove: {
        const bool h = overButton(m.x, m.y);
        if (h != hot_) { hot_ = h; MarkDirty(); }
        break;
    }
    case Rml::EventId::Mouseout:
        if (hot_) { hot_ = false; MarkDirty(); }
        break;
    case Rml::EventId::Mousedown:
        if (e.GetParameter<int>("button", 0) == 0 && overButton(m.x, m.y)) {
            State().chooseFxFileChain = chain_;
            State().chooseFxFileIndex = index_;
        }
        break;
    default: break;
    }
}

} // namespace daw
