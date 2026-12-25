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
        {"Filter env", K::Linear, -100, 100, 40, "%"},
        {"Filter decay", K::Log, 5, 3000, 300, "ms"},
        {"Attack", K::Log, 1, 3000, 5, "ms"},
        {"Decay", K::Log, 5, 5000, 300, "ms"},
        {"Sustain", K::Linear, 0, 100, 70, "%"},
        {"Release", K::Log, 5, 5000, 250, "ms"},
        {"Volume", K::Linear, -24, 6, -6, "dB"},
        // appended (songs store the values by index)
        {"Osc B wave", K::Choice, 0, 5, 0, "", {"Same as A", "Saw", "Square", "Triangle", "Alt saw", "Stairs"}},
        {"Shape target", K::Choice, 0, 3, 0, "", {"Peak time", "Half height", "Zero wait", "Peak+half"}},
        {"Shape osc", K::Choice, 0, 2, 0, "", {"A + B", "A", "B"}},
        {"Shape env", K::Linear, -100, 100, 0, "%"},
        {"Shape decay", K::Log, 5, 5000, 400, "ms"},
        {"LFO wave", K::Choice, 0, 4, 0, "", {"Sine", "Triangle", "Saw", "Square", "Random"}},
        {"LFO rate", K::Log, .05f, 30, 5, "Hz"},
        {"LFO delay", K::Linear, 0, 2000, 0, "ms"},
        {"LFO shape", K::Linear, 0, 100, 0, "%"},
        {"LFO pitch", K::Linear, 0, 200, 0, "ct"},
        {"LFO cutoff", K::Linear, 0, 100, 0, "%"},
        {"LFO amp", K::Linear, 0, 100, 0, "%"},
        {"Filter type", K::Choice, 0, 7, 0, "", {"Low pass", "Low 24 dB", "High pass", "Band pass", "Notch", "Ladder", "Diode", "Circuit"}},
        {"Filter attack", K::Log, 1, 3000, 1, "ms"},
        {"Filter sustain", K::Linear, 0, 100, 0, "%"},
        {"Filter release", K::Log, 5, 5000, 300, "ms"},
        {"Key track", K::Linear, 0, 100, 0, "%"},
        {"Vel > cutoff", K::Linear, 0, 100, 0, "%"},
        {"Unison", K::Choice, 0, 6, 0, "", {"Off", "2", "3", "4", "5", "6", "7"}},
        {"Unison detune", K::Linear, 0, 100, 20, "ct"},
        {"Width", K::Linear, 0, 100, 50, "%"},
        {"Poly", K::Toggle, 0, 1, 1},
        {"Legato", K::Toggle, 0, 1, 1, "", {}, kPoly},
        {"Porta time", K::Log, 1, 2000, 40, "ms", {}, kPoly},
        {"Sub level", K::Linear, 0, 100, 0, "%"},
        {"Sub octave", K::Choice, 0, 1, 0, "", {"-1", "-2"}},
        {"Sub wave", K::Choice, 0, 1, 0, "", {"Square", "Sine"}},
        {"Noise level", K::Linear, 0, 100, 0, "%"},
        {"Noise decay", K::Log, 5, kNoiseHold, 200, "ms"},
    };
    return ps;
}

const std::vector<HexParams::Row>& HexParams::Layout()
{
    static const std::vector<Row> rows = {
        {"Osc A", -1}, {nullptr, kWave}, {nullptr, kReflect}, {nullptr, kPeak}, {nullptr, kHalf}, {nullptr, kZero},
        {"Osc B", -1}, {nullptr, kWaveB}, {nullptr, kLevelB}, {nullptr, kOctaveB}, {nullptr, kDetuneB},
        {"Sub / noise", -1}, {nullptr, kSubLevel}, {nullptr, kSubOctave}, {nullptr, kSubWave}, {nullptr, kNoiseLevel}, {nullptr, kNoiseDecay},
        {"Unison", -1}, {nullptr, kUnison}, {nullptr, kUnisonDetune}, {nullptr, kWidth},
        {"Porta", -1}, {nullptr, kPoly}, {nullptr, kLegato}, {nullptr, kPorta},
        {"Shape mod", -1}, {nullptr, kModTarget}, {nullptr, kModOsc}, {nullptr, kShapeEnv}, {nullptr, kShapeDecay},
        {"LFO", -1}, {nullptr, kLfoWave}, {nullptr, kLfoRate}, {nullptr, kLfoDelay}, {nullptr, kLfoShape}, {nullptr, kLfoPitch},
        {nullptr, kLfoCutoff}, {nullptr, kLfoAmp},
        {"Filter", -1}, {nullptr, kFilterType}, {nullptr, kCutoff}, {nullptr, kResonance}, {nullptr, kKeyTrack}, {nullptr, kVelCutoff},
        {nullptr, kEnvAmount}, {nullptr, kFilterAttack}, {nullptr, kFilterDecay}, {nullptr, kFilterSustain}, {nullptr, kFilterRelease},
        {"Amp", -1}, {nullptr, kAttack}, {nullptr, kDecay}, {nullptr, kSustain}, {nullptr, kRelease}, {nullptr, kVolume},
    };
    return rows;
}

void HexParams::WaveShape(int wave, float shape[4])
{
    static const float shapes[5][4] = {{1, 0, 0, 0}, {1, 0, 1, 0}, {1, .5f, 0, 0}, {0, 0, 0, 0}, {0, 0, 1, .5f}}; // stb_hexwave's table
    wave = std::clamp(wave, 0, 4);
    for (int k = 0; k < 4; ++k) shape[k] = shapes[wave][k];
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
    if (i == kWave && int(v) != Custom) { // preset: reflect, peak time, half height, zero wait
        float s[4];
        WaveShape(int(v), s);
        for (int k = 0; k < 4; ++k) p_[kReflect + k].store(s[k], std::memory_order_relaxed);
    } else if (i >= kReflect && i <= kZero) p_[kWave].store(float(Custom), std::memory_order_relaxed);
}

/* ------------------------------------------------------------ voices */

HexSynth::HexSynth()
{
    HexWaveInit();
    for (Voice& v : voices_)
        for (int u = 0; u < HexParams::kMaxUnison; ++u) {
            v.a[u] = new HexWave;
            v.b[u] = new HexWave;
            hexwave_create(v.a[u], 1, 0, 0, 0);
            hexwave_create(v.b[u], 1, 0, 0, 0);
        }
    for (Voice& v : voices_) { v.sub = new HexWave; hexwave_create(v.sub, 1, 0, 1, 0); } // a square
}

HexSynth::~HexSynth()
{
    for (Voice& v : voices_)
        for (int u = 0; u < HexParams::kMaxUnison; ++u) { delete v.a[u]; delete v.b[u]; }
    for (Voice& v : voices_) delete v.sub;
}

void HexSynth::shapes(float a[4], float b[4]) const
{
    for (int k = 0; k < 4; ++k) a[k] = params_->Get(HexParams::kReflect + k);
    const int wb = int(params_->Get(HexParams::kWaveB));
    if (wb == 0) std::copy(a, a + 4, b);
    else HexParams::WaveShape(wb - 1, b);
}

namespace {

// a shape moved by m (about -1..1) on the target, kept in stb_hexwave's ranges
void modShape(const float in[4], float m, int target, float out[4])
{
    std::copy(in, in + 4, out);
    switch (target) {
    case HexParams::kTargetPeak: out[1] += m; break;
    case HexParams::kTargetHalf: out[2] += 1.5f * m; break;
    case HexParams::kTargetZero: out[3] += m; break;
    default: out[1] += .5f * m; out[2] -= m; break; // Peak + half: square -> triangle
    }
    out[1] = std::clamp(out[1], 0.f, 1.f);
    out[2] = std::clamp(out[2], -1.f, 2.f);
    out[3] = std::clamp(out[3], 0.f, 1.f);
}

// half heights above 1 are louder (stb_hexwave's advice)
float shapeGain(const float s[4]) { return s[2] > 1 ? 1 - s[2] / 4 : 1; }

bool same(const float a[4], const float b[4]) { return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3]; }

} // namespace

float HexSynth::lfoValue(Voice& v, float inc)
{
    const float ph = v.lfoPhase;
    float y;
    switch (int(params_->Get(HexParams::kLfoWave))) {
    case HexParams::kLfoTriangle: y = ph < .5f ? 4 * ph - 1 : 3 - 4 * ph; break;
    case HexParams::kLfoSaw: y = 1 - 2 * ph; break;
    case HexParams::kLfoSquare: y = ph < .5f ? 1.f : -1.f; break;
    case HexParams::kLfoRandom: y = v.lfoRand; break;
    default: y = std::sin(6.2831853f * ph); break;
    }
    v.lfoPhase += inc;
    if (v.lfoPhase >= 1) {
        v.lfoPhase -= std::floor(v.lfoPhase);
        seed_ = seed_ * 1664525u + 1013904223u; // the random LFO: a new value each cycle
        v.lfoRand = float(seed_ >> 8) / 8388608.f - 1.f;
    }
    return y;
}

void HexSynth::startVoice(Voice& v)
{
    float sa[4], sb[4];
    shapes(sa, sb);
    for (int u = 0; u < HexParams::kMaxUnison; ++u) { // the first copy at phase 0 (a clean attack), the others anywhere
        hexwave_create(v.a[u], int(sa[0]), sa[1], sa[2], sa[3]);
        hexwave_create(v.b[u], int(sb[0]), sb[1], sb[2], sb[3]);
        if (u) {
            v.a[u]->t = rnd01();
            v.b[u]->t = rnd01();
        }
    }
    hexwave_create(v.sub, 1, 0, 1, 0);
    v.subPhase = 0;
    std::copy(sa, sa + 4, v.lastA);
    std::copy(sb, sb + 4, v.lastB);
    for (auto& ch : v.ic) for (auto& st : ch) st[0] = st[1] = 0;
    for (int c = 0; c < 2; ++c) { v.ladder[c].Reset(); v.diode[c].Reset(); v.circuit[c].Reset(); }
    v.env = 0;
    v.fenv = 0;
    v.lfoPhase = 0;
    v.lfoLast = 0;
}

void HexSynth::attack(Voice& v, float velocity)
{
    v.vel = std::clamp(velocity, 0.f, 1.f);
    v.stage = 1;
    v.fstage = 1;
    v.senv = 1;
    v.nenv = 1;
    v.lfoTime = 0;
}

// Mono (Poly off): one voice, the last held key sounds; as the Wavetable synth's PORTA
void HexSynth::monoNoteOn(int key, float velocity, int from, float glideSec)
{
    Voice& v = voices_[0];
    for (int i = 1; i < kVoices; ++i)
        if (voices_[i].stage && voices_[i].stage != 4) { voices_[i].held = false; voices_[i].stage = 4; } // poly leftovers fade
    const bool legato = params_->Get(HexParams::kLegato) >= .5f;
    const bool sounding = v.stage != 0;
    const bool overlapping = nHeld_ > 0 && v.stage && v.stage != 4;
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = std::min(n, 15);
    held_[nHeld_++] = key;

    if (!sounding) startVoice(v);
    float sec = 0;
    if (from >= 0) { v.pitch = float(from); sec = std::max(glideSec, .001f); }                    // Note Glide effect
    else if (sounding && (!legato || overlapping)) sec = params_->Get(HexParams::kPorta) / 1000.f; // legato: glide only when notes overlap
    else v.pitch = float(key);
    v.key = key;
    v.target = float(key);
    v.glide = sec > 0 ? std::fabs(v.target - v.pitch) / sec : 0;
    if (sec <= 0) v.pitch = v.target;
    v.held = true;
    if (!(legato && overlapping)) attack(v, velocity);
    v.age = ++counter_;
}

void HexSynth::monoNoteOff(int key)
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
        v.glide = std::fabs(v.target - v.pitch) / std::max(params_->Get(HexParams::kPorta) / 1000.f, .001f);
        if (params_->Get(HexParams::kLegato) < .5f) attack(v, v.vel);
    } else {
        v.held = false;
        v.stage = 4;
    }
}

void HexSynth::NoteOn(int key, float velocity, int from, float glideSec)
{
    if (!params_) return;
    if (params_->Get(HexParams::kPoly) < .5f) { monoNoteOn(key, velocity, from, glideSec); return; }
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
    if (!v->stage) startVoice(*v); // a retrigger keeps the oscillators running: no click
    v->key = key;
    v->target = float(key);
    v->pitch = from >= 0 ? float(from) : float(key); // a glide from a note no longer sounding starts at its pitch
    v->glide = from >= 0 ? std::fabs(v->target - v->pitch) / std::max(glideSec, .001f) : 0;
    v->held = true;
    attack(*v, velocity);
    v->age = ++counter_;
}

void HexSynth::NoteOff(int key)
{
    if (params_ && params_->Get(HexParams::kPoly) < .5f) { monoNoteOff(key); return; }
    for (Voice& v : voices_)
        if (v.stage && v.stage != 4 && v.held && v.key == key) { v.held = false; v.stage = 4; }
}

void HexSynth::ReleaseAll()
{
    nHeld_ = 0;
    for (Voice& v : voices_)
        if (v.stage && v.stage != 4) { v.held = false; v.stage = 4; }
}

void HexSynth::Kill()
{
    nHeld_ = 0;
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
    float baseA[4], baseB[4];
    shapes(baseA, baseB);

    const float levelB = p.Get(HexParams::kLevelB) / 100.f;
    const float octB = float(int(p.Get(HexParams::kOctaveB)) - 2), detB = p.Get(HexParams::kDetuneB);
    const float ratioB = std::pow(2.f, octB + detB / 1200.f);
    const float sr = float(rate);
    auto coef = [&](float ms) { return 1.f - std::exp(-1.f / std::max(1.f, ms / 1000.f * sr)); };
    auto mult = [&](float ms) { return std::exp(-1.f / std::max(1.f, ms / 1000.f * sr)); }; // per sample, time constant ms
    // amp envelope: linear attack; decay 99 % of the way to sustain in the set time; release to -60 dB in the set time
    const float att = 1.f / std::max(1.f, p.Get(HexParams::kAttack) / 1000.f * sr);
    const float dec = coef(p.Get(HexParams::kDecay) / 4.6f), rel = coef(p.Get(HexParams::kRelease) / 6.9f);
    const float sus = p.Get(HexParams::kSustain) / 100.f;
    const float vol = std::pow(10.f, p.Get(HexParams::kVolume) / 20);
    // filter
    const int ftype = int(p.Get(HexParams::kFilterType));
    const float cutoff = p.Get(HexParams::kCutoff), envAmt = p.Get(HexParams::kEnvAmount) / 100.f * 5; // +-5 octaves
    const float k = 2.f - 1.95f * p.Get(HexParams::kResonance) / 100.f;                                 // 1/Q
    const float reso = p.Get(HexParams::kResonance) / 100.f; // Acid's filters (Ladder, Diode, Circuit)
    const float fatt = 1.f / std::max(1.f, p.Get(HexParams::kFilterAttack) / 1000.f * sr);
    const float fdec = mult(p.Get(HexParams::kFilterDecay) / 3), fsus = p.Get(HexParams::kFilterSustain) / 100.f;
    const float frel = mult(p.Get(HexParams::kFilterRelease) / 3);
    const float keyTrack = p.Get(HexParams::kKeyTrack) / 100.f, velCut = p.Get(HexParams::kVelCutoff) / 100.f * 3; // octaves
    // unison and stereo
    const int uni = int(p.Get(HexParams::kUnison)) + 1;
    const float uniDet = p.Get(HexParams::kUnisonDetune), width = p.Get(HexParams::kWidth) / 100.f;
    float uRatio[HexParams::kMaxUnison] = {}, uL[HexParams::kMaxUnison] = {}, uR[HexParams::kMaxUnison] = {}, bL = 1, bR = 1;
    auto pan = [](float x, float& l, float& r) { const float th = (x + 1) * .7853982f; l = std::cos(th) * 1.4142136f; r = std::sin(th) * 1.4142136f; }; // -1..1, equal power
    const float uniGain = 1.f / std::sqrt(float(uni));
    for (int u = 0; u < uni; ++u) {
        const float x = uni > 1 ? 2.f * u / float(uni - 1) - 1 : 0; // -1..1 across the copies
        uRatio[u] = std::exp2(uniDet * .5f * x / 1200.f);
        pan(width * x, uL[u], uR[u]);
        uL[u] *= uniGain;
        uR[u] *= uniGain;
    }
    float aL = uL[0], aR = uR[0];
    if (uni == 1) { pan(-width * .5f, aL, aR); pan(width * .5f, bL, bR); } // no unison: A left, B right
    // shape mod and LFO
    const int target = int(p.Get(HexParams::kModTarget)), modOsc = int(p.Get(HexParams::kModOsc));
    const float shapeEnv = p.Get(HexParams::kShapeEnv) / 100.f, lfoShape = p.Get(HexParams::kLfoShape) / 100.f;
    const float lfoPitch = p.Get(HexParams::kLfoPitch) / 1200.f, lfoCut = p.Get(HexParams::kLfoCutoff) / 100.f * 4; // octaves
    const float lfoAmp = p.Get(HexParams::kLfoAmp) / 100.f;
    const float lfoInc = p.Get(HexParams::kLfoRate) / sr;
    const int lfoDelay = int(p.Get(HexParams::kLfoDelay) / 1000.f * sr);
    const bool lfoOn = lfoShape > 0 || lfoPitch > 0 || lfoCut > 0 || lfoAmp > 0;
    const float shapeDecay = std::max(1.f, p.Get(HexParams::kShapeDecay) / 1000.f / 3 * sr);
    // sub and noise (into the filter, at the level of oscillator A)
    const float subLevel = p.Get(HexParams::kSubLevel) / 100.f, subDiv = int(p.Get(HexParams::kSubOctave)) ? 4.f : 2.f;
    const bool subSine = int(p.Get(HexParams::kSubWave)) == 1;
    const float noiseLevel = p.Get(HexParams::kNoiseLevel) / 100.f * .5f; // white noise is loud: half
    const float noiseDec = p.Get(HexParams::kNoiseDecay) >= HexParams::kNoiseHold - .5f ? 1.f : mult(p.Get(HexParams::kNoiseDecay) / 3);

    constexpr int kChunk = 64;
    float bufA[kChunk], bufB[kChunk], mixL[kChunk], mixR[kChunk];
    for (Voice& v : voices_) {
        if (!v.stage) continue;
        for (int done = 0; done < frames && v.stage;) {
            const int n = std::min(kChunk, frames - done);
            if (v.pitch != v.target) { // glide, per chunk
                const float d = v.glide * n / sr;
                v.pitch = std::fabs(v.target - v.pitch) <= d ? v.target : v.pitch + (v.target > v.pitch ? d : -d);
            }
            if (v.stage == 4 && v.fstage != 3) v.fstage = 3; // the filter envelope releases with the note
            // the LFO once per chunk, faded in over its delay
            float lfo = 0;
            if (lfoOn) {
                const float fade = lfoDelay > 0 ? std::min(1.f, float(v.lfoTime) / float(lfoDelay)) : 1.f;
                lfo = lfoValue(v, lfoInc * n) * fade;
            }
            v.lfoTime = std::min(v.lfoTime + n, 1 << 30);
            // the shape: base + envelope + LFO (stb_hexwave takes a change at the next cycle: no clicks)
            const float m = shapeEnv * v.senv + lfoShape * lfo;
            v.senv *= std::exp(-float(n) / shapeDecay);
            float sa[4], sb[4];
            if (modOsc != HexParams::kOscB) modShape(baseA, m, target, sa); else std::copy(baseA, baseA + 4, sa);
            if (modOsc != HexParams::kOscA) modShape(baseB, m, target, sb); else std::copy(baseB, baseB + 4, sb);
            if (!same(sa, v.lastA)) { for (HexWave* o : v.a) hexwave_change(o, int(sa[0]), sa[1], sa[2], sa[3]); std::copy(sa, sa + 4, v.lastA); }
            if (!same(sb, v.lastB)) { for (HexWave* o : v.b) hexwave_change(o, int(sb[0]), sb[1], sb[2], sb[3]); std::copy(sb, sb + 4, v.lastB); }
            const float mixNorm = 1.f / (1 + levelB), gA = shapeGain(sa) * mixNorm, gB = shapeGain(sb) * levelB * mixNorm;

            // the oscillators: every unison copy of A and B, panned, into mixL / mixR
            const float hz = 440.f * std::pow(2.f, (v.pitch - 69 + bend_) / 12.f + lfoPitch * lfo);
            std::fill(mixL, mixL + n, 0.f);
            std::fill(mixR, mixR + n, 0.f);
            for (int u = 0; u < uni; ++u) {
                const float fa = std::min(hz * uRatio[u] / sr, .45f), fb = std::min(hz * uRatio[u] * ratioB / sr, .45f);
                hexwave_generate_samples(bufA, n, v.a[u], fa);
                const float la = gA * (uni == 1 ? aL : uL[u]), ra = gA * (uni == 1 ? aR : uR[u]);
                for (int i = 0; i < n; ++i) { mixL[i] += bufA[i] * la; mixR[i] += bufA[i] * ra; }
                if (gB > 0) {
                    hexwave_generate_samples(bufB, n, v.b[u], fb);
                    const float lb = gB * (uni == 1 ? bL : uL[u]), rb = gB * (uni == 1 ? bR : uR[u]);
                    for (int i = 0; i < n; ++i) { mixL[i] += bufB[i] * lb; mixR[i] += bufB[i] * rb; }
                }
            }
            if (subLevel > 0) { // the sub: one copy, in the middle
                const float fs = std::min(hz / subDiv / sr, .45f);
                if (subSine) {
                    for (int i = 0; i < n; ++i) {
                        bufA[i] = std::sin(6.2831853f * v.subPhase);
                        v.subPhase += fs;
                        if (v.subPhase >= 1) v.subPhase -= 1;
                    }
                } else hexwave_generate_samples(bufA, n, v.sub, fs);
                const float gs = subLevel * mixNorm;
                for (int i = 0; i < n; ++i) { mixL[i] += bufA[i] * gs; mixR[i] += bufA[i] * gs; }
            }
            if (noiseLevel > 0 && v.nenv > 1e-4f) { // the noise: left and right partly apart with Width
                for (int i = 0; i < n; ++i) {
                    const float n1 = rnd01() * 2 - 1, n2 = rnd01() * 2 - 1, g = noiseLevel * v.nenv;
                    mixL[i] += n1 * g;
                    mixR[i] += (n1 + (n2 - n1) * width * .5f) * g;
                    v.nenv *= noiseDec;
                }
            }
            // filter coefficients once per chunk: cutoff + envelope + key track + velocity + LFO
            const float oct = envAmt * v.fenv + keyTrack * (v.pitch - 60) / 12.f + velCut * (v.vel - 1) + lfoCut * lfo;
            const float fc = std::clamp(cutoff * std::exp2(oct), 20.f, sr * .45f);
            const float g = std::tan(3.14159265f * fc / sr), a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            // low pass 24: the first stage without resonance (two resonant stages would peak far too loud)
            const float k0 = ftype == HexParams::kLowPass24 ? 1.4142136f : k;
            const float b1 = 1.f / (1.f + g * (g + k0)), b2 = g * b1, b3 = g * b2;
            const float t0 = 1 - lfoAmp * (.5f + .5f * v.lfoLast), t1 = 1 - lfoAmp * (.5f + .5f * lfo); // tremolo, ramped
            v.lfoLast = lfo;
            for (int i = 0; i < n; ++i) {
                switch (v.stage) { // amp envelope
                case 1: v.env += att; if (v.env >= 1) { v.env = 1; v.stage = 2; } break;
                case 2: v.env += (sus - v.env) * dec; if (std::fabs(v.env - sus) < 1e-4f) v.stage = 3; break;
                case 3: v.env = sus; break;
                case 4: v.env -= v.env * rel; if (v.env < 1e-3f) v.stage = 0; break;
                }
                switch (v.fstage) { // filter envelope
                case 1: v.fenv += fatt; if (v.fenv >= 1) { v.fenv = 1; v.fstage = 2; } break;
                case 2: v.fenv = fsus + (v.fenv - fsus) * fdec; break;
                default: v.fenv *= frel; break;
                }
                const float gain = v.env * v.vel * vol * (t0 + (t1 - t0) * float(i) / float(n));
                const float xs[2] = {mixL[i], mixR[i]};
                for (int c = 0; c < 2; ++c) {
                    auto svf = [](float x, float* s, float& band, float c1, float c2, float c3) { // one state-variable stage: low pass out, band pass in `band`
                        const float v3 = x - s[1], v1 = c1 * s[0] + c2 * v3, v2 = s[1] + c2 * s[0] + c3 * v3;
                        s[0] = 2 * v1 - s[0];
                        s[1] = 2 * v2 - s[1];
                        band = v1;
                        return v2;
                    };
                    float band, y;
                    const float x = xs[c];
                    if (ftype >= HexParams::kLadder) { // Acid's, at about the others' level (resonance takes theirs)
                        y = ftype == HexParams::kCircuit ? v.circuit[c].Process(x, fc, reso, sr) * 1.4f
                          : ftype == HexParams::kDiode   ? v.diode[c].Process(x, fc, reso, sr) * (1.6f + 2.2f * reso)
                                                         : v.ladder[c].Process(x, fc, reso, sr) * (1.3f + 1.1f * reso);
                        out[2 * (done + i) + c] += y * gain;
                        continue;
                    }
                    const float low = svf(x, v.ic[c][0], band, b1, b2, b3);
                    switch (ftype) {
                    case HexParams::kLowPass24: { float bb; y = svf(low, v.ic[c][1], bb, a1, a2, a3); break; }
                    case HexParams::kHighPass: y = x - k * band - low; break;
                    case HexParams::kBandPass: y = band; break;
                    case HexParams::kNotch: y = x - k * band; break;
                    default: y = low; break;
                    }
                    out[2 * (done + i) + c] += y * gain;
                }
                if (!v.stage) break;
            }
            done += n;
        }
    }
}

void HexWavePreview(const HexParams& p, float* out, int n, int osc)
{
    HexWaveInit();
    float s[4];
    for (int k = 0; k < 4; ++k) s[k] = p.Get(HexParams::kReflect + k);
    if (osc == 1 && int(p.Get(HexParams::kWaveB)) > 0) HexParams::WaveShape(int(p.Get(HexParams::kWaveB)) - 1, s);
    HexWave w;
    hexwave_create(&w, int(s[0]), s[1], s[2], s[3]);
    // run a few cycles first so the bandlimiting overlap has settled, then keep the last one
    std::vector<float> tmp(size_t(n) * 3);
    hexwave_generate_samples(tmp.data(), int(tmp.size()), &w, 1.f / float(n));
    std::copy(tmp.end() - n, tmp.end(), out);
}

} // namespace daw
