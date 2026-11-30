#include "ui/DrumPadsView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>

namespace daw {
using namespace theme;

namespace {
constexpr float kGap = 5;
const char* const kNotes[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
std::string keyName(int k) { return std::string(kNotes[((k % 12) + 12) % 12]) + std::to_string(k / 12 - 1); }
} // namespace

int DrumPadsView::PadAtWindow(Rml::Element* target, float wx, float wy)
{
    for (Rml::Element* x = target; x; x = x->GetParentNode())
        if (auto* v = dynamic_cast<DrumPadsView*>(x)) {
            const Rml::Vector2f p = v->LocalPoint(wx, wy);
            return v->padAt(p.x, p.y);
        }
    return -1;
}

int DrumPadsView::padAt(float x, float y) const
{
    const float top = waveH(h_) + kGap;
    const float cw = (w_ - kGap) / 4, ch = (h_ - top) / 4;
    if (x < 0 || y < top || cw <= 0 || ch <= 0) return -1;
    const int c = int((x - kGap / 2) / cw), r = int((y - top) / ch);
    return c >= 0 && c < 4 && r >= 0 && r < 4 ? r * 4 + c : -1;
}

void DrumPadsView::Tick(double)
{
    const AppState& st = State();
    Engine& eng = Audio();
    const int ch = st.channel;
    if (!eng.IsDrumSampler(ch)) return;
    auto pads = eng.DrumPads(ch);
    const int start = eng.dsamp[ch].StartKey();
    std::string sig = std::to_string(ch) + "|" + std::to_string(st.drumPad) + "|" + std::to_string(start) + "|" + std::to_string(uintptr_t(pads.get())) + "|";
    for (int p = 0; p < DrumSamplerParams::kPads; ++p) sig += eng.KeyVelocity(ch, start + p) ? '1' : '0';
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void DrumPadsView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, rgb(24, 28, 30)); nvgFill(vg);
    const AppState& st = State();
    Engine& eng = Audio();
    const int ch = st.channel;
    if (!eng.IsDrumSampler(ch)) return;
    auto pads = eng.DrumPads(ch);
    const int sel = std::clamp(st.drumPad, 0, DrumSamplerParams::kPads - 1);
    const int start = eng.dsamp[ch].StartKey();

    // the selected pad's waveform (a lane per channel)
    const float wh = waveH(h);
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, wh); nvgFillColor(vg, screen()); nvgFill(vg);
    const SampleData* s = pads ? pads->pad[sel].get() : nullptr;
    if (s && s->frames > 1) {
        const int cols = std::max(1, int(w));
        if (peaksOf_ != s || peaksW_ != cols) { // the peaks again: another sample or width
            peaksOf_ = s;
            peaksW_ = cols;
            lo_.assign(size_t(cols * 2), 0.f);
            hi_.assign(size_t(cols * 2), 0.f);
            for (int c = 0; c < cols; ++c) {
                const size_t a = s->frames * size_t(c) / size_t(cols), b = std::max(a + 1, s->frames * size_t(c + 1) / size_t(cols));
                for (int k = 0; k < std::min(2, s->channels); ++k) {
                    float lo = 0, hi = 0;
                    for (size_t f = a; f < b && f < s->frames; ++f) {
                        const float v = s->data[f * size_t(s->channels) + size_t(k)];
                        lo = std::min(lo, v);
                        hi = std::max(hi, v);
                    }
                    lo_[size_t(c * 2 + k)] = lo;
                    hi_[size_t(c * 2 + k)] = hi;
                }
            }
        }
        const int lanes = std::min(2, s->channels);
        const float lh = wh / float(lanes);
        for (int k = 0; k < lanes; ++k) {
            const float mid = lh * (k + .5f), amp = lh * .46f;
            nvgBeginPath(vg);
            for (int c = 0; c < cols; ++c) {
                nvgMoveTo(vg, c + .5f, mid - hi_[size_t(c * 2 + k)] * amp);
                nvgLineTo(vg, c + .5f, mid - lo_[size_t(c * 2 + k)] * amp + .5f);
            }
            nvgStrokeColor(vg, rgb(225, 230, 228)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 10);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        char b[160];
        std::snprintf(b, sizeof b, "%d  %s   %.2f s", sel + 1, s->name.c_str(), s->Seconds());
        const float tw = nvgTextBounds(vg, 0, 0, b, nullptr, nullptr);
        nvgBeginPath(vg); nvgRoundedRect(vg, 3, 3, tw + 8, 14, 2); nvgFillColor(vg, nvgRGBA(0, 0, 0, 190)); nvgFill(vg);
        nvgFillColor(vg, led());
        nvgText(vg, 7, 5, b, nullptr);
    } else {
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 11); nvgFillColor(vg, text3());
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgText(vg, w / 2, wh / 2, "Drag a sample from the browser onto a pad", nullptr);
    }

    // the pads
    const float top = wh + kGap;
    const float cw = (w - kGap) / 4, chh = (h - top) / 4;
    for (int p = 0; p < DrumSamplerParams::kPads; ++p) {
        const int r = p / 4, c = p % 4;
        const float x = kGap / 2 + c * cw + kGap / 2, y = top + r * chh;
        const float pw = cw - kGap, ph = chh - kGap;
        const bool lit = eng.KeyVelocity(ch, start + p) > 0;
        const bool has = pads && pads->pad[p];
        NVGpaint g = nvgLinearGradient(vg, x, y, x, y + ph, lit ? rgb(196, 214, 160) : has ? rgb(168, 168, 166) : rgb(120, 122, 122),
                                       lit ? rgb(150, 176, 120) : has ? rgb(140, 140, 138) : rgb(98, 100, 100));
        nvgBeginPath(vg); nvgRoundedRect(vg, x, y, pw, ph, 3); nvgFillPaint(vg, g); nvgFill(vg);
        nvgStrokeColor(vg, rgb(60, 62, 62)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        if (p == sel) {
            nvgBeginPath(vg); nvgRoundedRect(vg, x + 1.5f, y + 1.5f, pw - 3, ph - 3, 3);
            nvgStrokeColor(vg, rgb(214, 70, 60)); nvgStrokeWidth(vg, 3); nvgStroke(vg);
        }
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 10);
        nvgFillColor(vg, rgb(40, 42, 42));
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgText(vg, x + 6, y + 5, std::to_string(p + 1).c_str(), nullptr);
        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
        nvgText(vg, x + pw - 6, y + 5, keyName(start + p).c_str(), nullptr);
        if (has) { // the sample's name, cut to the pad
            nvgSave(vg);
            nvgScissor(vg, x + 4, y, pw - 8, ph);
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFontSize(vg, 11);
            nvgFillColor(vg, rgb(28, 30, 30));
            nvgText(vg, x + pw / 2, y + ph * .62f, pads->pad[p]->name.c_str(), nullptr);
            nvgRestore(vg);
        }
    }
}

void DrumPadsView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    AppState& st = State();
    Engine& eng = Audio();
    const int ch = st.channel;
    if (!eng.IsDrumSampler(ch)) return;
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        if (e.GetParameter<int>("button", 0) != 0) break;
        const Rml::Vector2f m = LocalMouse(e);
        const int p = padAt(m.x, m.y);
        if (p < 0) break;
        st.drumPad = p;
        held_ = eng.dsamp[ch].StartKey() + p;
        eng.NoteOn(ch, held_, st.velocity);
        MarkDirty();
        break;
    }
    case Rml::EventId::Mouseup:
    case Rml::EventId::Mouseout:
        if (held_ >= 0) { eng.NoteOff(ch, held_); held_ = -1; }
        break;
    default: break;
    }
}

} // namespace daw
