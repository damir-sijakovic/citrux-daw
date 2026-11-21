#include "ui/PatternView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/PatternFx.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
const char* const kNotes[13] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B", "C^"};
const char* const kRowNames[5] = {"NOTE", "OCT", "ACC", "SLIDE", "TIME"};
constexpr float kLabelW = 40, kBtnH = 16, kBtnRow = 22;
} // namespace

void PatternView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<PatternFx*>(Audio().Fx(chain, index));
}

PatternFx* PatternView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void PatternView::Tick(double)
{
    PatternFx* fx = target();
    if (!fx) return;
    std::string sig = std::to_string(fx->playing.load()) + "|" + std::to_string(page_) + "|" + std::to_string(hover_) + "|";
    for (int i = 0; i < PatternFx::kCount; ++i) sig += std::to_string(int(fx->Get(i) * 100)) + ",";
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void PatternView::layout(float w, int length)
{
    const float avail = w - kLabelW - 6;
    perPage_ = avail / 16 >= 20 ? 16 : 8; // narrow: 8 steps a page, the cells stay readable
    const int pages = length / perPage_;
    page_ = std::min(page_, pages - 1);
    const bool narrow = avail < 330;
    btns_.clear();
    for (int p = 0; p < pages; ++p)
        btns_.push_back({0, 0, perPage_ == 16 ? 44.f : 32.f, kBtnH, p, std::to_string(p * perPage_ + 1) + "-" + std::to_string((p + 1) * perPage_)});
    btns_.push_back({0, 0, narrow ? 30.f : 48.f, kBtnH, kBtnClear, narrow ? "CLR" : "CLEAR"});
    btns_.push_back({0, 0, narrow ? 30.f : 56.f, kBtnH, kBtnRandom, narrow ? "RND" : "RANDOM"});
    btns_.push_back({0, 0, 22, kBtnH, kBtnLeft, "<"});
    btns_.push_back({0, 0, 22, kBtnH, kBtnRight, ">"});
    // left to right; what does not fit goes on a second row
    float x = kLabelW, y = 3;
    int row = 0;
    for (size_t i = 0; i < btns_.size(); ++i) {
        Btn& b = btns_[i];
        const float gap = i && btns_[i - 1].id < kBtnClear && b.id == kBtnClear ? 10.f : 4.f;
        if (i) x += gap;
        if (x + b.w > w - 6 && row == 0) { x = kLabelW; y += kBtnRow; row = 1; }
        b.x = x;
        b.y = y;
        x += b.w;
    }
    barH_ = kBtnRow * float(row + 1);
}

int PatternView::buttonAt(float x, float y) const
{
    for (const Btn& b : btns_)
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return b.id;
    return -1;
}

bool PatternView::cellAt(float x, float y, int& step, int& row) const
{
    const int col = int(std::floor((x - x0_) / cw_));
    row = int(std::floor((y - y0_) / rh_));
    step = page_ * perPage_ + col;
    return col >= 0 && col < perPage_ && row >= 0 && row < kRows;
}

void PatternView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    PatternFx* fx = target();
    if (!fx) return;
    const int len = fx->Length();
    layout(w, len);

    // buttons
    nvgFontFace(vg, kLabelFont);
    nvgFontSize(vg, 10);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    for (const Btn& b : btns_) {
        const bool on = b.id == page_;
        nvgBeginPath(vg); nvgRoundedRect(vg, b.x, b.y, b.w, b.h, 3);
        nvgFillColor(vg, on ? rgb(70, 110, 64) : hover_ == b.id ? rgb(78, 96, 102) : rgb(48, 60, 64)); nvgFill(vg);
        nvgStrokeColor(vg, rgb(90, 108, 114)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        nvgFillColor(vg, on ? led() : text());
        nvgText(vg, b.x + b.w / 2, b.y + b.h / 2 + .5f, b.label.c_str(), nullptr);
    }

    // the grid: a header row with the step numbers, then the five rows
    x0_ = kLabelW;
    cw_ = (w - kLabelW - 6) / float(perPage_);
    const float headH = 16;
    rh_ = std::max(12.f, (h - barH_ - headH - 6) / kRows);
    y0_ = barH_ + headH;
    const int playing = fx->playing.load();
    for (int c = 0; c < perPage_; ++c) {
        const int s = page_ * perPage_ + c;
        const float x = x0_ + c * cw_;
        const bool beat = c % 4 == 0, live = s == playing;
        // column background
        nvgBeginPath(vg); nvgRect(vg, x + 1, barH_, cw_ - 2, headH + rh_ * kRows - 1);
        nvgFillColor(vg, live ? rgb(60, 92, 56) : beat ? rgb(40, 47, 51) : rgb(30, 35, 38)); nvgFill(vg);
        char num[12];
        std::snprintf(num, sizeof num, "%d", s + 1);
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10);
        nvgFillColor(vg, live ? led() : beat ? text() : text3());
        nvgText(vg, x + cw_ / 2, barH_ + headH / 2, num, nullptr);
    }
    // row lines and names
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9);
    for (int r = 0; r < kRows; ++r) {
        const float y = y0_ + r * rh_;
        nvgBeginPath(vg); nvgMoveTo(vg, 4, y); nvgLineTo(vg, x0_ + perPage_ * cw_, y);
        nvgStrokeColor(vg, rgb(58, 68, 72)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, text3());
        nvgText(vg, 6, y + rh_ / 2, kRowNames[r], nullptr);
    }
    // cells
    const NVGcolor mark = rgb(255, 150, 60);
    for (int c = 0; c < perPage_; ++c) {
        const int s = page_ * perPage_ + c;
        const PatternFx::Step st = fx->GetStep(s);
        const float x = x0_ + c * cw_, cx = x + cw_ / 2;
        const bool rest = st.time == PatternFx::kRest, tie = st.time == PatternFx::kTie;
        auto cy = [&](int r) { return y0_ + (r + .5f) * rh_; };
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        // note (dim when the step does not start a note)
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, std::min(12.f, cw_ * .55f));
        nvgFillColor(vg, rest || tie ? text3() : led());
        nvgText(vg, cx, cy(kRowNote), kNotes[st.note], nullptr);
        // octave
        if (st.octave != 1) {
            const float y = cy(kRowOct), a = std::min(5.f, cw_ * .22f);
            nvgBeginPath(vg);
            if (st.octave == 2) { nvgMoveTo(vg, cx - a, y + a * .6f); nvgLineTo(vg, cx + a, y + a * .6f); nvgLineTo(vg, cx, y - a * .8f); }
            else { nvgMoveTo(vg, cx - a, y - a * .6f); nvgLineTo(vg, cx + a, y - a * .6f); nvgLineTo(vg, cx, y + a * .8f); }
            nvgClosePath(vg); nvgFillColor(vg, rest ? text3() : text()); nvgFill(vg);
        }
        // accent, slide
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, std::min(11.f, cw_ * .5f));
        if (st.accent) { nvgFillColor(vg, rest ? text3() : mark); nvgText(vg, cx, cy(kRowAccent), "A", nullptr); }
        if (st.slide) { nvgFillColor(vg, rest ? text3() : mark); nvgText(vg, cx, cy(kRowSlide), "S", nullptr); }
        // time: note (dot), tie (ring), rest (dash)
        const float y = cy(kRowTime), rad = std::min(rh_, cw_) * .3f;
        nvgBeginPath(vg);
        if (st.time == PatternFx::kNote) { nvgCircle(vg, cx, y, rad); nvgFillColor(vg, text()); nvgFill(vg); }
        else if (tie) { nvgCircle(vg, cx, y, rad - .75f); nvgStrokeColor(vg, text()); nvgStrokeWidth(vg, 1.5f); nvgStroke(vg); }
        else { nvgRect(vg, cx - rad, y - 1, 2 * rad, 2); nvgFillColor(vg, text3()); nvgFill(vg); }
    }
}

void PatternView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    PatternFx* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    auto changed = [&] { State().touch(); MarkDirty(); };
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        if (const int b = buttonAt(m.x, m.y); b >= 0 && button == 0) {
            switch (b) {
            default: page_ = b; break; // a page
            case kBtnClear: fx->Clear(); break;
            case kBtnRandom: fx->Randomize(); break;
            case kBtnLeft: fx->Shift(-1); break;
            case kBtnRight: fx->Shift(1); break;
            }
            changed();
            break;
        }
        int s, r;
        if (!cellAt(m.x, m.y, s, r)) break;
        PatternFx::Step st = fx->GetStep(s);
        const int dir = button == 1 ? -1 : 1;
        dragRow_ = r;
        dragStep_ = s;
        switch (r) {
        case kRowNote: dragNote_ = st.note; dragY_ = m.y; break; // drag up / down
        case kRowOct: st.octave = (st.octave + dir + 3) % 3; break;
        case kRowAccent: paint_ = st.accent = !st.accent; break;
        case kRowSlide: paint_ = st.slide = !st.slide; break;
        case kRowTime: st.time = (st.time + dir + 3) % 3; break;
        }
        fx->SetStep(s, st);
        changed();
        break;
    }
    case Rml::EventId::Drag: {
        if (dragRow_ < 0) break;
        if (dragRow_ == kRowNote) { // the note of the step pressed: up = higher
            PatternFx::Step st = fx->GetStep(dragStep_);
            st.note = std::clamp(dragNote_ + int(std::lround((dragY_ - m.y) / 6)), 0, 12);
            fx->SetStep(dragStep_, st);
            changed();
        } else if (dragRow_ == kRowAccent || dragRow_ == kRowSlide) { // paint across
            int s, r;
            if (!cellAt(m.x, y0_ + (dragRow_ + .5f) * rh_, s, r)) break;
            PatternFx::Step st = fx->GetStep(s);
            (dragRow_ == kRowAccent ? st.accent : st.slide) = paint_;
            fx->SetStep(s, st);
            changed();
        }
        break;
    }
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        dragRow_ = -1;
        break;
    case Rml::EventId::Mousescroll: { // Note row: +-1
        int s, r;
        if (!cellAt(m.x, m.y, s, r) || r != kRowNote) break;
        PatternFx::Step st = fx->GetStep(s);
        st.note = std::clamp(st.note + (e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1), 0, 12);
        fx->SetStep(s, st);
        changed();
        e.StopPropagation();
        break;
    }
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
