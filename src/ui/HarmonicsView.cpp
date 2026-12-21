#include "ui/HarmonicsView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr int N = AdditiveParams::kPartials;
static_assert(PadParams::kPartials == N, "Additive and Pad: the same bars");
constexpr float kLabelH = 12; // the partial numbers under the bars
// the selected channel's partials: Additive or Pad (the same layout: levels 0..100 % from index 0)
bool has(int ch) { return Audio().IsAdditive(ch) || Audio().IsPad(ch); }
// the set drawn: A, or B when EditB() (other: the one not drawn)
bool onB(bool other) { return HarmonicsView::EditB() != other; }
float get(int ch, int i, bool other = false)
{
    if (Audio().IsPad(ch)) return Audio().pad[ch].Get((onB(other) ? PadParams::kB1 : PadParams::kH1) + i);
    return Audio().additive[ch].Get((onB(other) ? AdditiveParams::kB1 : AdditiveParams::kH1) + i);
}
void set(int ch, int i, float v)
{
    if (Audio().IsPad(ch)) Audio().pad[ch].Set((onB(false) ? PadParams::kB1 : PadParams::kH1) + i, v);
    else Audio().additive[ch].Set((onB(false) ? AdditiveParams::kB1 : AdditiveParams::kH1) + i, v);
}
} // namespace

void HarmonicsView::Tick(double)
{
    const int ch = State().channel;
    std::string s = std::to_string(ch) + "|" + std::to_string(ContentSize().x) + "|" + std::to_string(ContentSize().y);
    if (has(ch)) {
        s += HarmonicsView::EditB() ? "B" : "A";
        for (int i = 0; i < N; ++i) s += "," + std::to_string(get(ch, i)) + "/" + std::to_string(get(ch, i, true));
    }
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

void HarmonicsView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = State().channel;
    if (!has(ch)) return;
    const float bw = w / N, top = 4, bot = h - kLabelH;
    for (int k = 1; k < 4; ++k) { // 25 / 50 / 75 % lines
        const float y = bot - (bot - top) * float(k) / 4.f;
        nvgBeginPath(vg); nvgMoveTo(vg, 0, y); nvgLineTo(vg, w, y); nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
    char b[8];
    for (int i = 0; i < N; ++i) {
        const float v = get(ch, i) / 100.f;
        const float x = bw * float(i) + 2, bh = (bot - top) * v;
        if (v > 0) {
            nvgBeginPath(vg); nvgRect(vg, x, bot - bh, bw - 4, bh);
            nvgFillPaint(vg, nvgLinearGradient(vg, 0, bot - bh, 0, bot, rgb(143, 208, 255, 230), rgb(60, 110, 150, 230))); nvgFill(vg);
        }
        if (const float o = get(ch, i, true) / 100.f; o > 0) { // the other set (Additive): an outline
            const float oh = (bot - top) * o;
            nvgBeginPath(vg); nvgRect(vg, x + .5f, bot - oh + .5f, bw - 5, oh - 1);
            nvgStrokeColor(vg, rgb(230, 180, 110, 170)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
        std::snprintf(b, sizeof b, "%d", i + 1);
        nvgFillColor(vg, text3()); nvgText(vg, x + (bw - 4) / 2, h - 1, b, nullptr);
    }
}

void HarmonicsView::paint(float x, float y)
{
    const int ch = State().channel;
    const float w = std::max(1.f, ContentSize().x), h = ContentSize().y;
    const int i = std::clamp(int(x / w * N), 0, N - 1);
    const float top = 4, bot = h - kLabelH;
    const float v = std::clamp((bot - y) / std::max(1.f, bot - top), 0.f, 1.f) * 100.f;
    set(ch, i, std::round(v));
    State().touch();
    MarkDirty();
}

void HarmonicsView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    const int ch = State().channel;
    if (!has(ch)) return;
    const Rml::Vector2f m = LocalMouse(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        if (button == 1) { // right-click: that partial off
            const int i = std::clamp(int(m.x / std::max(1.f, ContentSize().x) * N), 0, N - 1);
            set(ch, i, 0);
            State().touch();
            MarkDirty();
        } else if (button == 0) {
            painting_ = true;
            paint(m.x, m.y);
        }
        break;
    }
    case Rml::EventId::Drag:
        if (painting_) paint(m.x, m.y);
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        painting_ = false;
        break;
    default: break;
    }
}

} // namespace daw
