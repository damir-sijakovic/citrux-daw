#include "ui/SampleView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace daw {
using namespace theme;

std::shared_ptr<const SampleData> SampleView::sample() const
{
    const int ch = channel();
    if (ch < 0 || ch >= kChannels) return nullptr;
    return const_cast<SampleView*>(this)->HasAttribute("grain") ? Audio().GranularSample(ch) : Audio().ChannelSample(ch);
}

float& SampleView::rangeA() const { return const_cast<SampleView*>(this)->HasAttribute("clip") ? State().clipRangeA : State().smpRangeA; }
float& SampleView::rangeB() const { return const_cast<SampleView*>(this)->HasAttribute("clip") ? State().clipRangeB : State().smpRangeB; }

int SampleView::channel() const
{
    return const_cast<SampleView*>(this)->HasAttribute("clip") ? State().clipSel : State().channel;
}

void SampleView::Tick(double)
{
    const int ch = channel();
    if (ch < 0 || ch >= kChannels) { if (sig_ != "-") { sig_ = "-"; MarkDirty(); } return; }
    if (HasAttribute("grain")) { // Granular: the sample, Position / Spray, where the grains are now
        const GranularParams& gp = Audio().gran[ch];
        char g[128];
        std::snprintf(g, sizeof g, "%p|%g|%g|%.3f|%.3f", (const void*)sample().get(), gp.Get(GranularParams::kPosition), gp.Get(GranularParams::kSpray),
                      Audio().GranularPosition(ch), ContentSize().x);
        if (sig_ != g) { sig_ = g; MarkDirty(); }
        return;
    }
    const SamplerParams& p = Audio().sampler[ch];
    auto s = Audio().ChannelSample(ch);
    AppState& st = State();
    if (!HasAttribute("clip") && st.smpRangeCh != ch) { st.smpRangeA = st.smpRangeB = -1; st.smpRangeCh = ch; } // another channel: no range
    char b[96];
    std::snprintf(b, sizeof b, "%p|%g|%g|%d|%.3f|%g|%g", (const void*)s.get(), p.start.load(), p.end.load(), int(p.reverse.load()), ContentSize().x,
                  rangeA(), rangeB());
    if (HasAttribute("clip") && State().clipPlayPos >= 0) { // the progress line moves: every frame
        char q[24];
        std::snprintf(q, sizeof q, "|%.4f", State().clipPlayPos);
        std::strncat(b, q, sizeof b - std::strlen(b) - 1);
    }
    if (sig_ != b) { sig_ = b; MarkDirty(); }
}

void SampleView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = channel();
    auto s = sample();
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 11);
    if (!s) {
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE); nvgFillColor(vg, rgb(77, 90, 94));
        nvgText(vg, w / 2, h / 2, HasAttribute("clip") ? "select an audio clip above" : HasAttribute("grain") ? "no sample: Choose... or click one in the browser" : "no sample", nullptr);
        return;
    }
    const int cols = std::max(1, int(w));
    if (s != shown_ || cols != builtW_) { // min/max envelope per column (both channels)
        shown_ = s;
        builtW_ = cols;
        lo_.assign(size_t(cols), 0.f);
        hi_.assign(size_t(cols), 0.f);
        const size_t frames = s->frames, chs = size_t(s->channels);
        for (int x = 0; x < cols; ++x) {
            const size_t a = frames * size_t(x) / size_t(cols), e = std::max(a + 1, frames * size_t(x + 1) / size_t(cols));
            float mn = 0, mx = 0;
            for (size_t i = a; i < e && i < frames; ++i)
                for (size_t c = 0; c < chs; ++c) { const float v = s->data[i * chs + c]; mn = std::min(mn, v); mx = std::max(mx, v); }
            lo_[size_t(x)] = mn;
            hi_[size_t(x)] = mx;
        }
    }
    const float mid = h / 2, amp = h / 2 - 2;
    nvgBeginPath(vg); nvgMoveTo(vg, 0, mid); nvgLineTo(vg, w, mid); nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    nvgBeginPath(vg);
    for (int x = 0; x < cols; ++x) { const float y = mid - hi_[size_t(x)] * amp; x ? nvgLineTo(vg, float(x), y) : nvgMoveTo(vg, 0, y); }
    for (int x = cols - 1; x >= 0; --x) nvgLineTo(vg, float(x), mid - lo_[size_t(x)] * amp + .8f);
    nvgClosePath(vg);
    nvgFillColor(vg, rgb(143, 208, 255, 220)); nvgFill(vg);

    if (const_cast<SampleView*>(this)->HasAttribute("grain")) { // Granular: the Spray area, Position, the grains now
        const GranularParams& gp = Audio().gran[ch];
        const float pos = gp.Get(GranularParams::kPosition) / 100.f;
        const float spray = float(gp.Get(GranularParams::kSpray) / 1000.0 / std::max(1e-3, s->Seconds()));
        const float x = pos * w, sw = std::min(w, spray * w);
        nvgBeginPath(vg); nvgRect(vg, x - sw, 0, 2 * sw, h); nvgFillColor(vg, rgb(255, 200, 90, 50)); nvgFill(vg);
        nvgBeginPath(vg); nvgMoveTo(vg, x, 0); nvgLineTo(vg, x, h); nvgStrokeColor(vg, rgb(255, 180, 60)); nvgStrokeWidth(vg, 2); nvgStroke(vg);
        const float now = Audio().GranularPosition(ch);
        if (now >= 0) { nvgBeginPath(vg); nvgMoveTo(vg, now * w, 0); nvgLineTo(vg, now * w, h); nvgStrokeColor(vg, rgb(255, 255, 255, 200)); nvgStrokeWidth(vg, 1); nvgStroke(vg); }
        char g[96];
        std::snprintf(g, sizeof g, "%.3f s   position %.0f%%", s->Seconds(), pos * 100);
        nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP); nvgFillColor(vg, text3());
        nvgText(vg, w - 6, 2, g, nullptr);
        return;
    }
    // trimmed parts, markers
    const SamplerParams& p = Audio().sampler[ch];
    const float xs = p.start.load() * w, xe = p.end.load() * w;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, xs, h); nvgRect(vg, xe, 0, w - xe, h); nvgFillColor(vg, rgb(0, 0, 0, 150)); nvgFill(vg);
    auto marker = [&](float x, NVGcolor c, const char* label, bool right) {
        nvgBeginPath(vg); nvgMoveTo(vg, x, 0); nvgLineTo(vg, x, h); nvgStrokeColor(vg, c); nvgStrokeWidth(vg, 1.5f); nvgStroke(vg);
        nvgBeginPath(vg); nvgRect(vg, right ? x - 9 : x, 0, 9, 9); nvgFillColor(vg, c); nvgFill(vg); // handle
        nvgFontSize(vg, 9); nvgFillColor(vg, c);
        nvgTextAlign(vg, (right ? NVG_ALIGN_RIGHT : NVG_ALIGN_LEFT) | NVG_ALIGN_BOTTOM);
        nvgText(vg, right ? x - 3 : x + 3, h - 2, label, nullptr);
    };
    marker(xs, rgb(92, 255, 60), "START", false);
    marker(xe, rgb(255, 120, 90), "END", true);
    if (rangeA() >= 0) { // the selected range
        const float a = rangeA() * w, bb = rangeB() * w;
        nvgBeginPath(vg); nvgRect(vg, a, 0, std::max(1.f, bb - a), h); nvgFillColor(vg, rgb(255, 220, 120, 60)); nvgFill(vg);
        nvgBeginPath(vg); nvgMoveTo(vg, a, 0); nvgLineTo(vg, a, h); nvgMoveTo(vg, bb, 0); nvgLineTo(vg, bb, h);
        nvgStrokeColor(vg, rgb(255, 220, 120, 200)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    if (const_cast<SampleView*>(this)->HasAttribute("clip") && State().clipPlayPos >= 0) { // ▶: where it plays now
        const float x = State().clipPlayPos * w;
        nvgBeginPath(vg); nvgMoveTo(vg, x, 0); nvgLineTo(vg, x, h);
        nvgStrokeColor(vg, rgb(255, 255, 255, 230)); nvgStrokeWidth(vg, 1.5f); nvgStroke(vg);
    }
    char b[96];
    if (rangeA() >= 0)
        std::snprintf(b, sizeof b, "selected %.3f s of %.3f s", (rangeB() - rangeA()) * s->Seconds(), s->Seconds());
    else std::snprintf(b, sizeof b, "%.3f s%s", s->Seconds(), p.reverse.load() ? "  REVERSE" : "");
    nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP); nvgFillColor(vg, text3());
    nvgText(vg, w - 12, 2, b, nullptr);
}

void SampleView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    const int ch = channel();
    if (ch < 0 || ch >= kChannels) return;
    if (HasAttribute("grain")) { // Granular: a click or drag sets Position
        if (!sample()) return;
        const float gx = std::clamp(LocalMouse(e).x / std::max(1.f, ContentSize().x), 0.f, 1.f);
        if (e.GetId() == Rml::EventId::Mousedown || e.GetId() == Rml::EventId::Drag) {
            Audio().gran[ch].Set(GranularParams::kPosition, gx * 100);
            State().touch();
            MarkDirty();
        }
        return;
    }
    SamplerParams& p = Audio().sampler[ch];
    if (!Audio().ChannelSample(ch)) return;
    const float w = std::max(1.f, ContentSize().x);
    const float x = LocalMouse(e).x / w;
    // a drag selects a range (a click clears it; the ☰ menu's Fade / Normalize / Delete work on it);
    // Shift + click: Start / End there (the Audio Clips window: right = Start, left = End; the Sampler: left = Start, right = End)
    AppState& st = State();
    const bool clip = HasAttribute("clip");
    const float cx = std::clamp(x, 0.f, 1.f);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown:
        if (e.GetParameter<int>("shift_key", 0)) {
            const int button = e.GetParameter<int>("button", 0);
            if (button != 0 && button != 1) break;
            const bool start = clip ? button == 1 : button == 0;
            if (start) p.start = std::clamp(cx, 0.f, p.end.load() - .001f);
            else p.end = std::clamp(cx, p.start.load() + .001f, 1.f);
            if (IsClipChannel(ch)) SyncClipPattern(ch); // its playlist clips follow the trim
            st.touch();
            MarkDirty();
            break;
        }
        if (e.GetParameter<int>("button", 0) != 0) break;
        drag_ = Drag::Range;
        range0_ = cx;
        rangeCh_ = ch;
        if (!clip) st.smpRangeCh = ch;
        rangeA() = rangeB() = -1;
        MarkDirty();
        break;
    case Rml::EventId::Drag:
        if (drag_ != Drag::Range) break;
        rangeA() = std::min(range0_, cx);
        rangeB() = std::max(range0_, cx);
        if (rangeB() - rangeA() < .002f) rangeA() = rangeB() = -1; // (not yet a range)
        MarkDirty();
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        drag_ = Drag::None;
        break;
    default: break;
    }
}

} // namespace daw
