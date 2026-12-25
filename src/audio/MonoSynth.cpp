#include "audio/MonoSynth.h"
#include <algorithm>
#include <cmath>

namespace daw {

namespace {

constexpr float kTwoPi = 6.28318530718f;
// LFO sync choices: "Free" then note values (in beats)
const char* const kSyncNames[] = {"Free", "1/32", "1/16", "1/8 T", "1/8", "1/4 T", "1/4", "1/2", "1 bar", "2 bars", "4 bars"};
constexpr double kSyncBeats[] = {0, .125, .25, 1.0 / 3, .5, 2.0 / 3, 1, 2, 4, 8, 16};
constexpr int kSyncCount = 11;

inline float polyBlep(double t, double dt) // band-limits a step at phase 0
{
    if (t < dt) { t /= dt; return float(t + t - t * t - 1.0); }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return float(t * t + t + t + 1.0); }
    return 0.f;
}

} // namespace

const std::vector<ParamInfo>& MonoParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<const char*> sync(kSyncNames, kSyncNames + kSyncCount);
        return std::vector<ParamInfo>{
            {"Pitch", K::Linear, -24, 24, 0, "st"},
            {"Wave", K::Linear, 0, 100, 0, "%"},          // saw -> pulse
            {"Width", K::Linear, 5, 95, 50, "%"},         // pulse width
            {"LFO to pitch", K::Linear, 0, 100, 0, "%"},
            {"LFO to wave", K::Linear, 0, 100, 0, "%"},
            {"LFO to width", K::Linear, 0, 100, 0, "%"},
            {"Osc LFO speed", K::Choice, 0, kSyncCount - 1, 7, "", sync},
            {"Osc LFO rate", K::Log, .05f, 30, 2, "Hz", {}, kOscLfoSync},
            {"Sub osc", K::Linear, 0, 100, 0, "%"},
            {"Legato", K::Toggle, 0, 1, 1},
            {"Porta time", K::Log, 1, 2000, 40, "ms"},
            {"Gain", K::Linear, -24, 12, 0, "dB"},
            {"Amp velocity", K::Linear, 0, 100, 50, "%"},
            {"Attack", K::Log, 1, 5000, 2, "ms"},
            {"Decay", K::Log, 5, 5000, 300, "ms"},
            {"Sustain", K::Linear, 0, 100, 80, "%"},
            {"Release", K::Log, 5, 5000, 120, "ms"},
            {"Cutoff", K::Log, 30, 16000, 800, "Hz"},
            {"Resonance", K::Linear, 0, 100, 30, "%"},
            {"Filter drive", K::Linear, 0, 100, 20, "%"},
            {"Key track", K::Linear, 0, 100, 30, "%"},
            {"Filter velocity", K::Linear, 0, 100, 20, "%"},
            {"Envelope", K::Linear, -100, 100, 50, "%"},
            {"Filter LFO", K::Linear, 0, 100, 0, "%"},
            {"Filter LFO speed", K::Choice, 0, kSyncCount - 1, 6, "", sync},
            {"Filter LFO rate", K::Log, .05f, 30, 1, "Hz", {}, kFltLfoSync},
            {"Mod depth", K::Linear, 0, 100, 0, "%"},
            {"Mod color", K::Linear, 0, 100, 30, "%"},
            {"Drive", K::Linear, 0, 100, 0, "%"},
            {"Saw 2", K::Linear, 0, 100, 0, "%"},           // a second saw, detuned: unison
            {"Detune", K::Linear, 0, 50, 12, "ct"},
            {"Filter mode", K::Choice, 0, 1, 0, "", {"Low pass", "High pass"}},
            {"Use amp ADSR", K::Toggle, 0, 1, 1},             // off: the filter's own ADSR below
            {"Filter attack", K::Log, 1, 5000, 1, "ms", {}, kFltUseAmp},
            {"Filter decay", K::Log, 5, 5000, 300, "ms", {}, kFltUseAmp},
            {"Filter sustain", K::Linear, 0, 100, 0, "%", {}, kFltUseAmp},
            {"Filter release", K::Log, 5, 5000, 200, "ms", {}, kFltUseAmp},
        };
    }();
    return ps;
}

int MonoParams::Section(int i)
{
    if (i == kSaw2 || i == kDetune) return 0;
    if (i >= kFilterMode) return 3;
    return i < kFirstPorta ? 0 : i < kFirstAmp ? 1 : i < kFirstFilter ? 2 : i < kFirstFx ? 3 : 4;
}

void MonoParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void MonoParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

/* ------------------------------------------------------------ voice */

void MonoSynth::Prepare(int rate)
{
    if (modBuf_.size() != size_t(rate / 20) * 2) modBuf_.assign(size_t(rate / 20) * 2, 0.f); // 50 ms stereo
    modPos_ = 0;
}

void MonoSynth::trigger(bool retrigger)
{
    if (retrigger || stage_ == 0 || stage_ == 4) stage_ = 1; // from the current level: no click
    if (retrigger || fstage_ == 0 || fstage_ == 4) fstage_ = 1;
}

void MonoSynth::NoteOn(int key, float velocity, int from, float glideSec)
{
    if (!params_) return;
    const bool legato = params_->Get(MonoParams::kLegato) >= .5f;
    const bool overlapping = nHeld_ > 0 && stage_ != 0 && stage_ != 4;
    // the held list: this key last
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = std::min(n, 15);
    held_[nHeld_++] = key;

    const float porta = params_->Get(MonoParams::kPorta) / 1000.f;
    glideFrom_ = stage_ == 0 ? float(key) : pitch_;
    glideSec_ = 0;
    if (from >= 0) { glideFrom_ = float(from); glideSec_ = std::max(glideSec, .001f); } // Note Glide effect
    else if (stage_ != 0 && (!legato || overlapping)) glideSec_ = porta;               // legato: glide only when notes overlap
    glideT_ = 0;
    pitch_ = glideFrom_;
    key_ = key;
    if (!(legato && overlapping)) vel_ = velocity; // a legato note keeps the phrase's velocity
    trigger(!(legato && overlapping));
}

void MonoSynth::NoteOff(int key)
{
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    const bool wasCurrent = key == key_;
    nHeld_ = n;
    if (!wasCurrent) return;
    if (nHeld_ > 0) { // back to the last held note: a legato glide
        glideFrom_ = pitch_;
        glideSec_ = params_ ? params_->Get(MonoParams::kPorta) / 1000.f : 0;
        glideT_ = 0;
        key_ = held_[nHeld_ - 1];
        if (params_ && params_->Get(MonoParams::kLegato) < .5f) trigger(true);
    } else if (stage_ != 0) stage_ = fstage_ = 4;
}

void MonoSynth::ReleaseAll()
{
    nHeld_ = 0;
    if (stage_ != 0) stage_ = fstage_ = 4;
}

void MonoSynth::Kill()
{
    nHeld_ = 0;
    stage_ = fstage_ = 0;
    env_ = fenv_ = 0;
    std::fill(std::begin(s_), std::end(s_), 0.f);
    std::fill(modBuf_.begin(), modBuf_.end(), 0.f);
    modFb_[0] = modFb_[1] = 0;
    modTail_ = 0;
}

int MonoSynth::Active() const { return stage_ != 0 || modTail_ > 0 ? 1 : 0; }

float MonoSynth::lfoRate(int syncParam, int rateParam, double bpm) const
{
    const int s = std::clamp(int(params_->Get(syncParam)), 0, kSyncCount - 1);
    if (s == 0) return params_->Get(rateParam);
    return float(std::max(bpm, 1.0) / 60.0 / kSyncBeats[s]);
}

void MonoSynth::Render(float* out, int frames, int rate, double bpm)
{
    if (!params_ || (stage_ == 0 && modTail_ <= 0)) return;
    const MonoParams& p = *params_;
    const float fr = float(rate);

    // settings for this block
    const float pitchOff = p.Get(MonoParams::kPitch);
    const float wave0 = p.Get(MonoParams::kWave) / 100.f, width0 = p.Get(MonoParams::kWidth) / 100.f;
    const float lfoPitch = p.Get(MonoParams::kLfoPitch) / 100.f, lfoWave = p.Get(MonoParams::kLfoWave) / 100.f;
    const float lfoWidth = p.Get(MonoParams::kLfoWidth) / 100.f, sub = p.Get(MonoParams::kSub) / 100.f;
    const float gain = std::pow(10.f, p.Get(MonoParams::kGain) / 20.f);
    const float ampVelo = p.Get(MonoParams::kAmpVelo) / 100.f;
    const float aC = 1.f - std::exp(-1.f / (p.Get(MonoParams::kAttack) / 1000.f * fr * .4f));
    const float dC = 1.f - std::exp(-1.f / (p.Get(MonoParams::kDecay) / 1000.f * fr * .25f));
    const float rC = 1.f - std::exp(-1.f / (p.Get(MonoParams::kRelease) / 1000.f * fr * .25f));
    const float sus = p.Get(MonoParams::kSustain) / 100.f;
    const float cutoff = p.Get(MonoParams::kCutoff), k = p.Get(MonoParams::kReso) / 100.f * 4.2f;
    const float fDrive = 1.f + p.Get(MonoParams::kFilterDrive) / 100.f * 5.f;
    const float keyTrack = p.Get(MonoParams::kKeyTrack) / 100.f, fVelo = p.Get(MonoParams::kFilterVelo) / 100.f;
    const float envAmt = p.Get(MonoParams::kEnvAmount) / 100.f, fLfo = p.Get(MonoParams::kFilterLfo) / 100.f;
    const float oscLfoInc = lfoRate(MonoParams::kOscLfoSync, MonoParams::kOscLfoRate, bpm) / fr;
    const float fltLfoInc = lfoRate(MonoParams::kFltLfoSync, MonoParams::kFltLfoRate, bpm) / fr;
    const float modDepth = p.Get(MonoParams::kModDepth) / 100.f, color = p.Get(MonoParams::kModColor) / 100.f;
    const float drive = p.Get(MonoParams::kDrive) / 100.f, dGain = 1.f + drive * 9.f, dNorm = 1.f / std::sqrt(dGain);
    const float velGain = 1.f - ampVelo + ampVelo * vel_;
    const float saw2 = p.Get(MonoParams::kSaw2) / 100.f, det2 = std::exp2(p.Get(MonoParams::kDetune) / 1200.f);
    const bool highPass = int(p.Get(MonoParams::kFilterMode)) == MonoParams::kHighPass;
    const bool useAmp = p.Get(MonoParams::kFltUseAmp) >= .5f;
    const float faC = 1.f - std::exp(-1.f / (p.Get(MonoParams::kFAttack) / 1000.f * fr * .4f));
    const float fdC = 1.f - std::exp(-1.f / (p.Get(MonoParams::kFDecay) / 1000.f * fr * .25f));
    const float frC = 1.f - std::exp(-1.f / (p.Get(MonoParams::kFRelease) / 1000.f * fr * .25f));
    const float fsus = p.Get(MonoParams::kFSustain) / 100.f;
    // mod effect: chorus (12 ms +-4, no feedback) .. flanger (2 ms +-1.5, feedback)
    const float modCenter = (12.f - 10.f * color) * fr / 1000.f, modSwing = (4.f - 2.5f * color) * fr / 1000.f;
    const float modFbAmt = .7f * color * color, modInc = (.5f - .3f * color) / fr;
    const int modN = int(modBuf_.size() / 2);
    const float dcC = 1.f - std::exp(-kTwoPi * 10.f / fr);

    float g = 0, G = 0, beta = 0; // ladder coefficients (every 8 samples)
    for (int i = 0; i < frames; ++i) {
        // envelope
        switch (stage_) {
        case 1: env_ += (1.25f - env_) * aC; if (env_ >= 1.f) { env_ = 1.f; stage_ = 2; } break;
        case 2: env_ += (sus - env_) * dC; if (std::fabs(env_ - sus) < 1e-4f) { env_ = sus; stage_ = 3; } break;
        case 3: env_ = sus; break;
        case 4: env_ += (0.f - env_) * rC; if (env_ < 1e-5f) { env_ = 0; stage_ = 0; modTail_ = float(modN); } break;
        default: break;
        }
        switch (fstage_) { // the filter's own ADSR
        case 1: fenv_ += (1.25f - fenv_) * faC; if (fenv_ >= 1.f) { fenv_ = 1.f; fstage_ = 2; } break;
        case 2: fenv_ += (fsus - fenv_) * fdC; if (std::fabs(fenv_ - fsus) < 1e-4f) { fenv_ = fsus; fstage_ = 3; } break;
        case 3: fenv_ = fsus; break;
        case 4: fenv_ += (0.f - fenv_) * frC; if (fenv_ < 1e-5f) { fenv_ = 0; fstage_ = 0; } break;
        default: break;
        }
        if (stage_ == 0) fstage_ = 0;
        // LFOs (sine)
        lfoPhase_[0] += oscLfoInc; if (lfoPhase_[0] >= 1) lfoPhase_[0] -= 1;
        lfoPhase_[1] += fltLfoInc; if (lfoPhase_[1] >= 1) lfoPhase_[1] -= 1;
        const float l1 = std::sin(lfoPhase_[0] * kTwoPi), l2 = std::sin(lfoPhase_[1] * kTwoPi);
        // glide
        if (glideT_ < 1) {
            glideT_ = glideSec_ <= 0 ? 1.f : std::min(1.f, glideT_ + 1.f / (glideSec_ * fr));
            const float t = 1.f - (1.f - glideT_) * (1.f - glideT_); // eases in
            pitch_ = glideFrom_ + (float(key_) - glideFrom_) * t;
        } else pitch_ = float(key_);

        float y = 0;
        if (stage_ != 0) {
            // oscillators
            const float note = pitch_ + pitchOff + bend_ + l1 * lfoPitch * lfoPitch * 12.f;
            const double inc = std::min(.45, 440.0 * std::pow(2.0, (note - 69.0) / 12.0) / rate);
            const float w = std::clamp(wave0 + l1 * lfoWave * .5f, 0.f, 1.f);
            const float duty = std::clamp(width0 + l1 * lfoWidth * .4f, .05f, .95f);
            const float saw = float(2.0 * phase_ - 1.0) - polyBlep(phase_, inc);
            float pulse = phase_ < duty ? 1.f : -1.f;
            pulse += polyBlep(phase_, inc);
            pulse -= polyBlep(std::fmod(phase_ + 1.0 - duty, 1.0), inc);
            float sq = subPhase_ < .5 ? 1.f : -1.f;
            sq += polyBlep(subPhase_, inc * .5);
            sq -= polyBlep(std::fmod(subPhase_ + .5, 1.0), inc * .5);
            float s2 = 0;
            if (saw2 > 0) {
                const double inc2 = std::min(.45, inc * det2);
                s2 = float(2.0 * phase2_ - 1.0) - polyBlep(phase2_, inc2);
                phase2_ += inc2; if (phase2_ >= 1) phase2_ -= 1;
            }
            phase_ += inc; if (phase_ >= 1) phase_ -= 1;
            subPhase_ += inc * .5; if (subPhase_ >= 1) subPhase_ -= 1;
            const float osc = ((1.f - w) * saw + w * pulse + saw2 * s2 + sub * sq) * .5f;

            // ladder filter (TPT, 24 dB/oct, tanh at the input), cutoff updated every 8 samples
            if ((i & 7) == 0) {
                const float oct = keyTrack * (pitch_ - 60.f) / 12.f + envAmt * (useAmp ? env_ : fenv_) * 6.f + fVelo * 3.f * (vel_ - .5f) + fLfo * 3.f * l2;
                const float fc = std::clamp(cutoff * std::exp2(oct), 20.f, fr * .45f);
                g = std::tan(3.14159265f * fc / fr);
                G = g / (1.f + g);
                beta = 1.f / (1.f + g);
            }
            const float G2 = G * G, G4 = G2 * G2;
            const float sigma = beta * (G2 * G * s_[0] + G2 * s_[1] + G * s_[2] + s_[3]);
            // (resonance thins the low-pass's bass: give some back)
            const float x = osc * fDrive * (highPass ? 1.f : 1.f + .5f * k);
            const float y4 = (G4 * x + sigma) / (1.f + k * G4);
            float u = std::tanh(x - k * y4);
            const float u0 = u;
            float st4[4];
            for (int st = 0; st < 4; ++st) {
                const float v = (u - s_[st]) * G;
                const float yy = v + s_[st];
                s_[st] = yy + v;
                u = yy;
                st4[st] = yy;
            }
            // high pass: the input less the low passes, binomially ((1 - LP)^4), the resonance kept
            if (highPass) u = u0 - 4 * st4[0] + 6 * st4[1] - 4 * st4[2] + st4[3];
            y = u / std::sqrt(fDrive) * env_ * velGain * gain;
        }
        // output drive and DC block
        if (drive > 0) y = std::tanh(y * dGain) * dNorm;
        dc_ += (y - dc_) * dcC;
        y -= dc_;
        // mod effect (stereo): two taps swinging in opposite directions
        float L = y, R = y;
        if (modDepth > 0 && modN > 4) {
            modLfo_ += modInc; if (modLfo_ >= 1) modLfo_ -= 1;
            const float m = std::sin(modLfo_ * kTwoPi);
            float wet[2];
            for (int c = 0; c < 2; ++c) {
                const float d = std::clamp(modCenter + (c ? -m : m) * modSwing, 2.f, float(modN - 3));
                float rp = float(modPos_) - d;
                if (rp < 0) rp += float(modN);
                const int ir = int(rp), i0 = ir % modN, i1 = (i0 + 1) % modN; // rp can round up to modN
                const float f = rp - float(ir);
                wet[c] = modBuf_[size_t(i0) * 2 + c] + (modBuf_[size_t(i1) * 2 + c] - modBuf_[size_t(i0) * 2 + c]) * f;
                modBuf_[size_t(modPos_) * 2 + c] = y + wet[c] * modFbAmt;
            }
            modPos_ = (modPos_ + 1) % modN;
            L = y * (1.f - .4f * modDepth) + wet[0] * .7f * modDepth;
            R = y * (1.f - .4f * modDepth) + wet[1] * .7f * modDepth;
        }
        if (stage_ == 0 && modTail_ > 0) modTail_ -= 1;
        out[2 * i] += L;
        out[2 * i + 1] += R;
    }
}

} // namespace daw
