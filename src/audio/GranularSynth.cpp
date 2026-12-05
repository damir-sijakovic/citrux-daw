#include "audio/GranularSynth.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace daw {

namespace {
constexpr int kFirstRootKey = 24, kRootKeys = 73; // the Root's choices: C1 .. C7

std::vector<const char*> rootNames()
{
    static std::vector<std::string> s;
    static const char* const n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (s.empty())
        for (int k = 0; k < kRootKeys; ++k) s.push_back(std::string(n[(kFirstRootKey + k) % 12]) + std::to_string((kFirstRootKey + k) / 12 - 1));
    std::vector<const char*> out;
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}
} // namespace

const std::vector<ParamInfo>& GranularParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Position", K::Linear, 0, 100, 30, "%"},
        {"Scan", K::Linear, -100, 100, 0, "%/s"},
        {"Spray", K::Log, 1, 2000, 20, "ms"},
        {"Grain size", K::Log, 5, 1000, 80, "ms"},
        {"Density", K::Log, 1, 200, 30, "/s"},
        {"Pitch spread", K::Linear, 0, 1200, 0, "ct"},
        {"Pan spread", K::Linear, 0, 100, 30, "%"},
        {"Reverse", K::Linear, 0, 100, 0, "%"},
        {"Attack", K::Log, 1, 5000, 20, "ms"},
        {"Release", K::Log, 10, 10000, 500, "ms"},
        {"Root", K::Choice, 0, float(kRootKeys - 1), float(60 - kFirstRootKey), "", rootNames()},
        {"Volume", K::Linear, 0, 150, 100, "%"},
    };
    return ps;
}

void GranularParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

void GranularParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

int GranularParams::RootKey() const { return kFirstRootKey + int(Get(kRoot)); }

std::shared_ptr<const SampleData> GranularSynth::SetSample(std::shared_ptr<const SampleData> s)
{
    Kill(); // (grains read the old sample)
    std::swap(sample_, s);
    return s;
}

void GranularSynth::NoteOn(int key, float velocity)
{
    if (!params_) return;
    Voice* v = nullptr;
    for (Voice& x : voices_) if (!x.on) { v = &x; break; }
    if (!v) { // all busy: the oldest
        v = &voices_[0];
        for (Voice& x : voices_) if (x.order < v->order) v = &x;
    }
    for (Grain& g : v->grains) g.on = false;
    v->on = v->held = true;
    v->key = key;
    v->vel = velocity;
    v->env = 0;
    v->scan = 0;
    v->untilNext = 0; // the first grain at once
    v->order = ++counter_;
}

void GranularSynth::NoteOff(int key)
{
    for (Voice& v : voices_)
        if (v.on && v.held && v.key == key) v.held = false;
}

void GranularSynth::ReleaseAll()
{
    for (Voice& v : voices_) v.held = false;
}

void GranularSynth::Kill()
{
    for (Voice& v : voices_) {
        v.on = false;
        for (Grain& g : v.grains) g.on = false;
    }
    shownPos_ = -1;
}

int GranularSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.on;
    return n;
}

// a new grain for the voice: where (Position + Scan + Spray), how fast (pitch), how long, where (pan)
void GranularSynth::spawn(Voice& v, int rate)
{
    const SampleData& s = *sample_;
    Grain* g = nullptr;
    for (Grain& x : v.grains) if (!x.on) { g = &x; break; }
    if (!g) return; // (too dense: skipped)
    const auto P = [&](int i) { return params_->Get(i); };
    const double frames = double(s.frames);
    const double len = std::max(16.0, double(P(GranularParams::kSize)) / 1000.0 * rate); // output samples
    double center = (double(P(GranularParams::kPosition)) / 100.0 + v.scan) * frames;
    center += (rnd() * 2 - 1) * double(P(GranularParams::kSpray)) / 1000.0 * s.rate; // scattered
    const double semis = double(v.key - params_->RootKey()) + bend_ + (rnd() * 2 - 1) * double(P(GranularParams::kPitchSpread)) / 100.0;
    double step = double(s.rate) / rate * std::exp2(semis / 12.0);
    const bool back = rnd() * 100 < P(GranularParams::kReverse);
    // wrap the start into the sample (a grain that runs off the end reads silence)
    double start = std::fmod(center, frames);
    if (start < 0) start += frames;
    if (back) step = -step;
    g->on = true;
    g->pos = start;
    g->step = step;
    g->len = int(len);
    g->age = 0;
    const float pan = (rnd() * 2 - 1) * P(GranularParams::kPanSpread) / 100.f; // -1 .. 1
    g->gl = std::min(1.f, 1.f - pan);
    g->gr = std::min(1.f, 1.f + pan);
}

void GranularSynth::Render(float* out, int frames, int rate)
{
    if (!params_ || !sample_ || sample_->frames < 2) return;
    const SampleData& s = *sample_;
    const auto P = [&](int i) { return params_->Get(i); };
    const double density = std::max(1.f, P(GranularParams::kDensity));
    const double sizeSec = P(GranularParams::kSize) / 1000.0;
    // overlapping grains add up: about density x size at once; their sum kept near one grain's level
    const float norm = float(1.0 / std::sqrt(std::max(1.0, density * sizeSec)));
    const float vol = P(GranularParams::kVolume) / 100.f * norm;
    const float aStep = 1.f / std::max(1.f, P(GranularParams::kAttack) / 1000.f * float(rate));
    const float rStep = 1.f / std::max(1.f, P(GranularParams::kRelease) / 1000.f * float(rate));
    const double scanPerSample = double(P(GranularParams::kScan)) / 100.0 / rate; // of the sample, a second
    const double interval = rate / density;
    const int chs = s.channels;
    float shown = -1;
    for (Voice& v : voices_) {
        if (!v.on) continue;
        for (int i = 0; i < frames; ++i) {
            if ((v.untilNext -= 1) <= 0) { // the next grain (a little jitter: no buzz at the density)
                spawn(v, rate);
                v.untilNext += interval * (.75 + .5 * rnd());
            }
            v.scan += scanPerSample;
            v.env = v.held ? std::min(1.f, v.env + aStep) : std::max(0.f, v.env - rStep);
            float l = 0, r = 0;
            for (Grain& g : v.grains) {
                if (!g.on) continue;
                const float w = .5f - .5f * std::cos(6.2831853f * float(g.age) / float(g.len)); // Hann
                const long i0 = long(std::floor(g.pos));
                if (i0 >= 0 && size_t(i0) + 1 < s.frames) {
                    const float fr = float(g.pos - double(i0));
                    const size_t a = size_t(i0) * size_t(chs), b = a + size_t(chs);
                    const float xl = s.data[a] + (s.data[b] - s.data[a]) * fr;
                    const float xr = chs > 1 ? s.data[a + 1] + (s.data[b + 1] - s.data[a + 1]) * fr : xl;
                    l += xl * w * g.gl;
                    r += xr * w * g.gr;
                }
                g.pos += g.step;
                if (++g.age >= g.len) g.on = false;
            }
            const float k = v.env * v.vel * vol;
            out[2 * i] += l * k;
            out[2 * i + 1] += r * k;
            if (!v.held && v.env <= 0) { v.on = false; break; }
        }
        if (v.on) {
            double p = double(P(GranularParams::kPosition)) / 100.0 + v.scan;
            p -= std::floor(p);
            shown = float(p);
        }
    }
    shownPos_.store(shown, std::memory_order_relaxed);
}

} // namespace daw
