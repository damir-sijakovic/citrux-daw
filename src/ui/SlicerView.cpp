#include "ui/SlicerView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
std::string keyName(int key)
{
    static const char* n[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return std::string(n[key % 12]) + std::to_string(key / 12 - 1);
}
} // namespace

void SlicerView::Tick(double)
{
    const int ch = State().channel;
    auto set = Audio().Slices(ch);
    std::string sig = std::to_string(ch) + "|" + std::to_string(reinterpret_cast<uintptr_t>(set.get())) + "|" + std::to_string(State().slicerSel) +
                      "|" + std::to_string(int(ContentSize().x));
    if (set) // the playing slices light up
        for (size_t i = 0; i < set->starts.size(); ++i)
            sig += Audio().KeyVelocity(ch, SlicerSynth::kFirstKey + int(i)) ? '1' : '0';
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void SlicerView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = State().channel;
    auto set = Audio().Slices(ch);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 11);
    if (!set || !set->sample) {
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE); nvgFillColor(vg, rgb(77, 90, 94));
        nvgText(vg, w / 2, h / 2, "no loop: Choose... or click a WAV in the browser's Samples tab", nullptr);
        return;
    }
    const auto& s = *set->sample;
    const int cols = std::max(1, int(w));
    if (set != shown_ || cols != builtW_) {
        shown_ = set;
        builtW_ = cols;
        lo_.assign(size_t(cols), 0.f);
        hi_.assign(size_t(cols), 0.f);
        const size_t chs = size_t(s.channels);
        for (int x = 0; x < cols; ++x) {
            const size_t a = s.frames * size_t(x) / size_t(cols), e = std::max(a + 1, s.frames * size_t(x + 1) / size_t(cols));
            float mn = 0, mx = 0;
            for (size_t i = a; i < e && i < s.frames; ++i)
                for (size_t c = 0; c < chs; ++c) { const float v = s.data[i * chs + c]; mn = std::min(mn, v); mx = std::max(mx, v); }
            lo_[size_t(x)] = mn;
            hi_[size_t(x)] = mx;
        }
    }
    const float top = 14, mid = top + (h - top) / 2, amp = (h - top) / 2 - 2;
    auto xOf = [&](size_t f) { return float(double(f) / double(std::max<size_t>(1, s.frames)) * w); };
    // selected slice and the playing ones
    const int sel = State().slicerSel;
    for (size_t i = 0; i < set->starts.size(); ++i) {
        const bool playing = Audio().KeyVelocity(ch, SlicerSynth::kFirstKey + int(i)) != 0;
        if (int(i) != sel && !playing) continue;
        const float x0 = xOf(set->starts[i]), x1 = xOf(set->End(i));
        nvgBeginPath(vg); nvgRect(vg, x0, top, x1 - x0, h - top);
        nvgFillColor(vg, playing ? rgb(92, 255, 60, 50) : rgb(120, 150, 190, 90)); nvgFill(vg);
    }
    nvgBeginPath(vg); nvgMoveTo(vg, 0, mid); nvgLineTo(vg, w, mid); nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    nvgBeginPath(vg);
    for (int x = 0; x < cols; ++x) { const float y = mid - hi_[size_t(x)] * amp; x ? nvgLineTo(vg, float(x), y) : nvgMoveTo(vg, 0, y); }
    for (int x = cols - 1; x >= 0; --x) nvgLineTo(vg, float(x), mid - lo_[size_t(x)] * amp + .8f);
    nvgClosePath(vg);
    nvgFillColor(vg, rgb(220, 228, 240, 220)); nvgFill(vg);
    // slice lines (a reversed slice: an arrow at its top)
    for (size_t i = 0; i < set->starts.size(); ++i) {
        const float x = std::floor(xOf(set->starts[i])) + .5f;
        nvgBeginPath(vg); nvgMoveTo(vg, x, top); nvgLineTo(vg, x, h); nvgStrokeColor(vg, rgb(230, 40, 40)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        if (i < set->reverse.size() && set->reverse[i]) {
            nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP); nvgFillColor(vg, rgb(255, 200, 80));
            nvgText(vg, x + 2, top + 1, "REV", nullptr);
        }
    }
    // header: the slice under selection, the loop's tempo
    char b[128];
    nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP); nvgFillColor(vg, points());
    if (sel >= 0 && sel < int(set->starts.size())) {
        std::snprintf(b, sizeof b, "SLICE %d  %s", sel + 1, keyName(SlicerSynth::kFirstKey + sel).c_str());
        nvgText(vg, 4, 1, b, nullptr);
    }
    std::snprintf(b, sizeof b, "%.1f BPM  %d BEATS  %zu SLICES", set->Bpm(), set->beats, set->starts.size());
    nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP); nvgFillColor(vg, text3());
    nvgText(vg, w - 4, 1, b, nullptr);
}

void SlicerView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int ch = State().channel;
        auto set = Audio().Slices(ch);
        if (!set || !set->sample || set->starts.empty()) break;
        const Rml::Vector2f p = LocalMouse(e);
        const double f = double(std::clamp(p.x / std::max(1.f, ContentSize().x), 0.f, 1.f)) * double(set->sample->frames);
        int idx = 0;
        for (size_t i = 0; i < set->starts.size(); ++i)
            if (double(set->starts[i]) <= f) idx = int(i);
        State().slicerSel = idx;
        if (playingKey_ >= 0) Audio().NoteOff(playingCh_, playingKey_);
        playingKey_ = SlicerSynth::kFirstKey + idx;
        playingCh_ = ch;
        Audio().NoteOn(ch, playingKey_, State().velocity); // hear it
        MarkDirty();
        break;
    }
    case Rml::EventId::Mouseup:
    case Rml::EventId::Dragend:
        if (playingKey_ >= 0) { Audio().NoteOff(playingCh_, playingKey_); playingKey_ = -1; }
        break;
    default: break;
    }
}

} // namespace daw
