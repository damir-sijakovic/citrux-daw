#include "ui/StepSeqView.h"
#include "AppState.h"
#include "NoteNames.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
using SF = StepSeqFx;
constexpr float kPad = 6, kGap = 6, kBtnGap = 3;
NVGcolor dim(NVGcolor c, float k) { return nvgRGBf(c.r * k, c.g * k, c.b * k); }
std::string keyName(int k) { return std::string(kPitchNames[k % 12]) + std::to_string(k / 12 - 1); }
}

void StepSeqView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<StepSeqFx*>(Audio().Fx(chain, index));
    dragRow_ = dragField_ = paint_ = -1;
    MarkDirty();
}

StepSeqFx* StepSeqView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

// The columns: Key, Rate, Steps, the grid (16 cells), Velocity, Swing, four buttons, on one line
// per lane; when that leaves the cells too small, two lines: the values and buttons, then the grid
// across the whole width.
StepSeqView::Geo StepSeqView::geo() const
{
    Geo g;
    g.top = kPad;
    g.rowH = std::max(8.f, (h_ - 2 * kPad) / float(SF::kLanes));
    const float avail = w_ - 2 * kPad;
    float wKey = 32, wRate = 38, wSteps = 22, wVel = 48, wSwing = 54, wBtn = 26;
    const float fixed = wKey + wRate + wSteps + wVel + wSwing + 5 * wBtn + 6 * kGap + 4 * kBtnGap;
    g.two = (avail - fixed) / float(SF::kMaxSteps) < 14;
    g.lineH = g.two ? g.rowH * .5f : g.rowH;
    std::fill(std::begin(g.line), std::end(g.line), 0);
    if (!g.two) {
        g.cell = std::min((avail - fixed) / float(SF::kMaxSteps), g.rowH * 1.15f);
        const float widths[kFields] = {wKey, wRate, wSteps, g.cell * SF::kMaxSteps, wVel, wSwing, wBtn, wBtn, wBtn, wBtn, wBtn};
        float x = kPad;
        for (int f = 0; f < kFields; ++f) {
            g.x[f] = x;
            g.w[f] = widths[f];
            x += widths[f] + (f >= kLeft ? kBtnGap : kGap); // the buttons closer together
        }
        return g;
    }
    // two lines: the values from the left, the buttons from the right (all a little smaller if need be)
    const float row = wKey + wRate + wSteps + wVel + wSwing + 5 * wBtn + 5 * kGap + 4 * kBtnGap;
    const float k = std::min(1.f, avail / row);
    wKey *= k; wRate *= k; wSteps *= k; wVel *= k; wSwing *= k; wBtn *= k;
    const float widths[kFields] = {wKey, wRate, wSteps, 0, wVel, wSwing, wBtn, wBtn, wBtn, wBtn, wBtn};
    float x = kPad;
    for (int f : {kKey, kRate, kSteps, kVel, kSwing}) { g.x[f] = x; g.w[f] = widths[f]; x += widths[f] + kGap * k; }
    x = w_ - kPad;
    for (int f = kClear; f >= kLeft; --f) { g.w[f] = wBtn; x -= wBtn; g.x[f] = x; x -= kBtnGap; }
    g.cell = avail / float(SF::kMaxSteps);
    g.x[kGrid] = kPad;
    g.w[kGrid] = avail;
    g.line[kGrid] = 1;
    return g;
}

StepSeqView::Hit StepSeqView::hitAt(float x, float y) const
{
    Hit h;
    const Geo g = geo();
    const int r = int((y - g.top) / g.rowH);
    if (y < g.top || r < 0 || r >= SF::kLanes) return h;
    h.row = SF::kLanes - 1 - r; // the bottom row is lane 1
    const int line = g.two && y - g.top - float(r) * g.rowH >= g.lineH ? 1 : 0;
    for (int f = 0; f < kFields; ++f)
        if (g.line[f] == line && x >= g.x[f] && x < g.x[f] + g.w[f]) {
            h.field = f;
            if (f == kGrid) h.step = std::min(int((x - g.x[f]) / g.cell), SF::kMaxSteps - 1);
        }
    return h;
}

void StepSeqView::Tick(double)
{
    StepSeqFx* fx = target();
    if (!fx) return;
    const double p = fx->shownPos.load(std::memory_order_relaxed);
    uint64_t s = uint64_t(fx->revision.load(std::memory_order_relaxed)) * 1000003 + uint64_t(p < 0 ? 0 : p * 24 + 1);
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

void StepSeqView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    StepSeqFx* fx = target();
    if (!fx) return;
    const SF::Lanes ls = fx->GetLanes();
    const double pos = fx->shownPos.load(std::memory_order_relaxed);
    const Geo g = geo();
    if (g.two != two_) { // two lines a lane need more height
        two_ = g.two;
        SetProperty("height", two_ ? "340dp" : "236dp");
    }
    nvgFontFace(vg, kLabelFont);
    for (int lane = 0; lane < SF::kLanes; ++lane) {
        const SF::Lane& l = ls[size_t(lane)];
        const NVGcolor c = points(); // every lane in the scheme's colour
        const float y = g.top + float(SF::kLanes - 1 - lane) * g.rowH, cy = y + g.lineH * .5f; // the first line's middle
        const float ch = std::max(4.f, g.lineH - 4), cy0 = cy - ch * .5f;                     // buttons, bars
        const float gy = y + float(g.line[kGrid]) * g.lineH + g.lineH * .5f;                  // the grid's middle
        const float gh = std::max(4.f, std::min(g.cell, g.lineH) - 3), gy0 = gy - gh * .5f;
        const float fs = std::clamp(g.lineH * .55f, 8.f, 13.f);
        nvgFontSize(vg, fs);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, c);
        auto text = [&](int f, const std::string& s) { nvgText(vg, g.x[f] + g.w[f] * .5f, cy, s.c_str(), nullptr); };
        text(kKey, keyName(l.key));
        text(kRate, SF::RateName(l.rate));
        text(kSteps, std::to_string(l.steps));
        // the steps; the one playing white
        const int n = std::clamp(l.steps, 1, SF::kMaxSteps);
        int now = -1;
        if (pos >= 0) {
            const long k = long(std::floor(pos / SF::RateBeats(l.rate)));
            now = int(((k % n) + n) % n);
        }
        for (int k = 0; k < n; ++k) {
            const float x = g.x[kGrid] + float(k) * g.cell + 1, cw = g.cell - 2;
            const bool beat = (k / 4) % 2 == 0; // every other group of four a little darker
            const uint8_t v = l.cell[k];
            nvgBeginPath(vg); nvgRect(vg, x, gy0, cw, gh);
            if (k == now && v) { nvgFillColor(vg, nvgRGB(250, 250, 250)); nvgFill(vg); }
            else if (v == 1) { nvgFillColor(vg, beat ? c : dim(c, .75f)); nvgFill(vg); }
            else { nvgFillColor(vg, dim(c, .12f)); nvgFill(vg); }
            nvgStrokeColor(vg, k == now ? nvgRGB(250, 250, 250) : dim(c, .8f)); nvgStrokeWidth(vg, 1.2f); nvgStroke(vg);
            if (v == 2) { // soft: a small square inside
                const float s = std::min(cw, gh) * .42f;
                nvgBeginPath(vg); nvgRect(vg, x + (cw - s) * .5f, gy - s * .5f, s, s);
                nvgFillColor(vg, k == now ? nvgRGB(250, 250, 250) : c); nvgFill(vg);
            }
        }
        // Velocity: a small bar and the value; Swing
        char t[24];
        const float bh = ch, bx = g.x[kVel] + 2;
        nvgBeginPath(vg); nvgRect(vg, bx, cy0, 3, bh); nvgFillColor(vg, dim(c, .3f)); nvgFill(vg);
        nvgBeginPath(vg); nvgRect(vg, bx, cy0 + bh * (1 - l.vel / 100), 3, bh * l.vel / 100); nvgFillColor(vg, c); nvgFill(vg);
        std::snprintf(t, sizeof t, "%.0f %%", l.vel);
        nvgFillColor(vg, c);
        nvgText(vg, g.x[kVel] + g.w[kVel] * .5f + 3, cy, t, nullptr);
        std::snprintf(t, sizeof t, "%+.0f %%", l.swing);
        nvgText(vg, g.x[kSwing] + g.w[kSwing] * .5f, cy, l.swing == 0 ? "0 %" : t, nullptr);
        // the buttons
        for (int f = kLeft; f <= kClear; ++f) {
            nvgBeginPath(vg); nvgRoundedRect(vg, g.x[f], cy0, g.w[f], ch, 3); nvgFillColor(vg, rgb(70, 76, 80)); nvgFill(vg);
            const float bxm = g.x[f] + g.w[f] * .5f;
            nvgFillColor(vg, c);
            nvgStrokeColor(vg, c);
            if (f == kLeft || f == kRight) { // an arrow
                const float d = f == kLeft ? -1.f : 1.f, a = std::min(g.w[f], ch) * .28f;
                nvgBeginPath(vg); nvgMoveTo(vg, bxm - d * a, cy); nvgLineTo(vg, bxm + d * a, cy);
                nvgMoveTo(vg, bxm + d * a * .2f, cy - a * .7f); nvgLineTo(vg, bxm + d * a, cy); nvgLineTo(vg, bxm + d * a * .2f, cy + a * .7f);
                nvgStrokeWidth(vg, 1.5f); nvgStroke(vg);
            } else if (f == kFlip) { // mirrored triangles
                const float a = std::min(g.w[f], ch) * .3f;
                nvgBeginPath(vg); nvgMoveTo(vg, bxm - 1.5f, cy - a); nvgLineTo(vg, bxm - 1.5f, cy + a); nvgLineTo(vg, bxm - 1.5f - a, cy); nvgClosePath(vg);
                nvgMoveTo(vg, bxm + 1.5f, cy - a); nvgLineTo(vg, bxm + 1.5f, cy + a); nvgLineTo(vg, bxm + 1.5f + a, cy); nvgClosePath(vg);
                nvgFill(vg);
            } else if (f == kClear) { // a cross
                const float a = std::min(g.w[f], ch) * .25f;
                nvgBeginPath(vg); nvgMoveTo(vg, bxm - a, cy - a); nvgLineTo(vg, bxm + a, cy + a);
                nvgMoveTo(vg, bxm + a, cy - a); nvgLineTo(vg, bxm - a, cy + a);
                nvgStrokeWidth(vg, 1.6f); nvgStroke(vg);
            } else { // a die
                const float s = std::min(g.w[f], ch) * .62f, x0 = bxm - s * .5f, y0 = cy - s * .5f, r = s * .1f;
                nvgBeginPath(vg); nvgRoundedRect(vg, x0, y0, s, s, 2); nvgStrokeWidth(vg, 1.2f); nvgStroke(vg);
                for (const auto& [px, py] : {std::pair{.25f, .25f}, {.75f, .25f}, {.5f, .5f}, {.25f, .75f}, {.75f, .75f}}) {
                    nvgBeginPath(vg); nvgCircle(vg, x0 + s * px, y0 + s * py, r); nvgFill(vg);
                }
            }
        }
    }
}

void StepSeqView::edit(int row, int field, float amount)
{
    StepSeqFx* fx = target();
    if (!fx || row < 0) return;
    SF::Lanes ls = fx->GetLanes();
    SF::Lane& l = ls[size_t(row)];
    switch (field) {
    case kKey: l.key += int(amount); break;
    case kRate: l.rate += int(amount); break;
    case kSteps: l.steps += int(amount); break;
    case kVel: l.vel = std::round(l.vel + amount); break;
    case kSwing: l.swing = std::round(l.swing + amount); break;
    default: return;
    }
    fx->SetLanes(ls);
    MarkDirty();
}

void StepSeqView::press(int row, int field)
{
    StepSeqFx* fx = target();
    if (!fx || row < 0) return;
    SF::Lanes ls = fx->GetLanes();
    SF::Lane& l = ls[size_t(row)];
    const int n = std::clamp(l.steps, 1, SF::kMaxSteps);
    uint8_t old[SF::kMaxSteps];
    std::copy(std::begin(l.cell), std::end(l.cell), old);
    for (int k = 0; k < n; ++k) {
        if (field == kLeft) l.cell[k] = old[(k + 1) % n];
        else if (field == kRight) l.cell[k] = old[(k + n - 1) % n];
        else if (field == kFlip) l.cell[k] = old[n - 1 - k];
        else if (field == kDice) {
            seed_ = seed_ * 1664525u + 1013904223u;
            const float r = float(seed_ >> 8) / 16777216.f;
            l.cell[k] = r < .3f ? 1 : r < .38f ? 2 : 0;
        }
    }
    if (field == kClear) std::fill(std::begin(l.cell), std::end(l.cell), uint8_t(0));
    fx->SetLanes(ls);
    State().touch();
    MarkDirty();
}

void StepSeqView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    StepSeqFx* fx = target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        const Hit h = hitAt(m.x, m.y);
        if (h.row < 0 || h.field < 0) break;
        if (h.field == kGrid) { // a step: on / off (right: soft); dragging paints the same
            SF::Lanes ls = fx->GetLanes();
            SF::Lane& l = ls[size_t(h.row)];
            if (h.step < 0 || h.step >= l.steps || button > 1) break;
            const uint8_t want = button == 1 ? 2 : 1;
            paint_ = l.cell[h.step] == want ? 0 : want;
            l.cell[h.step] = uint8_t(paint_);
            fx->SetLanes(ls);
            dragRow_ = h.row;
            dragField_ = kGrid;
        } else if (button == 0 && h.field >= kLeft) press(h.row, h.field);
        else if (button == 0) { dragRow_ = h.row; dragField_ = h.field; dragY_ = m.y; dragAcc_ = 0; }
        MarkDirty();
        break;
    }
    case Rml::EventId::Drag:
    case Rml::EventId::Mousemove: {
        if (dragRow_ < 0) break;
        if (dragField_ == kGrid) {
            const Hit h = hitAt(m.x, m.y);
            if (h.row != dragRow_ || h.field != kGrid) break;
            SF::Lanes ls = fx->GetLanes();
            SF::Lane& l = ls[size_t(h.row)];
            if (h.step < 0 || h.step >= l.steps || l.cell[h.step] == paint_) break;
            l.cell[h.step] = uint8_t(paint_);
            fx->SetLanes(ls);
            MarkDirty();
            break;
        }
        // a value: pixels per unit
        const float per = dragField_ == kKey ? 6.f : dragField_ == kRate ? 12.f : dragField_ == kSteps ? 8.f : 2.f;
        dragAcc_ += (dragY_ - m.y) / per;
        dragY_ = m.y;
        const float whole = std::trunc(dragAcc_);
        if (whole != 0) { edit(dragRow_, dragField_, whole); dragAcc_ -= whole; }
        break;
    }
    case Rml::EventId::Mouseup:
    case Rml::EventId::Dragend:
        if (dragRow_ >= 0) State().touch();
        dragRow_ = dragField_ = paint_ = -1;
        break;
    case Rml::EventId::Mousescroll: {
        const Hit h = hitAt(m.x, m.y);
        if (h.row < 0 || h.field < 0 || h.field == kGrid || h.field >= kLeft) break;
        const float d = e.GetParameter<float>("wheel_delta_y", 0.f);
        const bool shift = e.GetParameter<int>("shift_key", 0);
        const float step = h.field == kKey && shift ? 12.f : (h.field == kVel || h.field == kSwing) && shift ? 10.f : 1.f;
        edit(h.row, h.field, d < 0 ? step : d > 0 ? -step : 0);
        State().touch();
        e.StopPropagation();
        break;
    }
    case Rml::EventId::Dblclick: { // a value: its default
        const Hit h = hitAt(m.x, m.y);
        if (h.row < 0 || h.field < 0 || h.field == kGrid || h.field >= kLeft) break;
        SF::Lanes ls = fx->GetLanes();
        SF::Lane& l = ls[size_t(h.row)];
        const SF::Lane d = SF::DefaultLane(h.row);
        if (h.field == kKey) l.key = d.key;
        else if (h.field == kRate) l.rate = d.rate;
        else if (h.field == kSteps) l.steps = d.steps;
        else if (h.field == kVel) l.vel = d.vel;
        else if (h.field == kSwing) l.swing = d.swing;
        fx->SetLanes(ls);
        State().touch();
        MarkDirty();
        break;
    }
    default: break;
    }
}

} // namespace daw
