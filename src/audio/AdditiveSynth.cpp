#include "audio/AdditiveSynth.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace daw {

namespace {

constexpr int kTable = 4096;
constexpr float kPi = 3.14159265358979f;

const float* sineTable()
{
    static float t[kTable + 1];
    static bool made = false;
    if (!made) {
        for (int i = 0; i <= kTable; ++i) t[i] = std::sin(2 * kPi * float(i) / kTable);
        made = true;
    }
    return t;
}

inline float sine(const float* t, double phase) // phase 0..1
{
    const double x = phase * kTable;
    const int i = int(x);
    const float fr = float(x - i);
    return t[i] + (t[i + 1] - t[i]) * fr;
}

std::vector<std::string> partialNames(const char* prefix)
{
    std::vector<std::string> v;
    for (int i = 1; i <= AdditiveParams::kPartials; ++i) v.push_back(prefix + std::to_string(i));
    return v;
}

} // namespace

const std::vector<ParamInfo>& AdditiveParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<std::string> names = partialNames("Partial "), namesB = partialNames("B partial ");
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v;
        for (int i = 0; i < kPartials; ++i) v.push_back({names[size_t(i)].c_str(), K::Linear, 0, 100, 100.f / float(i + 1), "%"}); // a saw
        v.push_back({"Stretch", K::Linear, -100, 100, 0, "%"});
        v.push_back({"Brightness", K::Linear, -100, 100, 0, "%"});
        v.push_back({"Odd / even", K::Linear, -100, 100, 0, "%"});
        v.push_back({"Damping", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Attack", K::Log, 1, 5000, 5, "ms"});
        v.push_back({"Decay", K::Log, 5, 10000, 600, "ms"});
        v.push_back({"Sustain", K::Linear, 0, 100, 70, "%"});
        v.push_back({"Release", K::Log, 5, 10000, 300, "ms"});
        v.push_back({"Velocity", K::Linear, 0, 100, 60, "%"});
        v.push_back({"Volume", K::Linear, -24, 6, -6, "dB"});
        v.push_back({"Morph", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Morph env", K::Linear, -100, 100, 0, "%"});
        v.push_back({"Morph time", K::Log, 5, 20000, 1500, "ms"});
        for (int i = 0; i < kPartials; ++i) v.push_back({namesB[size_t(i)].c_str(), K::Linear, 0, 100, i % 2 ? 0.f : 100.f / float(i + 1), "%"}); // a square
        return v;
    }();
    return ps;
}

void AdditiveParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    p_[i].store(std::clamp(v, p.min, p.max), std::memory_order_relaxed);
}

void AdditiveParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void AdditiveParams::SetShape(const char* name, bool b)
{
    const int first = b ? kB1 : kH1;
    const std::string s = name;
    for (int i = 0; i < kPartials; ++i) {
        const int n = i + 1;
        float v = 0;
        if (s == "sine") v = n == 1 ? 100.f : 0.f;
        else if (s == "saw") v = 100.f / float(n);
        else if (s == "square") v = n % 2 ? 100.f / float(n) : 0.f;
        else if (s == "triangle") v = n % 2 ? 100.f / float(n * n) : 0.f;
        else if (s == "organ") v = (n == 1 || n == 2 || n == 3 || n == 4 || n == 6 || n == 8) ? 80.f : 0.f; // drawbar-like octaves and fifths
        else if (s == "clear") v = 0;
        else if (s == "bell") v = (n == 1 ? 100.f : n == 2 ? 60.f : n == 3 ? 45.f : n == 5 ? 35.f : n == 7 ? 25.f : n == 10 ? 15.f : 0.f);
        else return;
        Set(first + i, v);
    }
}

void AdditiveSynth::NoteOn(int key, float velocity)
{
    if (!params_) return;
    Voice* v = nullptr;
    for (Voice& x : voices_)
        if (x.stage && x.key == key) { v = &x; break; } // the same key again: that voice
    if (!v)
        for (Voice& x : voices_)
            if (!x.stage) { v = &x; break; }
    if (!v) { // steal: the oldest releasing, else the oldest
        for (Voice& x : voices_)
            if (x.stage == 3 && (!v || x.age < v->age)) v = &x;
        if (!v) v = &*std::min_element(std::begin(voices_), std::end(voices_), [](const Voice& a, const Voice& b) { return a.age < b.age; });
    }
    if (!v->stage) { // a fresh voice: partials from phase 0 (a retriggered one keeps running: no click)
        std::memset(v->phase, 0, sizeof v->phase);
        v->env = 0;
    }
    for (float& d : v->damp) d = 1;
    v->morphT = 0;
    v->key = key;
    v->vel = std::clamp(velocity, 0.f, 1.f);
    v->held = true;
    v->stage = 1;
    v->age = ++counter_;
}

void AdditiveSynth::NoteOff(int key)
{
    for (Voice& v : voices_)
        if (v.stage && v.held && v.key == key) { v.held = false; v.stage = 3; }
}

void AdditiveSynth::ReleaseAll()
{
    for (Voice& v : voices_)
        if (v.stage) { v.held = false; v.stage = 3; }
}

void AdditiveSynth::Kill()
{
    for (Voice& v : voices_) v.stage = 0;
}

int AdditiveSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.stage != 0;
    return n;
}

void AdditiveSynth::Render(float* out, int frames, int rate)
{
    if (!params_) return;
    const AdditiveParams& p = *params_;
    const float* tab = sineTable();
    const float sr = float(rate);
    constexpr int N = AdditiveParams::kPartials;
    // the partials' levels (Brightness, Odd / even), their frequency ratios (Stretch), their damping
    const float stretch = p.Get(AdditiveParams::kStretch) / 100.f;
    const float bright = p.Get(AdditiveParams::kBright) / 100.f;
    const float oddEven = p.Get(AdditiveParams::kOddEven) / 100.f;
    const float damping = p.Get(AdditiveParams::kDamping) / 100.f;
    float levelA[N], levelB[N], ratio[N], dampK[N];
    for (int i = 0; i < N; ++i) {
        const float n = float(i + 1);
        float t = std::pow(n, bright);                                              // tilt
        if (i > 0) t *= (i + 1) % 2 == 0 ? 1.f - std::max(0.f, -oddEven) : 1.f - std::max(0.f, oddEven); // -: odd only, +: even (and the first)
        levelA[i] = p.Get(AdditiveParams::kH1 + i) / 100.f * t;
        levelB[i] = p.Get(AdditiveParams::kB1 + i) / 100.f * t;
        ratio[i] = std::pow(n, 1.f + .12f * stretch);                               // n x (a little more / less, higher up)
        dampK[i] = std::exp(-damping * 1.2f * float(i) / sr);                       // per sample: at 100 % partial 16 fades in ~1/18 s, partial 2 in ~1 s
    }
    const float vol = std::pow(10.f, p.Get(AdditiveParams::kVolume) / 20.f);
    const float morph = p.Get(AdditiveParams::kMorph) / 100.f;
    const float morphEnv = p.Get(AdditiveParams::kMorphEnv) / 100.f;
    const float morphStep = float(frames) / std::max(1.f, p.Get(AdditiveParams::kMorphTime) / 1000.f * sr); // the envelope's move this block
    // the levels at Morph position m (A..B, partial by partial), with the Nyquist fade; overall: one
    // partial at 100 % (or a fuller sound's sum) about the same loudness
    const auto levels = [&](float m, const float* fade, float* g) {
        float power = 0;
        for (int i = 0; i < N; ++i) {
            const float a = levelA[i] + (levelB[i] - levelA[i]) * m;
            power += a * a;
            g[i] = a * fade[i];
        }
        const float norm = .6f / std::max(.6f, std::sqrt(power)) * vol;
        for (int i = 0; i < N; ++i) g[i] *= norm;
    };
    const float att = 1.f / std::max(1.f, p.Get(AdditiveParams::kAttack) / 1000.f * sr);
    const float dec = 1.f - std::exp(-1.f / std::max(1.f, p.Get(AdditiveParams::kDecay) / 1000.f * sr / 4.f));
    const float sus = p.Get(AdditiveParams::kSustain) / 100.f;
    const float rel = 1.f - std::exp(-1.f / std::max(1.f, p.Get(AdditiveParams::kRelease) / 1000.f * sr / 4.f));
    const float velS = p.Get(AdditiveParams::kVelocity) / 100.f;
    for (Voice& v : voices_) {
        if (!v.stage) continue;
        const float hz = 440.f * std::exp2((float(v.key) - 69 + bend_) / 12.f);
        double inc[N];
        float fade[N], gain[N], gainEnd[N], dGain[N];
        for (int i = 0; i < N; ++i) {
            const float f = hz * ratio[i];
            inc[i] = double(f) / sr;
            fade[i] = std::clamp((.45f * sr - f) / (.05f * sr), 0.f, 1.f); // near / above Nyquist: faded out (no aliasing)
        }
        // Morph: where this voice is at the block's start and end (glided in between: no steps)
        const float t1 = std::min(1.f, v.morphT + morphStep);
        levels(std::clamp(morph + morphEnv * v.morphT, 0.f, 1.f), fade, gain);
        levels(std::clamp(morph + morphEnv * t1, 0.f, 1.f), fade, gainEnd);
        v.morphT = t1;
        for (int i = 0; i < N; ++i) dGain[i] = (gainEnd[i] - gain[i]) / float(std::max(1, frames));
        const float g0 = 1 - velS + velS * v.vel;
        for (int s = 0; s < frames; ++s) {
            switch (v.stage) {
            case 1: v.env += att; if (v.env >= 1) { v.env = 1; v.stage = 2; } break;
            case 2: v.env += (sus - v.env) * dec; break;
            case 3: v.env -= v.env * rel; if (v.env < 1e-4f) v.stage = 0; break;
            }
            float x = 0;
            for (int i = 0; i < N; ++i) {
                if (fade[i] <= 0) continue;
                x += sine(tab, v.phase[i]) * gain[i] * v.damp[i];
                gain[i] += dGain[i];
                v.phase[i] += inc[i];
                v.phase[i] -= std::floor(v.phase[i]);
                v.damp[i] *= dampK[i];
            }
            x *= v.env * g0;
            out[2 * s] += x;
            out[2 * s + 1] += x;
            if (!v.stage) break;
        }
    }
}

} // namespace daw
