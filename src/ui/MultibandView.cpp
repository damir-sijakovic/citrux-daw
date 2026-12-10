#include "ui/MultibandView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/MultibandComp.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr float kLo = -60, kHi = 0;            // dB shown
constexpr float kTop = 18, kBottom = 34, kGap = 6; // header (GR value), footer (range, S / B)
using M = MultibandComp;
}

void MultibandView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<MultibandComp*>(Audio().Fx(chain, index));
    drag_ = -1;
}

MultibandComp* MultibandView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

int MultibandView::columnAt(float x) const
{
    const float cw = (w_ - kGap) / M::kBands;
    return std::clamp(int((x - kGap * .5f) / cw), 0, M::kBands - 1);
}

void MultibandView::Tick(double)
{
    if (target()) MarkDirty();
}

void MultibandView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    M* fx = target();
    if (!fx) return;
    const float cw = (w - kGap) / M::kBands, mh = h - kTop - kBottom;
    auto yAt = [&](float db) { return kTop + (kHi - std::clamp(db, kLo, kHi)) / (kHi - kLo) * mh; };
    const float xo[3] = {fx->Get(M::kXover1), fx->Get(M::kXover2), fx->Get(M::kXover3)};
    bool anySolo = false;
    for (int b = 0; b < M::kBands; ++b) anySolo |= fx->Get(M::P(b, M::kSolo)) >= .5f;
    nvgFontFace(vg, kMonoFont);
    for (int b = 0; b < M::kBands; ++b) {
        const float x = kGap + b * cw, bw = cw - kGap;
        const bool bypass = fx->Get(M::P(b, M::kBypass)) >= .5f, solo = fx->Get(M::P(b, M::kSolo)) >= .5f;
        const bool muted = anySolo && !solo;
        nvgBeginPath(vg); nvgRect(vg, x, kTop, bw, mh); nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
        // grid every 12 dB
        for (float db = -12; db > kLo; db -= 12) {
            const float y = std::floor(yAt(db)) + .5f;
            nvgBeginPath(vg); nvgMoveTo(vg, x, y); nvgLineTo(vg, x + bw, y); nvgStrokeColor(vg, rgb(32, 42, 36)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
        // the input level
        const float lev = fx->LevelDb(b), ly = yAt(lev);
        nvgBeginPath(vg); nvgRect(vg, x + bw * .25f, ly, bw * .5f, kTop + mh - ly);
        nvgFillColor(vg, muted || bypass ? rgb(90, 110, 98, 160) : rgb(183, 222, 167, 210)); nvgFill(vg);
        // the threshold
        const float th = fx->Get(M::P(b, M::kThresh)), ty = std::floor(yAt(th)) + .5f;
        nvgBeginPath(vg); nvgMoveTo(vg, x, ty); nvgLineTo(vg, x + bw, ty);
        nvgStrokeColor(vg, drag_ == b ? rgb(255, 255, 255) : rgb(226, 196, 110)); nvgStrokeWidth(vg, drag_ == b ? 2.f : 1.5f); nvgStroke(vg);
        // the gain reduction: red from the top
        const float gr = fx->ReductionDb(b);
        if (gr < -.05f) {
            nvgBeginPath(vg); nvgRect(vg, x + bw * .8f, kTop, bw * .15f, yAt(gr) - kTop);
            nvgFillColor(vg, rgb(255, 110, 80)); nvgFill(vg);
        }
        char t[32];
        std::snprintf(t, sizeof t, "%.1f", gr);
        nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, gr < -.05f ? rgb(255, 150, 110) : text3());
        nvgText(vg, x + bw * .5f, kTop * .5f, t, nullptr);
        // the band and its range, S / B
        auto hz = [](float f, char* o, size_t n) { if (f >= 1000) std::snprintf(o, n, "%.1fk", f / 1000); else std::snprintf(o, n, "%.0f", f); };
        char a[16], c[16];
        hz(b == 0 ? 20.f : xo[b - 1], a, sizeof a);
        hz(b == 3 ? 20000.f : xo[b], c, sizeof c);
        std::snprintf(t, sizeof t, "%s-%s", a, c);
        nvgFontSize(vg, 9); nvgFillColor(vg, text2());
        nvgText(vg, x + bw * .5f, kTop + mh + 8, t, nullptr);
        const float by = kTop + mh + 16, bs = 14;
        const char* lab[2] = {"S", "B"};
        const bool st[2] = {solo, bypass};
        for (int k = 0; k < 2; ++k) {
            const float bx = x + bw * .5f + (k ? 3.f : -3.f - bs);
            nvgBeginPath(vg); nvgRect(vg, bx, by, bs, bs);
            nvgFillColor(vg, st[k] ? (k ? rgb(255, 150, 110) : rgb(226, 196, 110)) : rgb(52, 62, 66)); nvgFill(vg);
            nvgFillColor(vg, st[k] ? rgb(10, 12, 13) : text2());
            nvgText(vg, bx + bs * .5f, by + bs * .5f, lab[k], nullptr);
        }
    }
}

void MultibandView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    M* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    const float mh = h_ - kTop - kBottom;
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        if (e.GetParameter<int>("button", 0) != 0) break;
        const int b = columnAt(m.x);
        const float by = kTop + mh + 16;
        if (m.y >= by - 2) { // S / B
            const float cw = (w_ - kGap) / M::kBands, mid = kGap + b * cw + (cw - kGap) * .5f;
            const int what = m.x < mid ? M::kSolo : M::kBypass;
            fx->Set(M::P(b, what), fx->Get(M::P(b, what)) >= .5f ? 0.f : 1.f);
            State().touch();
            MarkDirty();
        } else if (m.y >= kTop && m.y <= kTop + mh) { // the threshold: drag
            drag_ = b;
            dragY_ = m.y;
            dragTh_ = fx->Get(M::P(b, M::kThresh));
        }
        break;
    }
    case Rml::EventId::Drag:
    case Rml::EventId::Mousemove:
        if (drag_ >= 0) {
            const float per = (kHi - kLo) / std::max(1.f, mh) * (e.GetParameter<int>("shift_key", 0) ? .2f : 1.f);
            fx->Set(M::P(drag_, M::kThresh), std::round(std::clamp(dragTh_ - (m.y - dragY_) * per, kLo, kHi) * 10) / 10);
            State().touch();
        }
        break;
    case Rml::EventId::Mouseup:
    case Rml::EventId::Dragend:
        drag_ = -1;
        break;
    case Rml::EventId::Dblclick: { // a column: its threshold back to the default
        const int b = columnAt(m.x);
        if (m.y >= kTop && m.y <= kTop + mh) { fx->Set(M::P(b, M::kThresh), fx->Params()[size_t(M::P(b, M::kThresh))].def); State().touch(); }
        break;
    }
    default: break;
    }
}

} // namespace daw
