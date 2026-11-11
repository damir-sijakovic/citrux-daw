#include "audio/HexSynth.h"
#include <algorithm>
#include <cmath>
#include <mutex>

#define STB_HEXWAVE_IMPLEMENTATION
#include "stb_hexwave.h"

namespace daw {

void HexWaveInit()
{
    static std::once_flag once;
    std::call_once(once, [] { hexwave_init(32, 16, nullptr); }); // BLEP width 32, 16 sub-sample positions
}

/* ------------------------------------------------------------ parameters */

const std::vector<ParamInfo>& HexParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Wave", K::Choice, 0, 5, 0, "", {"Saw", "Square", "Triangle", "Alt saw", "Stairs", "Custom"}},
        {"Reflect", K::Toggle, 0, 1, 1},
        {"Peak time", K::Linear, 0, 1, 0, ""},
        {"Half height", K::Linear, -1, 2, 0, ""},
        {"Zero wait", K::Linear, 0, 1, 0, ""},
        {"Osc B level", K::Linear, 0, 100, 50, "%"},
        {"Osc B octave", K::Choice, 0, 4, 2, "", {"-2", "-1", "0", "+1", "+2"}},
        {"Osc B detune", K::Linear, 0, 50, 8, "ct"},
        {"Cutoff", K::Log, 40, 18000, 6000, "Hz"},
        {"Resonance", K::Linear, 0, 100, 15, "%"},
        {"Filter env", K::Linear, 0, 100, 40, "%"},
        {"Filter decay", K::Log, 5, 3000, 300, "ms"},
        {"Attack", K::Log, 1, 3000, 5, "ms"},
        {"Decay", K::Log, 5, 5000, 300, "ms"},
        {"Sustain", K::Linear, 0, 100, 70, "%"},
        {"Release", K::Log, 5, 5000, 250, "ms"},
        {"Volume", K::Linear, -24, 6, -6, "dB"},
    };
    return ps;
}

void HexParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void HexParams::Set(int i, float v)
{
    const auto& ps = Params();
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = ps[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
    if (i == kWave && int(v) != Custom) { // preset: reflect, peak time, half height, zero wait (stb_hexwave's table)
        static const float shapes[5][4] = {{1, 0, 0, 0}, {1, 0, 1, 0}, {1, .5f, 0, 0}, {0, 0, 0, 0}, {0, 0, 1, .5f}};
        for (int k = 0; k < 4; ++k) p_[kReflect + k].store(shapes[int(v)][k], std::memory_order_relaxed);
    } else if (i >= kReflect && i <= kZero) p_[kWave].store(float(Custom), std::memory_order_relaxed);
}

/* ------------------------------------------------------------ voices */

HexSynth::HexSynth()
{
    HexWaveInit();
    for (Voice& v : voices_) { v.a = new HexWave; v.b = new HexWave; hexwave_create(v.a, 1, 0, 0, 0); hexwave_create(v.b, 1, 0, 0, 0); }
}

HexSynth::~HexSynth()
{
    for (Voice& v : voices_) { delete v.a; delete v.b; }
}

void HexSynth::shape(float& reflect, float& peak, float& half, float& zero) const
{
    reflect = params_->Get(HexParams::kReflect);
    peak = params_->Get(HexParams::kPeak);
    half = params_->Get(HexParams::kHalf);
    zero = params_->Get(HexParams::kZero);
}

void HexSynth::NoteOn(int key, float velocity, int from, float glideSec)
{
    if (!params_) return;
    if (from >= 0) // legato glide: the voice playing `from` slides to `key`, no new attack
        for (Voice& x : voices_)
            if (x.stage && x.stage != 4 && x.held && x.key == from) {
                x.key = key;
                x.target = float(key);
                x.glide = std::fabs(x.target - x.pitch) / std::max(glideSec, .001f);
                x.vel = std::clamp(velocity, 0.f, 1.f);
                x.age = ++counter_;
                return;
            }
    Voice* v = nullptr;
    for (Voice& x : voices_) // the same key again: retrigger that voice
        if (x.stage && x.key == key) { v = &x; break; }
    if (!v)
        for (Voice& x : voices_)
            if (!x.stage) { v = &x; break; }
    if (!v) { // steal: oldest releasing voice, else the oldest
        for (Voice& x : voices_)
            if (x.stage == 4 && (!v || x.age < v->age)) v = &x;
        if (!v) v = &*std::min_element(std::begin(voices_), std::end(voices_), [](const Voice& a, const Voice& b) { return a.age < b.age; });
    }
    float r, pk, h, z;
    shape(r, pk, h, z);
    if (!v->stage) { // a fresh voice starts its oscillators at phase 0 (a retrigger keeps them running: no click)
        hexwave_create(v->a, int(r), pk, h, z);
        hexwave_create(v->b, int(r), pk, h, z);
        v->ic1 = v->ic2 = 0;
        v->env = 0;
    }
    v->key = key;
    v->target = float(key);
    v->pitch = from >= 0 ? float(from) : float(key); // a glide from a note no longer sounding starts at its pitch
    v->glide = from >= 0 ? std::fabs(v->target - v->pitch) / std::max(glideSec, .001f) : 0;
    v->vel = std::clamp(velocity, 0.f, 1.f);
    v->held = true;
    v->stage = 1;
    v->fenv = 1;
    v->age = ++counter_;
}

void HexSynth::NoteOff(int key)
{
    for (Voice& v : voices_)
        if (v.stage && v.stage != 4 && v.held && v.key == key) { v.held = false; v.stage = 4; }
}

void HexSynth::ReleaseAll()
{
    for (Voice& v : voices_)
        if (v.stage && v.stage != 4) { v.held = false; v.stage = 4; }
}

void HexSynth::Kill()
{
    for (Voice& v : voices_) { v.stage = 0; v.env = 0; }
}

int HexSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.stage != 0;
    return n;
}

void HexSynth::Render(float* out, int frames, int rate)
{
    if (!params_ || rate <= 0) return;
    const HexParams& p = *params_;
    float r, pk, h, z;
    shape(r, pk, h, z);
    const bool changed = r != shownShape_[0] || pk != shownShape_[1] || h != shownShape_[2] || z != shownShape_[3];
    if (changed) { shownShape_[0] = r; shownShape_[1] = pk; shownShape_[2] = h; shownShape_[3] = z; }
    const float waveGain = h > 1 ? 1 - h / 4 : 1; // half heights above 1 are louder (stb_hexwave's advice)

    const float levelB = p.Get(HexParams::kLevelB) / 100.f;
    const float octB = float(int(p.Get(HexParams::kOctaveB)) - 2), detB = p.Get(HexParams::kDetuneB);
    const float ratioB = std::pow(2.f, octB + detB / 1200.f);
    const float mixGain = waveGain / (1 + levelB);
    const float cutoff = p.Get(HexParams::kCutoff), envAmt = p.Get(HexParams::kEnvAmount) / 100.f * 5; // up to 5 octaves
    const float k = 2.f - 1.95f * p.Get(HexParams::kResonance) / 100.f;                                 // 1/Q
    const float sr = float(rate);
    auto coef = [&](float ms) { return 1.f - std::exp(-1.f / std::max(1.f, ms / 1000.f * sr)); };
    const float att = 1.f / std::max(1.f, p.Get(HexParams::kAttack) / 1000.f * sr); // linear attack
    // decay: 99 % of the way to the sustain level in the set time; release: down to -60 dB (the end) in the set time
    const float dec = coef(p.Get(HexParams::kDecay) / 4.6f), rel = coef(p.Get(HexParams::kRelease) / 6.9f);
    const float sus = p.Get(HexParams::kSustain) / 100.f;
    const float fdec = std::exp(-1.f / std::max(1.f, p.Get(HexParams::kFilterDecay) / 1000.f / 3 * sr));
    const float vol = std::pow(10.f, p.Get(HexParams::kVolume) / 20);

    constexpr int kChunk = 64;
    float bufA[kChunk], bufB[kChunk];
    for (Voice& v : voices_) {
        if (!v.stage) continue;
        if (changed) { hexwave_change(v.a, int(r), pk, h, z); hexwave_change(v.b, int(r), pk, h, z); } // applied at the next cycle
        for (int done = 0; done < frames && v.stage;) {
            const int n = std::min(kChunk, frames - done);
            if (v.pitch != v.target) { // glide, per chunk
                const float d = v.glide * n / sr;
                v.pitch = std::fabs(v.target - v.pitch) <= d ? v.target : v.pitch + (v.target > v.pitch ? d : -d);
            }
            const float hz = 440.f * std::pow(2.f, (v.pitch - 69 + bend_) / 12.f);
            const float fa = std::min(hz / sr, .45f), fb = std::min(hz * ratioB / sr, .45f);
            hexwave_generate_samples(bufA, n, v.a, fa);
            hexwave_generate_samples(bufB, n, v.b, fb);
            // filter coefficients once per chunk (cutoff follows the filter envelope)
            const float fc = std::clamp(cutoff * std::exp2(envAmt * v.fenv), 20.f, sr * .45f);
            const float g = std::tan(3.14159265f * fc / sr), a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            for (int i = 0; i < n; ++i) {
                switch (v.stage) { // amp envelope
                case 1: v.env += att; if (v.env >= 1) { v.env = 1; v.stage = 2; } break;
                case 2: v.env += (sus - v.env) * dec; if (std::fabs(v.env - sus) < 1e-4f) v.stage = 3; break;
                case 3: v.env = sus; break;
                case 4: v.env -= v.env * rel; if (v.env < 1e-3f) v.stage = 0; break;
                }
                v.fenv *= fdec;
                const float x = (bufA[i] + bufB[i] * levelB) * mixGain;
                const float v3 = x - v.ic2, v1 = a1 * v.ic1 + a2 * v3, v2 = v.ic2 + a2 * v.ic1 + a3 * v3; // SVF low-pass
                v.ic1 = 2 * v1 - v.ic1;
                v.ic2 = 2 * v2 - v.ic2;
                const float y = v2 * v.env * v.vel * vol;
                out[2 * (done + i)] += y;
                out[2 * (done + i) + 1] += y;
                if (!v.stage) break;
            }
            done += n;
        }
    }
}

void HexWavePreview(const HexParams& p, float* out, int n)
{
    HexWaveInit();
    HexWave w;
    hexwave_create(&w, int(p.Get(HexParams::kReflect)), p.Get(HexParams::kPeak), p.Get(HexParams::kHalf), p.Get(HexParams::kZero));
    // run a few cycles first so the bandlimiting overlap has settled, then keep the last one
    std::vector<float> tmp(size_t(n) * 3);
    hexwave_generate_samples(tmp.data(), int(tmp.size()), &w, 1.f / float(n));
    std::copy(tmp.end() - n, tmp.end(), out);
}

} // namespace daw
