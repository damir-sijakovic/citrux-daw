#include "audio/DrumSampler.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace daw {

namespace {
constexpr int kFirstStartKey = 24; // the Starting note's choices: C1 .. C7
constexpr int kStartKeys = 73;
constexpr float kMinDb = -48;      // the Volume's bottom: silent

std::vector<const char*> startNames()
{
    static std::vector<std::string> s;
    static const char* const n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (s.empty())
        for (int k = 0; k < kStartKeys; ++k) {
            const int key = kFirstStartKey + k;
            s.push_back(std::string(n[key % 12]) + std::to_string(key / 12 - 1));
        }
    std::vector<const char*> out;
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}

ParamInfo padParam(int what, const char* name)
{
    using K = ParamInfo::Kind;
    switch (what) {
    case DrumSamplerParams::kVolume: return {name, K::Linear, kMinDb, 6, 0, "dB"};
    case DrumSamplerParams::kPitch: return {name, K::Linear, -24, 24, 0, "st"};
    case DrumSamplerParams::kPan: return {name, K::Linear, -100, 100, 0, "%"};
    case DrumSamplerParams::kHighPass: return {name, K::Log, 20, 20000, 20, "Hz"};
    default: return {name, K::Log, 20, 20000, 20000, "Hz"};
    }
}

const char* const kWhat[DrumSamplerParams::kPerPad] = {"Volume", "Pitch", "Pan", "High pass", "Low pass"};
} // namespace

const std::vector<ParamInfo>& DrumSamplerParams::Params()
{
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v;
        v.push_back({"Starting note", ParamInfo::Kind::Choice, 0, kStartKeys - 1, float(48 - kFirstStartKey), "", startNames()});
        static std::vector<std::string> names;
        for (int p = 0; p < kPads; ++p)
            for (int w = 0; w < kPerPad; ++w) names.push_back("Pad " + std::to_string(p + 1) + " " + kWhat[w]);
        for (int p = 0; p < kPads; ++p)
            for (int w = 0; w < kPerPad; ++w) v.push_back(padParam(w, names[size_t(p * kPerPad + w)].c_str()));
        return v;
    }();
    return ps;
}

const std::vector<ParamInfo>& DrumSamplerParams::PadParams()
{
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v = {Params()[kStart]};
        for (int w = 0; w < kPerPad; ++w) v.push_back(padParam(w, kWhat[w]));
        return v;
    }();
    return ps;
}

void DrumSamplerParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

void DrumSamplerParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

std::shared_ptr<const DrumPadSet> DrumSamplerSynth::SetKit(std::shared_ptr<const DrumPadSet> kit)
{
    for (Voice& v : voices_) // a pad whose sample changes stops (its old sample is freed by the caller)
        if (v.on && (!kit || kit->pad[v.pad].get() != v.smp)) v.on = false;
    std::swap(kit_, kit);
    return kit;
}

void DrumSamplerSynth::Kill()
{
    for (Voice& v : voices_) v.on = false;
}

int DrumSamplerSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.on;
    return n;
}

void DrumSamplerSynth::NoteOn(int key, float velocity, int outRate)
{
    if (!params_ || !kit_) return;
    const int pad = key - params_->StartKey();
    if (pad < 0 || pad >= DrumSamplerParams::kPads) return;
    const SampleData* s = kit_->pad[pad].get();
    if (!s || s->frames < 2) return;
    auto P = [&](int w) { return params_->Get(DrumSamplerParams::Index(pad, w)); };
    const float db = P(DrumSamplerParams::kVolume);
    if (db <= kMinDb + .01f) return; // silent
    // the same pad again: its sounding hit fades out (no click), the new one starts
    for (Voice& v : voices_)
        if (v.on && v.pad == pad && v.fadeDec == 0) v.fadeDec = 1.f / (.004f * float(outRate));
    Voice* v = nullptr;
    for (Voice& x : voices_) if (!x.on) { v = &x; break; }
    if (!v) { // all busy: the one furthest into its sample
        v = &voices_[0];
        for (Voice& x : voices_) if (x.pos / double(x.smp->frames) > v->pos / double(v->smp->frames)) v = &x;
    }
    *v = Voice{};
    v->on = true;
    v->pad = pad;
    v->smp = s;
    v->step = double(s->rate) / double(outRate) * std::exp2(P(DrumSamplerParams::kPitch) / 12.0);
    const float g = std::pow(10.f, db / 20.f) * velocity;
    const float pan = P(DrumSamplerParams::kPan) / 100.f;
    v->gl = g * std::min(1.f, 1.f - pan);
    v->gr = g * std::min(1.f, 1.f + pan);
    const float hp = P(DrumSamplerParams::kHighPass), lp = P(DrumSamplerParams::kLowPass);
    const float ny = .45f * float(outRate);
    v->hp = hp > 20.5f;
    v->lp = lp < 19900.f && lp < ny;
    if (v->hp) v->hpG = std::tan(3.14159265f * std::min(hp, ny) / float(outRate));
    if (v->lp) v->lpG = std::tan(3.14159265f * lp / float(outRate));
}

void DrumSamplerSynth::Render(float* out, int frames, int)
{
    // one TPT state-variable step: returns the low pass, sets the high pass
    auto svf = [](Svf& st, float x, float g, float k, float& hpOut) {
        const float a1 = 1.f / (1.f + g * (g + k));
        const float v3 = x - st.ic2;
        const float v1 = a1 * st.ic1 + g * a1 * v3;
        const float v2 = st.ic2 + g * v1;
        st.ic1 = 2 * v1 - st.ic1;
        st.ic2 = 2 * v2 - st.ic2;
        hpOut = x - k * v1 - v2;
        return v2;
    };
    for (Voice& v : voices_) {
        if (!v.on) continue;
        const SampleData& s = *v.smp;
        const bool stereo = s.channels > 1;
        for (int i = 0; i < frames; ++i) {
            const size_t i0 = size_t(v.pos);
            if (i0 + 1 >= s.frames) { v.on = false; break; }
            const float fr = float(v.pos - double(i0));
            float x[2];
            for (int c = 0; c < 2; ++c) {
                const int sc = stereo ? c : 0;
                const float a = s.data[i0 * size_t(s.channels) + size_t(sc)], b = s.data[(i0 + 1) * size_t(s.channels) + size_t(sc)];
                x[c] = a + (b - a) * fr;
            }
            for (int c = 0; c < 2; ++c) {
                float hpOut;
                if (v.hp) { svf(v.h[c], x[c], v.hpG, v.hpK, hpOut); x[c] = hpOut; }
                if (v.lp) x[c] = svf(v.l[c], x[c], v.lpG, v.lpK, hpOut);
            }
            if (v.fadeDec > 0) {
                v.fade -= v.fadeDec;
                if (v.fade <= 0) { v.on = false; break; }
            }
            out[2 * i] += x[0] * v.gl * v.fade;
            out[2 * i + 1] += x[1] * v.gr * v.fade;
            v.pos += v.step * tune_;
        }
    }
}

} // namespace daw
