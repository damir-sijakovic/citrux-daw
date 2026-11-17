#include "audio/WtSynth.h"
#include <algorithm>
#include <cmath>

namespace daw {

/* ------------------------------------------------------------ parameters */

const std::vector<ParamInfo>& WtParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"A position", K::Linear, 0, 100, 0, "%"},
        {"A level", K::Linear, 0, 100, 100, "%"},
        {"A octave", K::Choice, 0, 6, 3, "", {"-3", "-2", "-1", "0", "+1", "+2", "+3"}},
        {"A semitone", K::Linear, -12, 12, 0, "st"},
        {"A fine", K::Linear, -100, 100, 0, "ct"},
        {"A unison", K::Choice, 0, 7, 0, "", {"1", "2", "3", "4", "5", "6", "7", "8"}},
        {"A unison detune", K::Linear, 0, 100, 20, "ct"},
        {"A unison spread", K::Linear, 0, 100, 60, "%"},
        {"B position", K::Linear, 0, 100, 0, "%"},
        {"B level", K::Linear, 0, 100, 0, "%"},
        {"B octave", K::Choice, 0, 6, 3, "", {"-3", "-2", "-1", "0", "+1", "+2", "+3"}},
        {"B semitone", K::Linear, -12, 12, 0, "st"},
        {"B fine", K::Linear, -100, 100, 0, "ct"},
        {"B unison", K::Choice, 0, 7, 0, "", {"1", "2", "3", "4", "5", "6", "7", "8"}},
        {"B unison detune", K::Linear, 0, 100, 20, "ct"},
        {"B unison spread", K::Linear, 0, 100, 60, "%"},
            {"Position env", K::Linear, -100, 100, 0, "%"},
            {"Position decay", K::Log, 5, 10000, 800, "ms"},
            {"LFO wave", K::Choice, 0, 4, 0, "", {"Sine", "Triangle", "Saw", "Square", "Sample & hold"}},
            {"LFO rate", K::Log, .05f, 30, 3, "Hz"},
            {"LFO to position", K::Linear, 0, 100, 0, "%"},
            {"LFO to pitch", K::Linear, 0, 100, 0, "ct"},
            {"LFO to cutoff", K::Linear, 0, 100, 0, "%"},
            {"Filter", K::Choice, 0, 3, 1, "", {"Off", "Low pass", "Band pass", "High pass"}},
            {"Cutoff", K::Log, 40, 18000, 12000, "Hz"},
            {"Resonance", K::Linear, 0, 100, 10, "%"},
            {"Filter env", K::Linear, 0, 100, 0, "%"},
            {"Filter decay", K::Log, 5, 3000, 300, "ms"},
            {"Attack", K::Log, 1, 5000, 5, "ms"},
            {"Decay", K::Log, 5, 10000, 400, "ms"},
            {"Sustain", K::Linear, 0, 100, 80, "%"},
            {"Release", K::Log, 5, 10000, 300, "ms"},
            {"Volume", K::Linear, -24, 6, -6, "dB"},
            {"Poly", K::Toggle, 0, 1, 1},
            {"Legato", K::Toggle, 0, 1, 1, "", {}, kPoly},
            {"Porta time", K::Log, 1, 2000, 40, "ms", {}, kPoly},
    };
    return ps;
}

void WtParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
    table[0] = table[1] = WavetableDefaultId();
}

void WtParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

/* ------------------------------------------------------------ voices */

float WtSynth::random()
{
    rand_ = rand_ * 1664525u + 1013904223u;
    return float((rand_ >> 8) & 0xffff) / 32767.5f - 1.f;
}

void WtSynth::startVoice(Voice& v)
{
    for (int o = 0; o < 2; ++o) // unison copies start at random phases (no flanging), the first at 0
        for (int u = 0; u < kMaxUnison; ++u) v.phase[o][u] = u ? (random() + 1) * .49999f : 0.f; // 0..<1
    for (auto& c : v.ic) c[0] = c[1] = 0;
    v.env = 0;
    v.lfo = 0;
    v.pos[0] = v.pos[1] = -1;
}

// Mono (Poly off): one voice, the last held key sounds; as the Mono synth's PORTA
void WtSynth::monoNoteOn(int key, float velocity, int from, float glideSec)
{
    Voice& v = voices_[0];
    for (int i = 1; i < kVoices; ++i)
        if (voices_[i].stage && voices_[i].stage != 4) { voices_[i].held = false; voices_[i].stage = 4; } // poly leftovers fade
    const bool legato = params_->Get(WtParams::kLegato) >= .5f;
    const bool sounding = v.stage != 0;
    const bool overlapping = nHeld_ > 0 && v.stage && v.stage != 4;
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = std::min(n, 15);
    held_[nHeld_++] = key;

    if (!sounding) startVoice(v);
    float sec = 0;
    if (from >= 0) { v.pitch = float(from); sec = std::max(glideSec, .001f); }                       // Note Glide effect
    else if (sounding && (!legato || overlapping)) sec = params_->Get(WtParams::kPorta) / 1000.f;     // legato: glide only when notes overlap
    else v.pitch = float(key);
    v.key = key;
    v.target = float(key);
    v.glide = sec > 0 ? std::fabs(v.target - v.pitch) / sec : 0;
    if (sec <= 0) v.pitch = v.target;
    v.held = true;
    if (!(legato && overlapping)) { // a new attack (from the current level: no click)
        v.vel = std::clamp(velocity, 0.f, 1.f);
        v.stage = 1;
        v.fenv = v.penv = 1;
        v.sh = random();
    }
    v.age = ++counter_;
}

void WtSynth::monoNoteOff(int key)
{
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = n;
    Voice& v = voices_[0];
    if (key != v.key || !v.stage || v.stage == 4) return;
    if (nHeld_ > 0) { // back to the last held key: a glide
        v.key = held_[nHeld_ - 1];
        v.target = float(v.key);
        v.glide = std::fabs(v.target - v.pitch) / std::max(params_->Get(WtParams::kPorta) / 1000.f, .001f);
        if (params_->Get(WtParams::kLegato) < .5f) { v.stage = 1; v.fenv = v.penv = 1; }
    } else {
        v.held = false;
        v.stage = 4;
    }
}

void WtSynth::NoteOn(int key, float velocity, int from, float glideSec)
{
    if (!params_) return;
    if (params_->Get(WtParams::kPoly) < .5f) { monoNoteOn(key, velocity, from, glideSec); return; }
    nHeld_ = 0;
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
    for (Voice& x : voices_)
        if (x.stage && x.key == key) { v = &x; break; }
    if (!v)
        for (Voice& x : voices_)
            if (!x.stage) { v = &x; break; }
    if (!v) {
        for (Voice& x : voices_)
            if (x.stage == 4 && (!v || x.age < v->age)) v = &x;
        if (!v) v = &*std::min_element(std::begin(voices_), std::end(voices_), [](const Voice& a, const Voice& b) { return a.age < b.age; });
    }
    if (!v->stage) startVoice(*v);
    v->key = key;
    v->target = float(key);
    v->pitch = from >= 0 ? float(from) : float(key);
    v->glide = from >= 0 ? std::fabs(v->target - v->pitch) / std::max(glideSec, .001f) : 0;
    v->vel = std::clamp(velocity, 0.f, 1.f);
    v->held = true;
    v->stage = 1;
    v->fenv = v->penv = 1;
    v->sh = random();
    v->age = ++counter_;
}

void WtSynth::NoteOff(int key)
{
    if (params_ && params_->Get(WtParams::kPoly) < .5f) { monoNoteOff(key); return; }
    for (Voice& v : voices_)
        if (v.stage && v.stage != 4 && v.held && v.key == key) { v.held = false; v.stage = 4; }
}

void WtSynth::ReleaseAll()
{
    nHeld_ = 0;
    for (Voice& v : voices_)
        if (v.stage && v.stage != 4) { v.held = false; v.stage = 4; }
}

void WtSynth::Kill()
{
    nHeld_ = 0;
    for (Voice& v : voices_) { v.stage = 0; v.env = 0; }
}

int WtSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.stage != 0;
    return n;
}

void WtSynth::Render(float* out, int frames, int rate)
{
    if (!params_ || rate <= 0) return;
    const WtParams& p = *params_;
    const float sr = float(rate);
    using P = WtParams;

    struct Osc {
        const Wavetable* t;
        float level, ratio, pos, detune, spread;
        int unison;
    } osc[2];
    for (int o = 0; o < 2; ++o) {
        const int b = o ? P::kOscB : P::kOscA;
        Osc& x = osc[o];
        x.t = table_[o] && table_[o]->frames > 0 ? table_[o].get() : nullptr;
        x.level = p.Get(b + P::kLevel) / 100.f;
        x.ratio = std::exp2(float(int(p.Get(b + P::kOctave)) - 3) + p.Get(b + P::kSemi) / 12.f + p.Get(b + P::kFine) / 1200.f);
        x.pos = p.Get(b + P::kPos) / 100.f;
        x.unison = int(p.Get(b + P::kUnison)) + 1;
        x.detune = p.Get(b + P::kUniDetune);
        x.spread = p.Get(b + P::kUniSpread) / 100.f;
        if (!x.t || x.level <= 0) x.unison = 0;
    }
    const float posEnv = p.Get(P::kPosEnv) / 100.f;
    const float pdec = std::exp(-1.f / std::max(1.f, p.Get(P::kPosEnvDecay) / 1000.f / 3 * sr));
    const int lfoWave = int(p.Get(P::kLfoWave));
    const float lfoInc = p.Get(P::kLfoRate) / sr;
    const float lfoPos = p.Get(P::kLfoPos) / 100.f, lfoPitch = p.Get(P::kLfoPitch) / 1200.f, lfoCut = p.Get(P::kLfoCutoff) / 100.f * 2;
    const int ftype = int(p.Get(P::kFilterType));
    const float cutoff = p.Get(P::kCutoff), envAmt = p.Get(P::kFilterEnv) / 100.f * 5;
    const float k = 2.f - 1.95f * p.Get(P::kResonance) / 100.f;
    auto coef = [&](float ms) { return 1.f - std::exp(-1.f / std::max(1.f, ms / 1000.f * sr)); };
    const float att = 1.f / std::max(1.f, p.Get(P::kAttack) / 1000.f * sr);
    const float dec = coef(p.Get(P::kDecay) / 4.6f), rel = coef(p.Get(P::kRelease) / 6.9f);
    const float sus = p.Get(P::kSustain) / 100.f;
    const float fdec = std::exp(-1.f / std::max(1.f, p.Get(P::kFilterDecay) / 1000.f / 3 * sr));
    const float vol = std::pow(10.f, p.Get(P::kVolume) / 20);
    // equal loudness for any unison count; the two oscillators share the headroom
    const float oscGain = 1.f / std::max(1.f, osc[0].level * (osc[0].unison > 0) + osc[1].level * (osc[1].unison > 0));

    // per unison copy: detune (cents) and pan (-1..1), symmetric around the centre
    float uDet[2][kMaxUnison], uL[2][kMaxUnison], uR[2][kMaxUnison];
    for (int o = 0; o < 2; ++o) {
        const int n = osc[o].unison;
        const float g = n > 0 ? 1.f / std::sqrt(float(n)) : 0;
        for (int u = 0; u < n; ++u) {
            const float s = n > 1 ? float(u) / float(n - 1) * 2 - 1 : 0; // -1..1
            uDet[o][u] = s * osc[o].detune * .5f;
            const float pan = s * osc[o].spread;
            uL[o][u] = g * std::sqrt(.5f * (1 - pan)) * 1.41421356f * osc[o].level * oscGain;
            uR[o][u] = g * std::sqrt(.5f * (1 + pan)) * 1.41421356f * osc[o].level * oscGain;
        }
    }

    constexpr int kChunk = 64;
    float bufL[kChunk], bufR[kChunk];
    for (Voice& v : voices_) {
        if (!v.stage) continue;
        for (int done = 0; done < frames && v.stage;) {
            const int n = std::min(kChunk, frames - done);
            if (v.pitch != v.target) {
                const float d = v.glide * n / sr;
                v.pitch = std::fabs(v.target - v.pitch) <= d ? v.target : v.pitch + (v.target > v.pitch ? d : -d);
            }
            // LFO, per chunk
            float lfo;
            switch (lfoWave) {
            case 1: lfo = v.lfo < .5f ? 4 * v.lfo - 1 : 3 - 4 * v.lfo; break;
            case 2: lfo = 2 * v.lfo - 1; break;
            case 3: lfo = v.lfo < .5f ? 1.f : -1.f; break;
            case 4: lfo = v.sh; break;
            default: lfo = std::sin(6.2831853f * v.lfo); break;
            }
            v.lfo += lfoInc * float(n);
            if (v.lfo >= 1) { v.lfo -= std::floor(v.lfo); v.sh = random(); }
            const float hz = 440.f * std::exp2((v.pitch - 69 + bend_) / 12.f + lfo * lfoPitch);

            std::fill(bufL, bufL + n, 0.f);
            std::fill(bufR, bufR + n, 0.f);
            for (int o = 0; o < 2; ++o) {
                const Osc& x = osc[o];
                if (!x.unison) continue;
                const Wavetable& t = *x.t;
                // position: base + envelope + LFO; ramps from the last chunk's value (no steps)
                const float target = std::clamp(x.pos + posEnv * v.penv + lfoPos * lfo * .5f, 0.f, 1.f);
                const float from = v.pos[o] < 0 ? target : v.pos[o];
                v.pos[o] = target;
                const float f0 = hz * x.ratio;
                const float top = f0 * std::exp2(x.detune * .5f / 1200.f);
                const int level = Wavetable::LevelFor(sr * .45f / std::max(top, 1.f));
                const int len = t.len[size_t(level)];
                const float last = float(t.frames - 1);
                for (int u = 0; u < x.unison; ++u) {
                    const float inc = std::min(f0 * std::exp2(uDet[o][u] / 1200.f) / sr, .49f);
                    float ph = v.phase[o][u];
                    const float gl = uL[o][u], gr = uR[o][u];
                    for (int i = 0; i < n; ++i) {
                        const float fp = (from + (target - from) * float(i + 1) / float(n)) * last;
                        const int fi = std::min(int(fp), t.frames - 1), fj = std::min(fi + 1, t.frames - 1);
                        const float ff = fp - float(fi);
                        const float idx = ph * float(len);
                        const int ii = int(idx);
                        const float fr = idx - float(ii);
                        const float* a = t.Cycle(fi, level);
                        const float* b = t.Cycle(fj, level);
                        const float sa = a[ii] + (a[ii + 1] - a[ii]) * fr;
                        const float sb = b[ii] + (b[ii + 1] - b[ii]) * fr;
                        const float s = sa + (sb - sa) * ff;
                        bufL[i] += s * gl;
                        bufR[i] += s * gr;
                        ph += inc;
                        if (ph >= 1) ph -= 1;
                    }
                    v.phase[o][u] = ph;
                }
            }
            // filter coefficients once per chunk (cutoff follows the filter envelope and the LFO)
            const float fc = std::clamp(cutoff * std::exp2(envAmt * v.fenv + lfoCut * lfo), 20.f, sr * .45f);
            const float g = std::tan(3.14159265f * fc / sr), a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            for (int i = 0; i < n; ++i) {
                switch (v.stage) {
                case 1: v.env += att; if (v.env >= 1) { v.env = 1; v.stage = 2; } break;
                case 2: v.env += (sus - v.env) * dec; if (std::fabs(v.env - sus) < 1e-4f) v.stage = 3; break;
                case 3: v.env = sus; break;
                case 4: v.env -= v.env * rel; if (v.env < 1e-3f) v.stage = 0; break;
                }
                v.fenv *= fdec;
                v.penv *= pdec;
                const float gain = v.env * v.vel * vol;
                float y[2] = {bufL[i], bufR[i]};
                if (ftype)
                    for (int c = 0; c < 2; ++c) { // SVF: low / band / high pass
                        float* ic = v.ic[c];
                        const float v3 = y[c] - ic[1], v1 = a1 * ic[0] + a2 * v3, v2 = ic[1] + a2 * ic[0] + a3 * v3;
                        ic[0] = 2 * v1 - ic[0];
                        ic[1] = 2 * v2 - ic[1];
                        y[c] = ftype == 1 ? v2 : ftype == 2 ? v1 : y[c] - k * v1 - v2;
                    }
                out[2 * (done + i)] += y[0] * gain;
                out[2 * (done + i) + 1] += y[1] * gain;
                if (!v.stage) break;
            }
            done += n;
        }
    }
}

} // namespace daw
