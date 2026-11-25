#include "audio/NoiseGen.h"
#include <algorithm>
#include <cmath>

namespace daw {

namespace {
constexpr float kPi = 3.14159265358979f;
// each type's level, measured so the continuous ones sound about as loud as each other (RMS ~0.2)
const float kTypeGain[NoiseGenParams::kTypes] = {.42f, .72f, 1.2f, .85f, .7f, 1.f, 1.2f, 1.5f, .35f, 2.2f, 2.5f, 1.1f, 1.3f};
}

/* ------------------------------------------------------------ parameters */

const std::vector<ParamInfo>& NoiseGenParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Type", K::Choice, 0, kTypes - 1, 0, "",
         {"White", "Pink", "Brown", "Blue", "Violet", "Grey", "Velvet", "Crackle", "Digital", "Pitched", "Wind", "Ocean", "Rain"}},
        {"Density", K::Linear, 0, 100, 50, "%"},
        {"Speed", K::Linear, 0, 100, 50, "%"},
        {"Resonance", K::Linear, 0, 100, 50, "%"},
        {"Width", K::Linear, 0, 100, 60, "%"},
        {"Cutoff", K::Log, 50, 20000, 20000, "Hz"},
        {"Filter reso", K::Linear, 0, 100, 0, "%"},
        {"Key track", K::Linear, 0, 100, 0, "%"},
        {"High pass", K::Log, 20, 10000, 20, "Hz"},
        {"Attack", K::Log, 1, 5000, 5, "ms"},
        {"Decay", K::Log, 5, 10000, 500, "ms"},
        {"Sustain", K::Linear, 0, 100, 100, "%"},
        {"Release", K::Log, 5, 10000, 300, "ms"},
        {"Velocity", K::Linear, 0, 100, 60, "%"},
        {"Volume", K::Linear, -24, 6, -6, "dB"},
    };
    return ps;
}

void NoiseGenParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void NoiseGenParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

/* ------------------------------------------------------------ voices */

void NoiseGenSynth::NoteOn(int key, float velocity)
{
    if (!params_) return;
    Voice* v = nullptr;
    for (Voice& x : voices_)
        if (x.stage && x.key == key) { v = &x; break; } // the same key: that voice again
    if (!v)
        for (Voice& x : voices_)
            if (!x.stage) { v = &x; break; }
    if (!v) { // steal: the oldest releasing, else the oldest
        for (Voice& x : voices_)
            if (x.stage == 3 && (!v || x.age < v->age)) v = &x;
        if (!v) v = &*std::min_element(std::begin(voices_), std::end(voices_), [](const Voice& a, const Voice& b) { return a.age < b.age; });
    }
    if (!v->stage) {
        *v = Voice{};
        v->swell = float(counter_ % 7) * .9f; // voices' waves / gusts not in step
    }
    v->key = key;
    v->vel = std::clamp(velocity, 0.f, 1.f);
    v->held = true;
    v->stage = 1;
    v->age = ++counter_;
}

void NoiseGenSynth::NoteOff(int key)
{
    for (Voice& v : voices_)
        if (v.stage && v.stage != 3 && v.held && v.key == key) { v.held = false; v.stage = 3; }
}

void NoiseGenSynth::ReleaseAll()
{
    for (Voice& v : voices_)
        if (v.stage && v.stage != 3) { v.held = false; v.stage = 3; }
}

void NoiseGenSynth::Kill()
{
    for (Voice& v : voices_) v.stage = 0;
}

int NoiseGenSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.stage != 0;
    return n;
}

float NoiseGenSynth::white()
{
    seed_ = seed_ * 1664525u + 1013904223u;
    return float(seed_ >> 8) / 8388608.f - 1.f;
}

namespace {

// RBJ biquads
void setBand(float& b0, float& b1, float& b2, float& a1, float& a2, float fc, float q, float sr)
{
    const float w = 2 * kPi * std::clamp(fc, 10.f, sr * .45f) / sr, al = std::sin(w) / (2 * q), a0 = 1 + al;
    b0 = al / a0; b1 = 0; b2 = -al / a0; a1 = -2 * std::cos(w) / a0; a2 = (1 - al) / a0;
}
void setShelfPeak(float& b0, float& b1, float& b2, float& a1, float& a2, int kind, float fc, float db, float q, float sr)
{
    const float A = std::pow(10.f, db / 40), w = 2 * kPi * fc / sr, c = std::cos(w), s = std::sin(w);
    float B0, B1, B2, A0, A1, A2;
    if (kind == 0) { // low shelf (S = 1)
        const float al = s / 2 * std::sqrt(2.f), sq = 2 * std::sqrt(A) * al;
        B0 = A * ((A + 1) - (A - 1) * c + sq); B1 = 2 * A * ((A - 1) - (A + 1) * c); B2 = A * ((A + 1) - (A - 1) * c - sq);
        A0 = (A + 1) + (A - 1) * c + sq; A1 = -2 * ((A - 1) + (A + 1) * c); A2 = (A + 1) + (A - 1) * c - sq;
    } else if (kind == 2) { // high shelf
        const float al = s / 2 * std::sqrt(2.f), sq = 2 * std::sqrt(A) * al;
        B0 = A * ((A + 1) + (A - 1) * c + sq); B1 = -2 * A * ((A - 1) + (A + 1) * c); B2 = A * ((A + 1) + (A - 1) * c - sq);
        A0 = (A + 1) - (A - 1) * c + sq; A1 = 2 * ((A - 1) - (A + 1) * c); A2 = (A + 1) - (A - 1) * c - sq;
    } else { // peaking
        const float al = s / (2 * q);
        B0 = 1 + al * A; B1 = -2 * c; B2 = 1 - al * A; A0 = 1 + al / A; A1 = -2 * c; A2 = 1 - al / A;
    }
    b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
}

} // namespace

// One sample of the type. hz: the note (Digital, Pitched); speed: the Wind / Ocean / gust rate (Hz)
float NoiseGenSynth::sample(Gen& g, int type, float hz, float sr, float density, float reso, float speedPhase, float& aux)
{
    const float w = white();
    auto pink = [&] { // Paul Kellet's refined pink filter
        float* b = g.pink;
        b[0] = .99886f * b[0] + w * .0555179f;
        b[1] = .99332f * b[1] + w * .0750759f;
        b[2] = .96900f * b[2] + w * .1538520f;
        b[3] = .86650f * b[3] + w * .3104856f;
        b[4] = .55000f * b[4] + w * .5329522f;
        b[5] = -.7616f * b[5] - w * .0168980f;
        const float p = b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + w * .5362f;
        b[6] = w * .115926f;
        return p * .11f;
    };
    switch (type) {
    case NoiseGenParams::kWhite: return w;
    case NoiseGenParams::kPink: return pink() * 1.7f;
    case NoiseGenParams::kBrown: g.brown = (g.brown + .02f * w) / 1.02f; return g.brown * 3.5f * .9f;
    case NoiseGenParams::kBlue: { const float p = pink(), d = p - g.prevPink; g.prevPink = p; return d * 2.6f; }
    case NoiseGenParams::kViolet: { const float d = w - g.prevWhite; g.prevWhite = w; return d * .5f; }
    case NoiseGenParams::kGrey: { float x = w; for (Biquad& b : g.grey) x = b.run(x); return x * .32f; }
    case NoiseGenParams::kVelvet: { // sparse +-1 impulses, 100 .. 6000 a second
        const float p = (100.f * std::pow(60.f, density)) / sr;
        if (white() * .5f + .5f >= p) return 0.f;
        return (w >= 0 ? 1.f : -1.f) * std::min(1.f, .35f / std::sqrt(p));
    }
    case NoiseGenParams::kCrackle: { // vinyl: random clicks (2 .. 300 a second), a faint hiss
        const float p = (2.f * std::pow(150.f, density)) / sr;
        if (white() * .5f + .5f < p) { const float a = white(); g.click += a * a * a * 1.6f; }
        const float c = g.click;
        g.click *= .55f;                              // each click: a few samples
        g.clickHp += (c - g.clickHp) * .3f;           // a little rounding
        return (c - g.clickHp * .5f) + w * .02f;
    }
    case NoiseGenParams::kDigital: { // sample-and-hold at twice the note's frequency: a playable lo-fi buzz
        g.holdPhase += 2 * hz / sr;
        if (g.holdPhase >= 1) { g.holdPhase -= std::floor(g.holdPhase); g.hold = w; }
        return g.hold;
    }
    case NoiseGenParams::kPitched: { // a resonant band at the note
        const float q = 2.f * std::pow(150.f, reso); // 2 .. 300
        return g.band[0].run(w) * std::sqrt(q) * .9f;
    }
    case NoiseGenParams::kWind: { // pink through a band that wanders; gusts
        if (white() * .5f + .5f < 3.f / sr) g.driftT = white(); // a new direction now and then
        g.drift += (g.driftT - g.drift) * (.4f / sr) * (1 + aux);
        const float gust = .55f + .45f * std::sin(speedPhase) * std::sin(speedPhase * .37f + 1.3f);
        return g.band[0].run(pink() * 1.7f) * gust * 2.2f;
    }
    case NoiseGenParams::kOcean: { // brown and pink, swelling and darkening with each wave
        const float s = .5f - .5f * std::cos(speedPhase);
        aux = s; // the voice darkens with it
        g.brown = (g.brown + .02f * w) / 1.02f;
        return (g.brown * 3.f + pink() * .9f * s) * (.15f + .85f * s * s);
    }
    case NoiseGenParams::kRain: { // droplets (bright clicks of random size) on a soft pink bed
        const float p = (20.f * std::pow(60.f, density)) / sr;
        if (white() * .5f + .5f < p) g.click += white() * (.3f + .7f * (white() * .5f + .5f));
        const float c = g.click;
        g.click *= .82f;
        const float hpd = c - g.clickHp;
        g.clickHp += hpd * .25f;
        return hpd * 1.4f + pink() * .25f;
    }
    }
    return w;
}

void NoiseGenSynth::Render(float* out, int frames, int rate)
{
    if (!params_ || rate <= 0) return;
    const NoiseGenParams& p = *params_;
    const float sr = float(rate);
    const int type = std::clamp(int(p.Get(NoiseGenParams::kType)), 0, NoiseGenParams::kTypes - 1);
    const float density = p.Get(NoiseGenParams::kDensity) / 100.f, reso = p.Get(NoiseGenParams::kResonance) / 100.f;
    const float speed = .05f * std::pow(16.f, p.Get(NoiseGenParams::kSpeed) / 100.f) * 2.f; // Hz: 0.1 .. 1.6
    const float width = p.Get(NoiseGenParams::kWidth) / 100.f;
    const float cutoff = p.Get(NoiseGenParams::kCutoff), fk = 2.f - 1.95f * p.Get(NoiseGenParams::kFilterReso) / 100.f;
    const float keyTrack = p.Get(NoiseGenParams::kKeyTrack) / 100.f;
    const float hpK = 1 - std::exp(-2 * kPi * p.Get(NoiseGenParams::kHighPass) / sr);
    auto coef = [&](float ms) { return 1.f - std::exp(-1.f / std::max(1.f, ms / 1000.f * sr)); };
    const float att = 1.f / std::max(1.f, p.Get(NoiseGenParams::kAttack) / 1000.f * sr);
    const float dec = coef(p.Get(NoiseGenParams::kDecay) / 4.6f), rel = coef(p.Get(NoiseGenParams::kRelease) / 6.9f);
    const float sus = p.Get(NoiseGenParams::kSustain) / 100.f, velS = p.Get(NoiseGenParams::kVelocity) / 100.f;
    const float vol = std::pow(10.f, p.Get(NoiseGenParams::kVolume) / 20.f) * kTypeGain[type];
    if (greyRate_ != rate) { // grey: the inverse of the ear's equal-loudness curve, roughly
        greyRate_ = rate;
        for (Voice& v : voices_)
            for (Gen& g : v.g) {
                setShelfPeak(g.grey[0].b0, g.grey[0].b1, g.grey[0].b2, g.grey[0].a1, g.grey[0].a2, 0, 250, 12, 0, sr);
                setShelfPeak(g.grey[1].b0, g.grey[1].b1, g.grey[1].b2, g.grey[1].a1, g.grey[1].a2, 1, 3500, -8, .8f, sr);
                setShelfPeak(g.grey[2].b0, g.grey[2].b1, g.grey[2].b2, g.grey[2].a1, g.grey[2].a2, 2, 10000, 6, 0, sr);
            }
    }
    for (Voice& v : voices_) {
        if (!v.stage) continue;
        if (v.g[0].grey[0].b0 == 1 && v.g[0].grey[0].a1 == 0) greyRate_ = 0; // a fresh voice: its grey filters next block
        const float hz = 440.f * std::exp2((float(v.key) - 69 + bend_) / 12.f);
        // per block: the band filters (Pitched: the note; Wind: its wandering centre)
        for (Gen& g : v.g) {
            Biquad& b = g.band[0];
            if (type == NoiseGenParams::kPitched) setBand(b.b0, b.b1, b.b2, b.a1, b.a2, hz, 2.f * std::pow(150.f, reso), sr);
            else if (type == NoiseGenParams::kWind) setBand(b.b0, b.b1, b.b2, b.a1, b.a2, 550.f * std::exp2(g.drift * 1.6f), 1.f + reso * 6.f, sr);
        }
        float aux = 0;
        const float lpBase = cutoff * std::exp2(keyTrack * (float(v.key) - 60) / 12.f);
        const float gainV = (1 - velS + velS * v.vel) * vol;
        for (int i = 0; i < frames; ++i) {
            switch (v.stage) {
            case 1: v.env += att; if (v.env >= 1) { v.env = 1; v.stage = 2; } break;
            case 2: v.env += (sus - v.env) * dec; break;
            case 3: v.env -= v.env * rel; if (v.env < 1e-4f) v.stage = 0; break;
            }
            v.swell += 2 * kPi * speed / sr;
            if (v.swell > 2 * kPi * 1000) v.swell -= 2 * kPi * 1000;
            float aux2 = speed;
            const float a = sample(v.g[0], type, hz, sr, density, reso, v.swell, aux2);
            aux = aux2;
            float bS = speed;
            const float b = sample(v.g[1], type, hz, sr, density, reso, v.swell + .4f, bS);
            float s[2] = {a, a + (b - a) * width}; // width: the right side its own noise
            // low pass (an Ocean wave opens it as it swells), high pass
            const float fc = std::clamp(lpBase * (type == NoiseGenParams::kOcean ? .25f + .75f * aux : 1.f), 20.f, sr * .45f);
            const float gq = std::tan(kPi * fc / sr), a1 = 1 / (1 + gq * (gq + fk)), a2 = gq * a1, a3 = gq * a2;
            for (int c = 0; c < 2; ++c) {
                if (fc < sr * .44f || fk < 1.9f) {
                    float* st = v.svf[c];
                    const float v3 = s[c] - st[1], v1 = a1 * st[0] + a2 * v3, v2 = st[1] + a2 * st[0] + a3 * v3;
                    st[0] = 2 * v1 - st[0];
                    st[1] = 2 * v2 - st[1];
                    s[c] = v2;
                }
                v.hp[c] += (s[c] - v.hp[c]) * hpK;
                s[c] -= v.hp[c];
            }
            const float gg = v.env * gainV;
            out[2 * i] += s[0] * gg;
            out[2 * i + 1] += s[1] * gg;
            if (!v.stage) break;
        }
    }
}

} // namespace daw
