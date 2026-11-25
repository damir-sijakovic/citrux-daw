#include "audio/OldtimerSynth.h"
#include <algorithm>
#include <cmath>

namespace daw {

/* ------------------------------------------------------------ parameters */

const std::vector<ParamInfo>& OldParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<const char*> ranges = {"LO", "32'", "16'", "8'", "4'", "2'"};
    static const std::vector<const char*> waves = {"Triangle", "Tri-saw", "Saw", "Square", "Wide pulse", "Narrow pulse"};
    static const std::vector<const char*> waves3 = {"Triangle", "Reverse saw", "Saw", "Square", "Wide pulse", "Narrow pulse"};
    static const std::vector<ParamInfo> ps = {
        // controllers
        {"Tune", K::Linear, -100, 100, 0, "ct"},
        {"Glide", K::Log, 1, 3000, 120, "ms"},
        {"Glide on", K::Toggle, 0, 1, 0},
        {"Mod mix", K::Linear, 0, 100, 0, "%"}, // 0: oscillator 3, 100: noise
        {"Mod wheel", K::Linear, 0, 100, 0, "%"},
        {"Osc mod", K::Toggle, 0, 1, 0},
        {"Filter mod", K::Toggle, 0, 1, 0},
        {"Osc 3 control", K::Toggle, 0, 1, 1},
        {"Keyboard 1", K::Toggle, 0, 1, 0},
        {"Keyboard 2", K::Toggle, 0, 1, 0},
        {"Decay switch", K::Toggle, 0, 1, 0},
        {"Note priority", K::Choice, 0, 2, 0, "", {"Low", "Last", "High"}},
        {"Bend range", K::Linear, 1, 12, 2, "st"},
        // oscillator bank
        {"Range 1", K::Choice, 0, 5, 3, "", ranges},
        {"Wave 1", K::Choice, 0, 5, 2, "", waves},
        {"Range 2", K::Choice, 0, 5, 3, "", ranges},
        {"Freq 2", K::Linear, -7, 7, .08f, "st"},
        {"Wave 2", K::Choice, 0, 5, 2, "", waves},
        {"Range 3", K::Choice, 0, 5, 2, "", ranges},
        {"Freq 3", K::Linear, -7, 7, -.06f, "st"},
        {"Wave 3", K::Choice, 0, 5, 2, "", waves3},
        // mixer
        {"Osc 1 on", K::Toggle, 0, 1, 1},
        {"Osc 1", K::Linear, 0, 10, 8, ""},
        {"Osc 2 on", K::Toggle, 0, 1, 1},
        {"Osc 2", K::Linear, 0, 10, 6, ""},
        {"Osc 3 on", K::Toggle, 0, 1, 0},
        {"Osc 3", K::Linear, 0, 10, 6, ""},
        {"Feedback on", K::Toggle, 0, 1, 0},
        {"Feedback", K::Linear, 0, 10, 0, ""},
        {"Noise on", K::Toggle, 0, 1, 0},
        {"Noise", K::Linear, 0, 10, 0, ""},
        {"Noise color", K::Choice, 0, 1, 0, "", {"White", "Pink"}},
        // modifiers
        {"Cutoff", K::Log, 20, 15000, 800, "Hz"},
        {"Emphasis", K::Linear, 0, 10, 3, ""},
        {"Contour amount", K::Linear, 0, 10, 5, ""},
        {"Filter attack", K::Log, 1, 10000, 5, "ms"},
        {"Filter decay", K::Log, 4, 20000, 600, "ms"},
        {"Filter sustain", K::Linear, 0, 10, 3, ""},
        {"Loud attack", K::Log, 1, 10000, 3, "ms"},
        {"Loud decay", K::Log, 4, 20000, 800, "ms"},
        {"Loud sustain", K::Linear, 0, 10, 8, ""},
        // output
        {"Volume", K::Linear, -24, 6, -6, "dB"},
        {"A-440", K::Toggle, 0, 1, 0},
        {"Drift", K::Linear, 0, 100, 30, "%"},
    };
    return ps;
}

void OldParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void OldParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

/* ------------------------------------------------------------ keys */

int OldSynth::pickKey() const
{
    if (nHeld_ == 0) return -1;
    const int prio = params_ ? int(params_->Get(OldParams::kPriority)) : OldParams::kLow;
    if (prio == OldParams::kLast) return held_[nHeld_ - 1];
    int k = held_[0];
    for (int i = 1; i < nHeld_; ++i) k = prio == OldParams::kHigh ? std::max(k, held_[i]) : std::min(k, held_[i]);
    return k;
}

void OldSynth::NoteOn(int key, float, int from, float glideSec)
{
    if (!params_) return;
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = std::min(n, 15);
    held_[nHeld_++] = key;
    const int k = pickKey();
    const bool first = !gate_;
    if (from >= 0 && first) pitch_ = float(from); // a glide from Note Glide starts at its pitch
    key_ = k;
    target_ = float(k);
    (void)glideSec;
    if (first) { // single triggering: the contours start only from no key held
        gate_ = true;
        fStage_ = aStage_ = 1;
        if (params_->Get(OldParams::kGlideOn) < .5f && from < 0) pitch_ = target_;
    }
}

void OldSynth::NoteOff(int key)
{
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = n;
    if (!gate_) return;
    if (nHeld_ > 0) { // another key still down: it sounds (by priority), no new attack
        key_ = pickKey();
        target_ = float(key_);
        return;
    }
    gate_ = false;
    fStage_ = fStage_ ? 3 : 0;
    aStage_ = aStage_ ? 3 : 0;
}

void OldSynth::ReleaseAll()
{
    nHeld_ = 0;
    gate_ = false;
    if (fStage_) fStage_ = 3;
    if (aStage_) aStage_ = 3;
}

void OldSynth::Kill()
{
    nHeld_ = 0;
    gate_ = false;
    fStage_ = aStage_ = 0;
    fEnv_ = aEnv_ = 0;
    for (float& s : lad_) s = 0;
    last_ = prevX_ = hp_ = 0;
}

int OldSynth::Active() const
{
    return aStage_ != 0 || gate_ || (params_ && params_->Get(OldParams::kA440) >= .5f);
}

float OldSynth::noise()
{
    seed_ = seed_ * 1664525u + 1013904223u;
    return float(seed_ >> 8) / 8388608.f - 1.f;
}

/* ------------------------------------------------------------ sound */

namespace {

// PolyBLEP: a step smoothed over one sample on each side
inline float blep(double t, double dt)
{
    if (t < dt) { const double x = t / dt; return float(x + x - x * x - 1); }
    if (t > 1 - dt) { const double x = (t - 1) / dt; return float(x * x + x + x + 1); }
    return 0;
}

// PolyBLAMP: a corner (a change of slope) smoothed the same way
inline float blamp(double t, double dt)
{
    if (t < dt) { const double x = t / dt - 1; return float(-x * x * x / 3); }
    if (t > 1 - dt) { const double x = (t - 1) / dt + 1; return float(x * x * x / 3); }
    return 0;
}

inline float pulse(double p, double dt, double duty)
{
    double p2 = p + (1 - duty);
    if (p2 >= 1) p2 -= 1;
    return (p < duty ? 1.f : -1.f) + blep(p, dt) - blep(p2, dt) - float(2 * duty - 1); // without its DC
}

// one oscillator sample; osc 3's second wave is a reverse saw (osc 1 / 2: tri-saw)
inline float wave(int w, double p, double dt, bool osc3)
{
    // the ramp of the original is slightly curved (a capacitor charging), not a perfect line
    const float ramp = float(2 * p - 1);
    const float saw = ramp + .07f * (ramp * ramp - 1.f / 3) - blep(p, dt);
    double p2 = p + .5;
    if (p2 >= 1) p2 -= 1;
    const float tri = float(1 - 4 * std::fabs(p - .5)) + float(2 * dt) * (blamp(p, dt) - blamp(p2, dt)); // corners smoothed
    switch (w) {
    case 0: return tri;
    case 1: return osc3 ? -saw : .5f * (tri + saw); // reverse saw / tri-saw ("shark fin")
    case 2: return saw;
    case 3: return pulse(p, dt, .5);
    case 4: return pulse(p, dt, .3);
    default: return pulse(p, dt, .12);
    }
}

// the same without the smoothing: oscillator 3 as a modulation source
inline float waveRaw(int w, double p)
{
    switch (w) {
    case 0: return float(1 - 4 * std::fabs(p - .5));
    case 1: return float(1 - 2 * p);
    case 2: return float(2 * p - 1);
    case 3: return p < .5 ? 1.f : -1.f;
    case 4: return p < .3 ? 1.f : -1.f;
    default: return p < .12 ? 1.f : -1.f;
    }
}

const float kRangeOct[6] = {-6, -2, -1, 0, 1, 2}; // LO, 32', 16', 8', 4', 2'

inline float fastTanh(float x) // a rational tanh, close enough for saturation (|err| < 0.003)
{
    if (x > 4.97f) return 1;
    if (x < -4.97f) return -1;
    const float x2 = x * x;
    return x * (27 + x2) / (27 + 9 * x2);
}

} // namespace

void OldSynth::Render(float* out, int frames, int rate)
{
    if (!params_ || rate <= 0 || !Active()) return;
    const OldParams& P = *params_;
    const float sr = float(rate);
    auto per = [&](float ms) { return std::exp(-1.f / std::max(1.f, ms / 1000.f * sr)); };
    // controllers
    const float tune = P.Get(OldParams::kTune) / 100.f;
    const bool glideOn = P.Get(OldParams::kGlideOn) >= .5f;
    const float glideK = glideOn ? 1 - per(P.Get(OldParams::kGlide) / 3) : 1.f;
    const float modMix = P.Get(OldParams::kModMix) / 100.f;
    const float wheel = P.Get(OldParams::kModWheel) / 100.f, modAmt = wheel * wheel;
    const bool oscMod = P.Get(OldParams::kOscMod) >= .5f, filtMod = P.Get(OldParams::kFiltMod) >= .5f;
    const bool osc3Keys = P.Get(OldParams::kOsc3Ctrl) >= .5f;
    const float kbd = (P.Get(OldParams::kKbd1) >= .5f ? 1.f / 3 : 0.f) + (P.Get(OldParams::kKbd2) >= .5f ? 2.f / 3 : 0.f);
    const bool decaySw = P.Get(OldParams::kDecaySw) >= .5f;
    const float bend = bend_ * P.Get(OldParams::kBendRange);
    // oscillators
    int range[3], wv[3];
    float freq[3] = {0, P.Get(OldParams::kFreq2), P.Get(OldParams::kFreq3)};
    const int rIdx[3] = {OldParams::kRange1, OldParams::kRange2, OldParams::kRange3};
    const int wIdx[3] = {OldParams::kWave1, OldParams::kWave2, OldParams::kWave3};
    for (int o = 0; o < 3; ++o) {
        range[o] = std::clamp(int(P.Get(rIdx[o])), 0, 5);
        wv[o] = std::clamp(int(P.Get(wIdx[o])), 0, 5);
    }
    // mixer (the panel's 0..10)
    const float vol[3] = {P.Get(OldParams::kOn1) >= .5f ? P.Get(OldParams::kVol1) / 10.f : 0.f,
                          P.Get(OldParams::kOn2) >= .5f ? P.Get(OldParams::kVol2) / 10.f : 0.f,
                          P.Get(OldParams::kOn3) >= .5f ? P.Get(OldParams::kVol3) / 10.f : 0.f};
    const float fb = P.Get(OldParams::kFbOn) >= .5f ? P.Get(OldParams::kFeedback) / 10.f * 5.f : 0.f;
    const float noiseVol = P.Get(OldParams::kNoiseOn) >= .5f ? P.Get(OldParams::kNoise) / 10.f : 0.f;
    const bool pink = int(P.Get(OldParams::kNoiseColor)) == 1;
    // modifiers
    const float cutoff = P.Get(OldParams::kCutoff);
    const float k = P.Get(OldParams::kEmphasis) / 10.f * 4.4f; // 4 (~9.1): self-oscillation, saturation sets its level
    const float contour = P.Get(OldParams::kContour) / 10.f * 5.f; // octaves
    const float fAtt = P.Get(OldParams::kFAttack), fDec = P.Get(OldParams::kFDecay), fSus = P.Get(OldParams::kFSustain) / 10.f;
    const float aAtt = P.Get(OldParams::kAAttack), aDec = P.Get(OldParams::kADecay), aSus = P.Get(OldParams::kASustain) / 10.f;
    // contours: an RC attack toward 1.3 (the curve of the original), exponential decay / release
    const float fAk = 1 - per(fAtt / 1.466f), fDk = per(fDec / 3), fRk = per(decaySw ? fDec / 3 : 4);
    const float aAk = 1 - per(aAtt / 1.466f), aDk = per(aDec / 3), aRk = per(decaySw ? aDec / 3 : 4);
    // output
    const float volume = std::pow(10.f, P.Get(OldParams::kVolume) / 20.f);
    const bool a440 = P.Get(OldParams::kA440) >= .5f;
    const float drift = P.Get(OldParams::kDrift) / 100.f * .12f; // semitones
    const float sr2 = sr * 2;                                       // the filter runs at twice the rate
    const float hpK = 1 - std::exp(-2 * 3.14159265f * 12.f / sr);  // the mixer's slow high pass (12 Hz)

    for (int i = 0; i < frames; ++i) {
        // drift: each oscillator wanders slowly toward a new random detune
        if (++driftCount_ >= 512) {
            driftCount_ = 0;
            for (float& t : driftT_) t = noise() * drift;
        }
        for (int o = 0; o < 3; ++o) drift_[o] += (driftT_[o] - drift_[o]) * .0004f;
        // contours
        auto env = [](int& stage, float& v, float ak, float dk, float sus, float rk) {
            switch (stage) {
            case 1: v += (1.3f - v) * ak; if (v >= 1) { v = 1; stage = 2; } break;
            case 2: v = sus + (v - sus) * dk; break;
            case 3: v *= rk; if (v < 1e-5f) { v = 0; stage = 0; } break;
            default: break;
            }
        };
        env(fStage_, fEnv_, fAk, fDk, fSus, fRk);
        env(aStage_, aEnv_, aAk, aDk, aSus, aRk);
        // glide
        pitch_ += (target_ - pitch_) * glideK;
        // modulation: oscillator 3 and noise, through the wheel
        const float n1 = noise();
        float nz = n1;
        if (pink) { // pink noise (Paul Kellet's economy filter)
            pink_[0] = .99765f * pink_[0] + n1 * .0990460f;
            pink_[1] = .96300f * pink_[1] + n1 * .2965164f;
            pink_[2] = .57000f * pink_[2] + n1 * 1.0526913f;
            nz = (pink_[0] + pink_[1] + pink_[2] + n1 * .1848f) * .3f;
        }
        pink_[3] += (nz - pink_[3]) * .02f; // the noise as modulation: smoothed
        const float modSrc = ((1 - modMix) * waveRaw(wv[2], phase_[2]) + modMix * pink_[3] * 3) * modAmt;
        // oscillators
        float mix = 0;
        for (int o = 0; o < 3; ++o) {
            float semis;
            if (o == 2 && !osc3Keys) semis = 60 + tune + freq[o]; // free: no keys, no bend
            else semis = pitch_ + tune + freq[o] + bend;
            if (o < 2 && oscMod) semis += modSrc * 12;
            semis += drift_[o] + kRangeOct[range[o]] * 12;
            const double hz = 440.0 * std::exp2((double(semis) - 69) / 12);
            const double dt = std::min(hz / sr, .45);
            if (vol[o] > 0) mix += wave(wv[o], phase_[o], dt, o == 2) * vol[o];
            phase_[o] += dt;
            if (phase_[o] >= 1) phase_[o] -= 1;
        }
        mix += nz * noiseVol + last_ * fb; // noise, and the output fed back (External input)
        hp_ += (mix - hp_) * hpK;          // a very slow high pass: no DC, the slight droop of the original's squares
        mix -= hp_;
        // the mixer overdrives when pushed; a circuit's tiny noise floor lets the filter self-oscillate
        const float x = fastTanh(mix * .55f) * 1.4f + n1 * 1e-5f;
        // filter: a 4-pole ladder, zero-delay (the feedback solved within the sample: exact cutoff and
        // resonance at any frequency), tanh at the input and between the stages, at twice the rate
        float oct = contour * fEnv_ + kbd * (pitch_ - 60) / 12;
        if (filtMod) oct += modSrc * 4;
        const float fc = std::clamp(cutoff * std::exp2(oct), 20.f, sr * .45f);
        const float g = std::tan(3.14159265f * fc / sr2), G = g / (1 + g);
        const float G2 = G * G, G4 = G2 * G2;
        float acc = 0;
        for (int sub = 0; sub < 2; ++sub) {
            const float xin = sub ? x : .5f * (prevX_ + x); // linear upsampling
            // the linear solution for the ladder's input (all four stages' states at once)
            const float S = (G2 * G * lad_[0] + G2 * lad_[1] + G * lad_[2] + lad_[3]) / (1 + g);
            float u = (xin - k * S) / (1 + k * G4);
            u = fastTanh(u * 1.2f) / 1.2f; // the input pair saturates
            float yy = u;
            for (int st = 0; st < 4; ++st) {
                const float v = (yy - lad_[st]) * G;
                const float out = v + lad_[st];
                lad_[st] = out + v;
                yy = st < 3 ? fastTanh(out * 1.1f) / 1.1f : out; // each stage saturates a little
            }
            acc += yy;
        }
        prevX_ = x;
        const float y = acc * .5f * (1 + k * .5f) * 1.6f * aEnv_; // averaged back to the rate; the loudness contour (VCA)
        last_ = y;
        float o = y * volume;
        if (a440) { // the reference tone
            o += float(std::sin(6.283185307 * refPhase_)) * .25f * volume;
            refPhase_ += 440.0 / sr;
            if (refPhase_ >= 1) refPhase_ -= 1;
        }
        out[2 * i] += o;
        out[2 * i + 1] += o;
    }
}

} // namespace daw
