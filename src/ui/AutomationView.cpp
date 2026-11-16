#include "ui/AutomationView.h"
#include "AppState.h"
#include "Automation.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

float AutomationView::valueAt(float y) const { return std::clamp(1 - (y - kRulerH - kPad) / std::max(1.f, h_ - kRulerH - 2 * kPad - kScrollH), 0.f, 1.f); }

float AutomationView::contentW() const
{
    double end = State().song.endBeat();
    for (const AutoLane& l : State().song.automation)
        if (!l.points.empty()) end = std::max(end, l.points.back().beat);
    return float((end + 32) * ppb_);
}

void AutomationView::clampScroll() { scrollX_ = std::clamp(scrollX_, 0.f, std::max(0.f, contentW() - w_)); }

int AutomationView::pointAt(float x, float y) const
{
    const AutoLane* l = State().song.findLane(State().autoLane);
    if (!l) return -1;
    int best = -1;
    float bd = 7 * 7;
    for (size_t i = 0; i < l->points.size(); ++i) {
        const float dx = xOf(l->points[i].beat) - x, dy = yOf(l->points[i].value) - y, d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = int(i); }
    }
    return best;
}

void AutomationView::Tick(double)
{
    AppState& st = State();
    char b[96];
    std::snprintf(b, sizeof b, "%d|%d|%d|%d|%.3f|%.1f|%.1f|%.0f|%.0f", st.songRevision, st.autoLane, drag_, hover_,
                  st.songMode && Audio().Playing() ? Audio().Position() : -1.0, ppb_, scrollX_, hoverX_, hoverY_);
    if (sig_ != b) { sig_ = b; MarkDirty(); }
}

void AutomationView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    clampScroll();
    AppState& st = State();
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    // ruler + grid: bars (numbers), beats
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, kRulerH); nvgFillColor(vg, rgb(24, 30, 27)); nvgFill(vg);
    const int firstBeat = int(scrollX_ / ppb_), lastBeat = int((scrollX_ + w) / ppb_) + 1;
    const int barEvery = ppb_ * 4 < 26 ? 4 : ppb_ * 4 < 50 ? 2 : 1;
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    char buf[64];
    for (int bt = firstBeat; bt <= lastBeat; ++bt) {
        const float x = std::floor(xOf(bt)) + .5f;
        const bool bar = bt % 4 == 0;
        if (!bar && ppb_ < 6) continue;
        nvgBeginPath(vg); nvgMoveTo(vg, x, bar ? 0 : kRulerH); nvgLineTo(vg, x, h);
        nvgStrokeColor(vg, bar ? gridBar() : grid()); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        if (bar && (bt / 4) % barEvery == 0) { std::snprintf(buf, sizeof buf, "%d", bt / 4 + 1); nvgFillColor(vg, text2()); nvgText(vg, x + 3, 3, buf, nullptr); }
    }
    for (float v : {0.f, .5f, 1.f}) {
        const float y = std::floor(yOf(v)) + .5f;
        nvgBeginPath(vg); nvgMoveTo(vg, 0, y); nvgLineTo(vg, w, y); nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStroke(vg);
    }
    const double endBeat = std::max(16.0, st.song.endBeat()) + 64;
    auto lanePath = [&](const AutoLane& l) {
        nvgBeginPath(vg);
        nvgMoveTo(vg, 0, yOf(l.ValueAt(beatAt(0))));
        for (const AutoPoint& p : l.points) nvgLineTo(vg, xOf(p.beat), yOf(p.value));
        nvgLineTo(vg, std::max(w, xOf(endBeat)), yOf(l.ValueAt(1e9)));
    };
    // the other lanes, faint
    for (const AutoLane& l : st.song.automation)
        if (l.id != st.autoLane && !l.points.empty()) {
            lanePath(l);
            nvgStrokeColor(vg, rgb(150, 160, 170, 50)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
    const AutoLane* lane = st.song.findLane(st.autoLane);
    if (!lane) {
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE); nvgFillColor(vg, rgb(77, 90, 94));
        nvgText(vg, w / 2, h / 2, "no lane: Add... one above, or right-click a parameter's name in the Effects / Instrument window", nullptr);
    } else if (!lane->points.empty()) {
        const NVGcolor c = lane->on ? rgb(92, 255, 60) : rgb(140, 150, 140);
        lanePath(*lane);
        nvgLineTo(vg, std::max(w, xOf(endBeat)), yOf(0));
        nvgLineTo(vg, 0, yOf(0));
        nvgClosePath(vg);
        nvgFillColor(vg, nvgTransRGBA(c, 30)); nvgFill(vg);
        lanePath(*lane);
        nvgStrokeColor(vg, c); nvgStrokeWidth(vg, 1.6f); nvgStroke(vg);
        for (size_t i = 0; i < lane->points.size(); ++i) {
            const bool hot = int(i) == drag_ || int(i) == hover_;
            nvgBeginPath(vg); nvgCircle(vg, xOf(lane->points[i].beat), yOf(lane->points[i].value), hot ? 5.f : 4.f);
            nvgFillColor(vg, hot ? rgb(255, 255, 255) : rgb(210, 240, 200)); nvgFill(vg);
            nvgStrokeColor(vg, rgb(20, 30, 24)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
        // the value under the mouse (or of the dragged point)
        if (hoverX_ >= 0) {
            const int p = drag_ >= 0 ? drag_ : hover_;
            const double bt = p >= 0 ? lane->points[size_t(p)].beat : beatAt(hoverX_);
            const float v = p >= 0 ? lane->points[size_t(p)].value : lane->ValueAt(bt);
            std::snprintf(buf, sizeof buf, "%d.%d  %s", int(bt / 4) + 1, int(std::fmod(bt, 4)) + 1, FormatAutoValue(lane->target, v).c_str());
            nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP); nvgFillColor(vg, points());
            nvgText(vg, w - 4, kRulerH + 2, buf, nullptr);
        }
    }
    // playhead
    if (st.songMode && Audio().Playing()) {
        const float x = xOf(Audio().Position());
        nvgBeginPath(vg); nvgMoveTo(vg, x, 0); nvgLineTo(vg, x, h - kScrollH); nvgStrokeColor(vg, led()); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    // horizontal scrollbar
    const float cw = std::max(contentW(), w), tw = std::max(30.f, w * w / cw), tx = cw > w ? scrollX_ / (cw - w) * (w - tw) : 0;
    nvgBeginPath(vg); nvgRect(vg, 0, h - kScrollH, w, kScrollH); nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
    scrollThumb(vg, tx, h - kScrollH + 1, tw, kScrollH - 2, false);
}

void AutomationView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    AppState& st = State();
    AutoLane* lane = st.song.findLane(st.autoLane);
    const Rml::Vector2f m = LocalMouse(e);
    auto snapBeat = [&](double b, bool free) { return free || st.snap <= 0 ? b : std::round(b / st.snap) * st.snap; };
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        if (m.y >= h_ - kScrollH) { // the scrollbar: grab the thumb, or jump there
            const float cw = std::max(contentW(), w_), tw = std::max(30.f, w_ * w_ / cw), tx = cw > w_ ? scrollX_ / (cw - w_) * (w_ - tw) : 0;
            if ((m.x < tx || m.x > tx + tw) && w_ > tw) scrollX_ = (m.x - tw / 2) / (w_ - tw) * (cw - w_);
            clampScroll();
            scrolling_ = true;
            scrollM0_ = m.x;
            scroll0_ = scrollX_;
            MarkDirty();
            break;
        }
        if (!lane || m.y < kRulerH) break;
        const int button = e.GetParameter<int>("button", 0);
        const int hit = pointAt(m.x, m.y);
        if (button == 1) { // right: delete (a lane keeps at least one point)
            if (hit >= 0 && lane->points.size() > 1) { lane->points.erase(lane->points.begin() + hit); st.touch(); }
            break;
        }
        if (button != 0) break;
        if (hit >= 0) { drag_ = hit; break; }
        const AutoPoint np{snapBeat(beatAt(m.x), e.GetParameter<int>("shift_key", 0) != 0), valueAt(m.y)};
        auto it = std::upper_bound(lane->points.begin(), lane->points.end(), np.beat, [](double b, const AutoPoint& p) { return b < p.beat; });
        drag_ = int(it - lane->points.begin());
        lane->points.insert(it, np);
        st.touch();
        break;
    }
    case Rml::EventId::Drag:
        if (scrolling_) {
            const float cw = std::max(contentW(), w_), tw = std::max(30.f, w_ * w_ / cw);
            if (w_ > tw) scrollX_ = scroll0_ + (m.x - scrollM0_) * (cw - w_) / (w_ - tw);
            clampScroll();
            MarkDirty();
            break;
        }
        if (lane && drag_ >= 0 && drag_ < int(lane->points.size())) {
            AutoPoint& p = lane->points[size_t(drag_)];
            const double lo = drag_ > 0 ? lane->points[size_t(drag_ - 1)].beat : 0.0;
            const double hi = drag_ + 1 < int(lane->points.size()) ? lane->points[size_t(drag_ + 1)].beat : 1e9;
            p.beat = std::clamp(snapBeat(beatAt(m.x), e.GetParameter<int>("shift_key", 0) != 0), lo, hi); // keeps the order
            p.value = valueAt(m.y);
            st.touch();
        }
        hoverX_ = m.x;
        hoverY_ = m.y;
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        drag_ = -1;
        scrolling_ = false;
        break;
    case Rml::EventId::Mousemove:
        hover_ = pointAt(m.x, m.y);
        hoverX_ = m.x;
        hoverY_ = m.y;
        break;
    case Rml::EventId::Mouseout:
        hover_ = -1;
        hoverX_ = hoverY_ = -1;
        break;
    case Rml::EventId::Mousescroll: {
        const float d = e.GetParameter<float>("wheel_delta_y", 0.f);
        if (e.GetParameter<int>("ctrl_key", 0)) { // zoom around the mouse
            const double b = beatAt(m.x);
            ppb_ = std::clamp(ppb_ * (d < 0 ? 1.25f : .8f), 2.f, 160.f);
            scrollX_ = std::max(0.f, float(b * ppb_) - m.x);
        } else scrollX_ = scrollX_ + d * 60; // wheel (or Shift+wheel): left / right
        clampScroll();
        MarkDirty();
        e.StopPropagation();
        break;
    }
    default: break;
    }
}

} // namespace daw
