#include "ui/RecorderView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/RecorderFx.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
using RF = RecorderFx;
constexpr float kPad = 6, kBarH = 22;
// the buttons' shares of the row: REC, STOP, CLEAR, then the wide drag handle
constexpr float kShare[4] = {1, 1, 1, 2.6f};
}

void RecorderView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<RecorderFx*>(Audio().Fx(chain, index));
}

RecorderFx* RecorderView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

int RecorderView::buttonAt(float x, float y) const
{
    if (y < kPad || y > kPad + kBarH) return -1;
    float total = 0;
    for (float s : kShare) total += s;
    const float unit = (w_ - 2 * kPad) / total;
    float x0 = kPad;
    for (int i = 0; i < 4; ++i) {
        if (x >= x0 && x < x0 + kShare[i] * unit) return i;
        x0 += kShare[i] * unit;
    }
    return -1;
}

void RecorderView::Tick(double dt)
{
    time_ += dt;
    RecorderFx* fx = target();
    if (!fx) return;
    const int st = fx->GetState();
    uint64_t s = uint64_t(st) * 7 + uint64_t(fx->EventCount()) * 131 + uint64_t(fx->Position() * 64) * 17;
    if (st == RF::kArmed) s += uint64_t(time_ * 2) * 1000003; // (the blink)
    for (int i = 0; i < RF::kCount; ++i) s = s * 31 + uint64_t(fx->Get(i) * 10);
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

void RecorderView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    RecorderFx* fx = target();
    if (!fx) return;
    const int st = fx->GetState();
    // the buttons
    float total = 0;
    for (float s : kShare) total += s;
    const float unit = (w - 2 * kPad) / total;
    float x0 = kPad;
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    const bool blink = std::fmod(time_, 1.0) < .5;
    for (int i = 0; i < 4; ++i) {
        const float bw = kShare[i] * unit;
        NVGcolor bg = rgb(86, 103, 109), fg = rgb(236, 242, 238);
        const char* label = i == 0 ? (st == RF::kArmed ? "WAITING" : "REC") : i == 1 ? "STOP" : i == 2 ? "CLEAR" : "DRAG TO PIANO ROLL";
        if (i == 0 && (st == RF::kRecording || (st == RF::kArmed && blink))) { bg = rgb(220, 70, 60); fg = rgb(255, 255, 255); }
        if (i == 3) { bg = fx->EventCount() ? rgb(183, 222, 167) : rgb(60, 72, 76); fg = fx->EventCount() ? rgb(10, 12, 13) : rgb(140, 150, 156); }
        nvgBeginPath(vg); nvgRoundedRect(vg, x0 + 1, kPad, bw - 2, kBarH, 2); nvgFillColor(vg, bg); nvgFill(vg);
        if (i == 0) { // a dot
            nvgBeginPath(vg); nvgCircle(vg, x0 + 9, kPad + kBarH * .5f, 3.5f);
            nvgFillColor(vg, st == RF::kIdle ? rgb(220, 70, 60) : rgb(255, 255, 255)); nvgFill(vg);
        }
        if (i == 3) { // grip lines
            nvgStrokeColor(vg, fg); nvgStrokeWidth(vg, 1);
            for (int g = 0; g < 3; ++g) {
                nvgBeginPath(vg); nvgMoveTo(vg, x0 + 7, kPad + 7 + g * 4); nvgLineTo(vg, x0 + 15, kPad + 7 + g * 4); nvgStroke(vg);
            }
        }
        nvgFillColor(vg, fg);
        nvgText(vg, x0 + bw * .5f + (i == 0 || i == 3 ? 5 : 0), kPad + kBarH * .5f, label, nullptr);
        x0 += bw;
    }
    // the recording as a small piano roll
    const float top = kPad * 2 + kBarH, bx = kPad, bw = w - 2 * kPad, bh = h - top - kPad - 14;
    nvgBeginPath(vg); nvgRect(vg, bx, top, bw, bh); nvgFillColor(vg, rgb(24, 29, 31)); nvgFill(vg);
    const auto ev = fx->Recorded();
    int lo = 127, hi = 0;
    double end = 0;
    for (const auto& e : ev) { lo = std::min<int>(lo, e.key); hi = std::max<int>(hi, e.key); end = std::max(end, e.beat); }
    if (st == RF::kRecording) end = std::max(end, fx->Position());
    if (lo > hi) { lo = 48; hi = 72; }
    lo = std::max(0, lo - 2);
    hi = std::min(127, hi + 2);
    const double span = std::max(4.0, std::ceil(end / 4 + 1e-9) * 4); // whole bars
    const float kh = bh / float(hi - lo + 1);
    auto X = [&](double b) { return bx + float(b / span) * bw; };
    // bars and beats
    for (int b = 0; b <= int(span); ++b) {
        nvgBeginPath(vg); nvgMoveTo(vg, X(b), top); nvgLineTo(vg, X(b), top + bh);
        nvgStrokeColor(vg, b % 4 == 0 ? rgb(70, 84, 88) : rgb(38, 46, 49)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    double startAt[128];
    int velAt[128];
    std::fill(std::begin(startAt), std::end(startAt), -1.0);
    for (const auto& e : ev) {
        if (e.on) { startAt[e.key] = e.beat; velAt[e.key] = e.vel; continue; }
        if (startAt[e.key] < 0) continue;
        const float y = top + (hi - e.key) * kh;
        const float x1 = X(startAt[e.key]), x2 = std::max(X(e.beat), x1 + 2);
        nvgBeginPath(vg); nvgRect(vg, x1, y + .5f, x2 - x1, std::max(1.f, kh - 1));
        nvgFillColor(vg, rgb(120 + velAt[e.key], 200, 100 + velAt[e.key] / 2)); nvgFill(vg);
        startAt[e.key] = -1;
    }
    if (st == RF::kRecording) {
        const float px = X(fx->Position());
        nvgBeginPath(vg); nvgMoveTo(vg, px, top); nvgLineTo(vg, px, top + bh);
        nvgStrokeColor(vg, rgb(220, 70, 60)); nvgStrokeWidth(vg, 2); nvgStroke(vg);
    }
    // the line under it
    char t[96];
    const int notes = int(ev.size()) / 2;
    if (st == RF::kArmed) std::snprintf(t, sizeof t, "WAITING FOR %s", int(fx->Get(RF::kStart)) == RF::kStartSong ? "THE SONG" : "THE FIRST NOTE");
    else std::snprintf(t, sizeof t, "%d NOTES  %.1f BARS%s", notes, end / 4, ev.empty() ? "" : "  DRAG THE HANDLE ONTO THE PIANO ROLL");
    nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE); nvgFillColor(vg, text3());
    nvgText(vg, bx, h - kPad - 6, t, nullptr);
}

void RecorderView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    RecorderFx* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    if (e.GetId() != Rml::EventId::Mousedown || e.GetParameter<int>("button", 0) != 0) return;
    switch (buttonAt(m.x, m.y)) {
    case 0: fx->Record(); break;
    case 1: fx->Stop(); break;
    case 2: fx->Clear(); break;
    case 3: // the handle: the Window manager follows the drag and drops the notes
        if (fx->EventCount()) { State().noteDragChain = chain_; State().noteDragIndex = index_; }
        break;
    default: break;
    }
    MarkDirty();
}

} // namespace daw
