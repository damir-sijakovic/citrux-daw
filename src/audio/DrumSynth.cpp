#include "audio/DrumSynth.h"
#include <algorithm>
#include <cmath>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr double kTwoPi = 6.283185307179586;
constexpr int kFirstGm = 35, kLastGm = 81;

const char* const kGm[kLastGm - kFirstGm + 1] = {
    "Acoustic Bass Drum", "Bass Drum 1", "Side Stick", "Acoustic Snare", "Hand Clap", "Electric Snare", "Low Floor Tom",
    "Closed Hi Hat", "High Floor Tom", "Pedal Hi-Hat", "Low Tom", "Open Hi-Hat", "Low-Mid Tom", "Hi Mid Tom",
    "Crash Cymbal 1", "High Tom", "Ride Cymbal 1", "Chinese Cymbal", "Ride Bell", "Tambourine", "Splash Cymbal",
    "Cowbell", "Crash Cymbal 2", "Vibraslap", "Ride Cymbal 2", "Hi Bongo", "Low Bongo", "Mute Hi Conga",
    "Open Hi Conga", "Low Conga", "High Timbale", "Low Timbale", "High Agogo", "Low Agogo", "Cabasa", "Maracas",
    "Short Whistle", "Long Whistle", "Short Guiro", "Long Guiro", "Claves", "Hi Wood Block", "Low Wood Block",
    "Mute Cuica", "Open Cuica", "Mute Triangle", "Open Triangle"};

const char* const kModelNames[kDrumModels] = {"Kick", "Snare", "Clap", "Closed hat", "Open hat", "Cymbal", "Tom",
                                              "Rim", "Cowbell", "Shaker", "Clave", "Zap", "Conga", "Timbale", "Bell",
                                              "Tambourine", "Whistle", "Guiro", "Wood block", "Cuica", "Vibraslap"};

std::vector<const char*> keyChoices()
{
    static std::vector<std::string> names;
    static std::vector<const char*> out;
    if (out.empty()) {
        names.push_back("None");
        for (int k = kFirstGm; k <= kLastGm; ++k) names.push_back(std::to_string(k) + " " + kGm[k - kFirstGm]);
        for (const auto& n : names) out.push_back(n.c_str());
    }
    return out;
}

// 808-style metal: six square oscillators (Hz), detuned against each other
constexpr double kMetal[6] = {205.3, 304.4, 369.6, 522.7, 540.0, 800.0};

float drive(float x, float d) { return d <= 0 ? x : (1 - d) * x + d * std::tanh(2.5f * x); }

// every model to about the same peak (0.9) at Level 0 dB (measured over many hits)
constexpr float kModelGain[kDrumModels] = {.80f, .54f, .57f, .79f, .62f, .90f, .65f, 1.09f, .31f, .91f, .73f, .90f,
                                           0.39f, 0.34f, 0.719f, 0.592f, 0.653f, 0.376f, 0.536f, 0.976f, 0.58f};

} // namespace

const std::vector<ParamInfo>& DrumPadParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Model", K::Choice, 0, kDrumModels - 1, 0, "", std::vector<const char*>(kModelNames, kModelNames + kDrumModels)},
        {"Key", K::Choice, 0, float(kLastGm - kFirstGm + 1), 0, "", keyChoices()},
        {"Level", K::Linear, -36, 12, 0, "dB"},
        {"Pan", K::Linear, -100, 100, 0, ""},
        {"Tune", K::Linear, -24, 24, 0, "st"},
        {"Decay", K::Log, 10, 4000, 300, "ms"},
        {"Tone", K::Linear, 0, 100, 50, "%"},
        {"Snap", K::Linear, 0, 100, 50, "%"},
        {"Drive", K::Linear, 0, 100, 0, "%"},
        {"Velocity", K::Linear, 0, 100, 70, "%"},
        {"Choke", K::Choice, 0, 8, 0, "", {"Off", "Group 1", "Group 2", "Group 3", "Group 4", "Group 5", "Group 6", "Group 7", "Group 8"}},
        {"High pass", K::Log, 20, 4000, 20, "Hz"},
    };
    return ps;
}

int DrumPadParams::KeyOf(float keyParam)
{
    const int i = int(std::lround(keyParam));
    return i <= 0 ? -1 : kFirstGm + i - 1;
}

float DrumPadParams::KeyParam(int key) { return key < kFirstGm || key > kLastGm ? 0.f : float(key - kFirstGm + 1); }

const char* DrumPadParams::GmName(int key) { return key < kFirstGm || key > kLastGm ? nullptr : kGm[key - kFirstGm]; }

float DrumPadParams::DefaultDecay(int model)
{
    static const float d[kDrumModels] = {140, 220, 180, 145, 860, 2000, 1350, 25, 230, 140, 70, 260,
                                         300, 1000, 800, 275, 400, 300, 70, 400, 3700};
    return d[std::clamp(model, 0, kDrumModels - 1)];
}

const std::vector<ParamInfo>& DrumPadParams::Flat()
{
    static std::vector<std::string> names;
    static const std::vector<ParamInfo> flat = [] {
        std::vector<ParamInfo> v;
        names.reserve(size_t(DrumKit::kPads * kCount));
        for (int p = 0; p < DrumKit::kPads; ++p)
            for (int i = 0; i < kCount; ++i) {
                names.push_back("Pad " + std::to_string(p + 1) + " " + Params()[size_t(i)].name);
                ParamInfo info = Params()[size_t(i)];
                info.name = names.back().c_str();
                v.push_back(info);
            }
        return v;
    }();
    return flat;
}

bool DrumPadParams::Automatable(int flatIndex)
{
    const int i = flatIndex % kCount;
    return flatIndex >= 0 && flatIndex < DrumKit::kPads * kCount && i != kModel && i != kKey && i != kChoke;
}

/* ------------------------------------------------------------ the kit */

void DrumKit::Set(int pad, int i, float v)
{
    if (pad < 0 || pad >= kPads || i < 0 || i >= DrumPadParams::kCount) return;
    const ParamInfo& p = DrumPadParams::Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[pad][i].store(v, std::memory_order_relaxed);
}

void DrumKit::Reset()
{
    selected = 0;
    struct Def { int model, key; float tune, decay, tone, snap, level, pan, choke; };
    // pads 1-16: the common kit; 17-47: the rest of General MIDI (keys up); 48: a zap, no key.
    // choke groups: 1 hats, 2 high congas, 3 whistles, 4 guiros, 5 cuicas, 6 triangles
    static const Def kit[kPads] = {
        {kKick, 36, .6f, 140, 5, 45, 0, 0, 0},        {kRim, 37, 0, 20, 25, 80, -4, 0, 0},
        {kSnare, 38, -4.5f, 225, 80, 13, -2, 0, 0},   {kClap, 39, -4.6f, 180, 75, 19, -3, 0, 0},
        {kClosedHat, 42, -7.3f, 145, 79, 62, -6, 15, 1}, {kClosedHat, 44, -9, 100, 70, 55, -8, 15, 1},
        {kOpenHat, 46, -.4f, 860, 46, 60, -7, 15, 1}, {kSnare, 40, -3.4f, 220, 84, 17, -3, 0, 0},
        {kTom, 45, -4.3f, 1320, 98, 98, -3, -15, 0},  {kTom, 47, 1.1f, 1380, 75, 91, -3, 0, 0},
        {kTom, 50, 3.7f, 1440, 100, 86, -3, 30, 0},   {kCymbal, 49, 9.2f, 2240, 83, 26, -9, -20, 0},
        {kCymbal, 51, 13.7f, 1270, 97, 64, -11, 20, 0}, {kCowbell, 56, 0, 230, 26, 7, -8, 10, 0},
        {kShaker, 70, -1.2f, 130, 40, 86, -10, -10, 0}, {kClave, 75, 0, 70, 50, 50, -8, 10, 0},
        // the rest of General MIDI
        {kKick, 35, -3, 145, 13, 27, 0, 0, 0},        {kTom, 41, -10, 1300, 95, 95, -3, -40, 0},
        {kTom, 43, -7, 1300, 95, 95, -3, -30, 0},     {kTom, 48, 2.5f, 1400, 90, 90, -3, 15, 0},
        {kCymbal, 52, 6, 1300, 90, 85, -10, -30, 0},  {kBell, 53, 0, 900, 40, 50, -10, 20, 0},
        {kTambourine, 54, 3.2f, 275, 2, 98, -9, 25, 0}, {kCymbal, 55, 14, 700, 90, 50, -11, -25, 0},
        {kCymbal, 57, 7, 2200, 80, 30, -9, 25, 0},    {kVibraslap, 58, 6.2f, 3700, 73, 85, -9, -15, 0},
        {kCymbal, 59, 11, 1600, 90, 55, -11, -20, 0}, {kConga, 60, 16.9f, 140, 0, 100, -5, 20, 0},
        {kConga, 61, 5.2f, 300, 0, 100, -5, 15, 0},   {kConga, 62, 17, 140, 0, 80, -5, -10, 2},
        {kConga, 63, 8.5f, 340, 0, 53, -5, -10, 2},   {kConga, 64, 1.6f, 900, 0, 47, -5, -20, 0},
        {kTimbale, 65, .6f, 930, 79, 100, -7, 25, 0}, {kTimbale, 66, -2.8f, 1085, 70, 98, -7, 20, 0},
        {kBell, 67, 8, 350, 55, 60, -9, 30, 0},       {kBell, 68, 3, 400, 55, 60, -9, 30, 0},
        {kShaker, 69, 11, 155, 0, 0, -11, -25, 0},    {kWhistle, 71, 5.3f, 260, 0, 0, -10, 0, 3},
        {kWhistle, 72, 5.6f, 900, 0, 20, -10, 0, 3},  {kGuiro, 73, 0, 160, 50, 50, -9, 10, 4},
        {kGuiro, 74, 0, 600, 50, 50, -9, 10, 4},      {kWoodBlock, 76, 4, 70, 50, 50, -8, 15, 0},
        {kWoodBlock, 77, -1, 80, 50, 50, -8, 15, 0},  {kCuica, 78, 3, 180, 50, 40, -8, -15, 5},
        {kCuica, 79, 0, 500, 50, 60, -8, -15, 5},     {kBell, 80, 24, 120, 70, 50, -12, 20, 6},
        {kBell, 81, 24, 1800, 70, 50, -12, 20, 6},    {kZap, 0, 0, 260, 50, 50, -6, 0, 0},
    };
    const auto& ps = DrumPadParams::Params();
    for (int p = 0; p < kPads; ++p) {
        for (int i = 0; i < DrumPadParams::kCount; ++i) p_[p][i].store(ps[size_t(i)].def, std::memory_order_relaxed);
        const Def& d = kit[p];
        Set(p, DrumPadParams::kModel, float(d.model));
        Set(p, DrumPadParams::kKey, DrumPadParams::KeyParam(d.key));
        Set(p, DrumPadParams::kTune, d.tune);
        Set(p, DrumPadParams::kDecay, d.decay);
        Set(p, DrumPadParams::kTone, d.tone);
        Set(p, DrumPadParams::kSnap, d.snap);
        Set(p, DrumPadParams::kLevel, d.level);
        Set(p, DrumPadParams::kPan, d.pan);
        Set(p, DrumPadParams::kChoke, d.choke);
    }
}

std::string DrumKit::PadName(int pad) const
{
    if (const char* n = DrumPadParams::GmName(DrumPadParams::KeyOf(Get(pad, DrumPadParams::kKey)))) return n;
    return kModelNames[std::clamp(int(Get(pad, DrumPadParams::kModel)), 0, kDrumModels - 1)];
}

/* ------------------------------------------------------------ the synth */

void DrumSynth::Svf::set(float hz, float q, float rate)
{
    hz = std::clamp(hz, 20.f, rate * .45f);
    g = std::tan(kPi * hz / rate);
    k = 1.f / std::max(q, .05f);
    a1 = 1.f / (1.f + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
}

void DrumSynth::Svf::run(float x, float& lp, float& bp, float& hp)
{
    const float v3 = x - ic2;
    const float v1 = a1 * ic1 + a2 * v3;
    const float v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1;
    ic2 = 2 * v2 - ic2;
    lp = v2;
    bp = v1;
    hp = x - k * v1 - v2;
}

float DrumSynth::noise(Voice& v)
{
    v.seed ^= v.seed << 13;
    v.seed ^= v.seed >> 17;
    v.seed ^= v.seed << 5;
    return float(int32_t(v.seed)) / 2147483648.f;
}

void DrumSynth::start(Voice& v, int pad, float velocity)
{
    const DrumKit& k = *kit_;
    auto get = [&](int i) { return k.Get(pad, i); };
    rand_ = rand_ * 1664525u + 1013904223u;
    const float jitter = (float((rand_ >> 9) & 0xffff) / 65535.f - .5f) * 2; // -1..1
    const float sens = get(DrumPadParams::kVelocity) / 100.f;
    v = Voice{};
    v.on = true;
    v.pad = pad;
    v.model = std::clamp(int(get(DrumPadParams::kModel)), 0, kDrumModels - 1);
    v.age = ++counter_;
    v.vel = std::clamp(velocity, 0.f, 1.f);
    v.tune = std::pow(2.f, (get(DrumPadParams::kTune) + jitter * .03f) / 12.f); // a few cents from hit to hit
    v.decay = get(DrumPadParams::kDecay) / 1000.f;
    // velocity: brighter and snappier when hit harder (by Velocity)
    v.tone = std::clamp(get(DrumPadParams::kTone) / 100.f + (v.vel - .75f) * .4f * sens, 0.f, 1.f);
    v.snap = std::clamp(get(DrumPadParams::kSnap) / 100.f + (v.vel - .75f) * .3f * sens, 0.f, 1.f);
    v.drive = get(DrumPadParams::kDrive) / 100.f;
    const float hp = get(DrumPadParams::kHighPass);
    v.hpOn = hp > 20.5f; // the bottom of the range: off
    if (v.hpOn) v.hpf.set(hp, .707f, rate_);
    const float amp = std::pow(10.f, get(DrumPadParams::kLevel) / 20.f) * (1 - sens + sens * v.vel * v.vel);
    const float pan = get(DrumPadParams::kPan) / 100.f;
    v.gl = amp * std::cos((pan + 1) * kPi / 4) * 1.41421356f;
    v.gr = amp * std::sin((pan + 1) * kPi / 4) * 1.41421356f;
    v.seed = rand_ | 1;
    for (int i = 0; i < 6; ++i) v.phase[i] = double((rand_ >> (i * 4)) & 0xf) / 16.0; // metal: free-running phases
    v.phase[0] = 0; // bodies start at 0: the punch
    const float r = rate_;
    switch (v.model) {
    case kSnare: v.f1.set(2000 + 9000 * v.tone, .7f, r); v.f2.set(350, .7f, r); break; // noise: low pass, then high pass
    case kClap: v.f1.set((900 + 1600 * v.tone) * v.tune, 1.6f, r); break;         // noise: band pass
    case kClosedHat: case kOpenHat:
        v.f1.set((4000 + 6000 * v.tone) * std::min(v.tune, 1.5f), .7f, r);       // metal and noise: a wide band pass
        v.f2.set(1000 + 1000 * v.tone, .4f, r);                                   // and a little of the middle
        break;
    case kCymbal:
        v.f1.set((2500 + 6000 * v.tone) * std::min(v.tune, 1.5f), .5f, r);
        v.f2.set(800 + 1500 * v.tone, .4f, r);
        break;
    case kTom: v.f1.set(1000, .5f, r); break;                                     // the skin: a wide band pass
    case kRim: v.f1.set(1100 * v.tune, 1.2f, r); break;
    case kCowbell: v.f1.set((400 + 1200 * v.tone) * v.tune, 1.5f, r); break;
    case kShaker: v.f1.set(4500 + 5000 * v.tone, .8f, r); break;
    case kConga: v.f1.set(1800 + 2400 * v.tone, 1.5f, r); break;                  // the slap
    case kTimbale: v.f1.set(1500, .7f, r); break;                                 // the shell
    case kBell: v.f1.set(4000, .7f, r); break;                                    // the strike (high pass)
    case kTambourine: v.f1.set(6000 + 3000 * v.tone, .7f, r); break;
    case kWhistle: v.f1.set(2100 * v.tune, 3.f, r); break;                        // the breath
    case kGuiro: v.f1.set((2200 + 3000 * v.tone) * v.tune, 4.f, r); v.f2.set(1500, .7f, r); v.phase[5] = .999; break;
    case kWoodBlock: v.f1.set(3000 * v.tune, 2.f, r); break;
    case kVibraslap: v.f1.set((760 + 1000 * v.tone) * v.tune, 6.f, r); v.f2.set((1730 + 2000 * v.tone) * v.tune, 4.f, r); v.phase[5] = .999; break;
    default: v.f1.set(1500, .6f, r); break;                                        // kick click: a wide band pass
    }
}

void DrumSynth::NoteOn(int key, float velocity)
{
    if (!kit_ || key < 0 || key >= 128) return;
    for (int pad = 0; pad < DrumKit::kPads; ++pad) {
        if (DrumPadParams::KeyOf(kit_->Get(pad, DrumPadParams::kKey)) != key) continue;
        const int choke = int(kit_->Get(pad, DrumPadParams::kChoke));
        // the pad again, or its choke group: what plays fades out (5 ms)
        for (Voice& v : voices_)
            if (v.on && v.fadeStep == 0 && (v.pad == pad || (choke > 0 && int(kit_->Get(v.pad, DrumPadParams::kChoke)) == choke)))
                v.fadeStep = 1.f / (.005f * rate_);
        Voice* slot = nullptr;
        for (Voice& v : voices_)
            if (!v.on) { slot = &v; break; }
        if (!slot) {
            slot = &voices_[0];
            for (Voice& v : voices_)
                if (v.age < slot->age) slot = &v;
        }
        start(*slot, pad, velocity);
    }
}

void DrumSynth::Kill()
{
    for (Voice& v : voices_) v.on = false;
}

int DrumSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.on;
    return n;
}

// one sample of a voice (mono); envelopes are exponentials reaching -60 dB at Decay
float DrumSynth::sample(Voice& v)
{
    const float dt = 1.f / rate_;
    const float t = float(v.t);
    const float tau = std::max(v.decay, .005f) / 6.9f; // e^-6.9 = -60 dB
    auto env = [&](float tc) { return std::exp(-t / std::max(tc, 1e-4f)); };
    float lp, bp, hp, out = 0;
    switch (v.model) {
    case kKick: { // sine with a fast pitch drop (Tone = how far), a click (Snap)
        const float f = 48.f * v.tune * (1 + (1.5f + 6 * v.tone) * env(.012f + .02f * (1 - v.snap)));
        v.phase[0] += f * dt;
        const float body = std::sin(float(kTwoPi) * float(v.phase[0])) * env(tau);
        v.f1.run(noise(v), lp, bp, hp);
        const float click = bp * env(.003f) * v.snap * 2.5f;
        out = body + click;
        break;
    }
    case kSnare: { // two tones (180 / 330 Hz) and high-passed noise; Snap = noise against tone
        const float sweep = 1 + .4f * env(.004f);
        v.phase[0] += 185.f * v.tune * sweep * dt;
        v.phase[1] += 330.f * v.tune * sweep * dt;
        const float body = (std::sin(float(kTwoPi * v.phase[0])) + .55f * std::sin(float(kTwoPi * v.phase[1]))) * env(std::min(tau * .8f, .12f));
        v.f1.run(noise(v), lp, bp, hp);
        float lp2, bp2, hp2;
        v.f2.run(lp, lp2, bp2, hp2);
        out = body * (1.05f - .6f * v.snap) + hp2 * env(tau) * (.35f + 1.1f * v.snap);
        break;
    }
    case kClap: { // band-passed noise in four quick bursts, then the tail (Snap = sharper bursts)
        v.f1.run(noise(v), lp, bp, hp);
        float e = 0;
        const float gap = .009f + .004f * (1 - v.snap);
        for (int b = 0; b < 3; ++b) {
            const float tb = t - gap * float(b);
            if (tb >= 0) e = std::max(e, std::exp(-tb / (.0025f + .003f * (1 - v.snap))));
        }
        const float tt = t - 3 * gap;
        if (tt >= 0) e = std::max(e, std::exp(-tt / tau));
        out = bp * e * 2.2f;
        break;
    }
    case kClosedHat: case kOpenHat: case kCymbal: { // six square oscillators through band pass and high pass; Snap = noise in it
        float m = 0;
        for (int i = 0; i < 6; ++i) {
            v.phase[i] += kMetal[i] * (v.model == kCymbal ? 1.0 : 2.0) * v.tune * dt;
            v.phase[i] -= std::floor(v.phase[i]);
            m += v.phase[i] < .5 ? 1.f : -1.f;
        }
        m = m / 6 * (1 - .8f * v.snap) + noise(v) * (.15f + .85f * v.snap);
        v.f1.run(m, lp, bp, hp);
        float lp2, bp2, hp2;
        v.f2.run(m, lp2, bp2, hp2);
        const float attack = v.model == kCymbal ? std::min(1.f, t / .002f) : 1.f;
        out = (bp + .5f * bp2) * attack * env(tau) * (v.model == kCymbal ? 1.6f : 1.8f);
        break;
    }
    case kTom: { // sine with a small pitch drop (Tone), a stick click (Snap)
        const float f = 110.f * v.tune * (1 + (.25f + .9f * v.tone) * env(.05f));
        v.phase[0] += f * dt;
        v.f1.run(noise(v), lp, bp, hp);
        out = std::sin(float(kTwoPi * v.phase[0])) * env(tau) + bp * env(.006f + .04f * v.snap) * v.snap * 1.6f;
        break;
    }
    case kRim: { // a short high tone and a resonant noise click
        v.phase[0] += 1500.f * v.tune * dt;
        v.phase[1] += 900.f * v.tune * dt;
        v.f1.run(noise(v), lp, bp, hp);
        out = (std::sin(float(kTwoPi * v.phase[0])) * .6f + std::sin(float(kTwoPi * v.phase[1])) * .4f) * env(tau)
              + bp * env(.003f + .012f * v.snap) * (.6f + v.snap);
        break;
    }
    case kCowbell: { // two squares (545 / 1045 Hz) through a band pass: a quick drop, then the ring
        float m = 0;
        for (int i = 0; i < 2; ++i) {
            v.phase[i] += (i ? 1045.0 : 545.0) * v.tune * dt;
            v.phase[i] -= std::floor(v.phase[i]);
            m += v.phase[i] < .5 ? .5f : -.5f;
        }
        v.f1.run(m, lp, bp, hp);
        out = bp * (.6f * env(.012f + .02f * (1 - v.snap)) + .5f * env(tau)) * 1.6f;
        break;
    }
    case kShaker: { // high-passed noise with a soft attack (Snap = shorter attack)
        v.f1.run(noise(v), lp, bp, hp);
        out = hp * std::min(1.f, t / (.002f + .02f * (1 - v.snap))) * env(tau) * 1.4f;
        break;
    }
    case kClave: { // a bright resonant tone
        v.phase[0] += 2500.f * v.tune * dt;
        out = std::sin(float(kTwoPi * v.phase[0])) * env(tau) * (1 + .5f * env(.001f) * v.snap);
        break;
    }
    case kZap: { // a sine falling fast from high (Tone = how high)
        const float f = 70.f * v.tune * (1 + (4 + 30 * v.tone) * env(tau * (.15f + .3f * (1 - v.snap))));
        v.phase[0] += f * dt;
        out = std::sin(float(kTwoPi * v.phase[0])) * env(tau);
        break;
    }
    case kConga: { // a sine with a quick pitch drop (Tone), two skin overtones (1.59, 2.14) and a slap of noise (Snap; muted: a short Decay)
        const float f = 196.f * v.tune * (1 + (.08f + .5f * v.tone) * env(.015f));
        v.phase[0] += f * dt;
        v.phase[1] += f * 1.59f * dt;
        v.phase[2] += f * 2.14f * dt;
        v.f1.run(noise(v), lp, bp, hp);
        const float skin = (.15f + .5f * v.snap) * (std::sin(float(kTwoPi * v.phase[1])) + .7f * std::sin(float(kTwoPi * v.phase[2]))) * env(tau * .4f);
        out = std::sin(float(kTwoPi * v.phase[0])) * env(tau) + skin + bp * env(.003f + .012f * v.snap) * v.snap * 1.4f;
        break;
    }
    case kTimbale: { // a ringing metal shell: three tones (1 : 1.95 : 2.76, Tone = how much ring) and a rim click
        v.phase[0] += 180.f * v.tune * dt;
        v.phase[1] += 180.f * 1.95f * v.tune * dt;
        v.phase[2] += 180.f * 2.76f * v.tune * dt;
        v.f1.run(noise(v), lp, bp, hp);
        out = std::sin(float(kTwoPi * v.phase[0])) * env(tau * .7f) + (.4f + .8f * v.tone) * std::sin(float(kTwoPi * v.phase[1])) * env(tau)
              + .5f * v.tone * std::sin(float(kTwoPi * v.phase[2])) * env(tau * .8f)
              + bp * env(.005f + .04f * v.snap) * v.snap * 1.2f;
        break;
    }
    case kBell: { // four inharmonic partials (1, 2.76, 5.40, 8.93): the higher, the shorter (Tone = how bright); Snap = the strike
        static constexpr float ratio[4] = {1.f, 2.76f, 5.40f, 8.93f};
        const float amp[4] = {1.f, .25f + .6f * v.tone, .15f + .5f * v.tone, .08f + .35f * v.tone};
        for (int i = 0; i < 4; ++i) {
            v.phase[i] += 560.0 * ratio[i] * v.tune * dt;
            out += amp[i] * std::sin(float(kTwoPi * v.phase[i])) * env(tau / (1 + .8f * float(i)));
        }
        v.f1.run(noise(v), lp, bp, hp);
        out = out * .55f + hp * env(.0008f) * v.snap * .8f;
        break;
    }
    case kTambourine: { // jingles: high metal and noise through a high pass, in short shakes (Snap = sharper)
        float m = 0;
        for (int i = 0; i < 6; ++i) {
            v.phase[i] += kMetal[i] * 4.0 * v.tune * dt;
            v.phase[i] -= std::floor(v.phase[i]);
            m += v.phase[i] < .5 ? 1.f : -1.f;
        }
        v.f1.run(m / 6 + noise(v) * .4f, lp, bp, hp);
        float e = .6f * env(tau);
        for (int b = 0; b < 3; ++b) {
            const float tb = t - (b == 0 ? 0.f : b == 1 ? .012f : .026f);
            if (tb >= 0) e = std::max(e, std::exp(-tb / (.004f + .01f * (1 - v.snap))));
        }
        out = hp * e * 2.f;
        break;
    }
    case kWhistle: { // a held tone with a trill (Snap) and breath (Tone), as long as Decay
        const float trill = std::sin(float(kTwoPi) * (8 + 10 * v.snap) * t) * .035f * v.snap;
        v.phase[0] += 2100.f * v.tune * (1 + trill) * dt;
        v.f1.run(noise(v), lp, bp, hp);
        const float amp = std::min(1.f, t / .012f) * (t < .85f * v.decay ? 1.f : std::exp(-(t - .85f * v.decay) / .02f));
        out = (std::sin(float(kTwoPi * v.phase[0])) * .8f + bp * (.1f + .6f * v.tone)) * amp;
        break;
    }
    case kGuiro: { // a scrape: clicks (Snap = faster) through a resonant band pass, rising and falling over Decay
        v.phase[5] += (40 + 70 * v.snap) * dt;
        float x = noise(v) * .25f;
        if (v.phase[5] >= 1) { v.phase[5] -= std::floor(v.phase[5]); x += 4; }
        v.f1.run(x, lp, bp, hp);
        float lp2, bp2, hp2;
        v.f2.run(bp, lp2, bp2, hp2);
        out = hp2 * (t < v.decay ? std::sqrt(std::sin(kPi * t / v.decay)) : 0.f) * 1.5f;
        break;
    }
    case kWoodBlock: { // two resonant modes (1 : 2.7, Tone = the upper one) and a click
        v.phase[0] += 800.f * v.tune * dt;
        v.phase[1] += 800.f * 2.7f * v.tune * dt;
        v.f1.run(noise(v), lp, bp, hp);
        out = (std::sin(float(kTwoPi * v.phase[0])) + (.2f + .5f * v.tone) * std::sin(float(kTwoPi * v.phase[1])) * env(tau * .5f)) * env(tau)
              + bp * env(.001f) * v.snap;
        break;
    }
    case kCuica: { // a friction drum: the pitch rises and falls (Snap = how far), a nasal second harmonic (Tone)
        const float x = std::min(1.f, t / std::max(v.decay, .01f));
        v.phase[0] += 420.f * v.tune * (1 + (.3f + 1.2f * v.snap) * std::sin(kPi * x)) * dt;
        const float s = std::sin(float(kTwoPi * v.phase[0])) + (.2f + .6f * v.tone) * std::sin(float(2 * kTwoPi * v.phase[0]));
        out = s * std::min(1.f, t / .015f) * env(tau * 1.8f) * .8f;
        break;
    }
    case kVibraslap: { // a rattle: clicks slowing down through two metallic band passes
        v.phase[5] += (25 + 30 * std::exp(-t / (v.decay * .35f))) * dt;
        float x = noise(v) * .05f;
        if (v.phase[5] >= 1) { v.phase[5] -= std::floor(v.phase[5]); x += 3; }
        v.f1.run(x, lp, bp, hp);
        float lp2, bp2, hp2;
        v.f2.run(x, lp2, bp2, hp2);
        out = (bp + .6f * bp2) * env(tau);
        break;
    }
    }
    v.t += dt;
    if (t > v.decay * 1.05f + .06f) v.on = false; // past -60 dB
    float y = drive(out * kModelGain[v.model], v.drive);
    if (v.hpOn) { // High pass, last
        float l2, b2, h2;
        v.hpf.run(y, l2, b2, h2);
        y = h2;
    }
    return y;
}

void DrumSynth::Render(float* out, int frames)
{
    if (!kit_) return;
    for (Voice& v : voices_) {
        if (!v.on) continue;
        for (int i = 0; i < frames && v.on; ++i) {
            float s = sample(v);
            if (v.fadeStep > 0) {
                v.fade -= v.fadeStep;
                if (v.fade <= 0) { v.on = false; break; }
                s *= v.fade;
            }
            out[2 * i] += s * v.gl;
            out[2 * i + 1] += s * v.gr;
        }
    }
}

} // namespace daw
