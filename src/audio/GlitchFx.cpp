#include "audio/GlitchFx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {
constexpr int kRing = 1 << 18, kMask = kRing - 1; // ~5.4 s at 48 kHz (stereo frames)
constexpr float kPi = 3.14159265f;
const char* const kLaneNames[GlitchFx::kLanes] = {"Repeat", "Reverse", "Tape stop", "Gate", "Crush", "Pitch", "Filter"};
const double kStepBeats[3] = {.5, .25, .125};               // 1/8, 1/16, 1/32
const double kRepeatBeats[5] = {.25, .125, 1.0 / 12, .0625, .03125}; // 1/16, 1/32, 1/16T... 1/64
const double kGateBeats[3] = {.125, .0625, .03125};          // 1/32, 1/64, 1/128 (on + off)

std::vector<const char*> chanceNames()
{
    static std::vector<std::string> s;
    if (s.empty())
        for (int i = 0; i < GlitchFx::kLanes; ++i) s.push_back(std::string(kLaneNames[i]) + " chance");
    std::vector<const char*> out;
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}

// steps as text, for the presets: one string per lane, 'x' = on (16 characters, '.' = off)
float mask(const char* s)
{
    int m = 0;
    for (int i = 0; s[i] && i < 16; ++i)
        if (s[i] == 'x') m |= 1 << i;
    return float(m);
}
std::vector<std::pair<int, float>> grid(std::initializer_list<const char*> lanes, std::vector<std::pair<int, float>> extra = {})
{
    std::vector<std::pair<int, float>> v;
    int l = 0;
    for (const char* s : lanes) v.push_back({GlitchFx::kFirstMask + l++, mask(s)});
    for (auto& e : extra) v.push_back(e);
    return v;
}
} // namespace

const char* GlitchFx::LaneName(int lane) { return lane >= 0 && lane < kLanes ? kLaneNames[lane] : ""; }

GlitchFx::GlitchFx() { ResetParams(); }

const std::vector<ParamInfo>& GlitchFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v = {
            {"Step", K::Choice, 0, 2, 1, "", {"1/8", "1/16", "1/32"}},
            {"Steps", K::Choice, 0, 1, 1, "", {"8", "16"}},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Repeat size", K::Choice, 0, 4, 1, "", {"1/16", "1/32", "1/16 T", "1/64", "1/128"}},
            {"Gate rate", K::Choice, 0, 2, 1, "", {"1/32", "1/64", "1/128"}},
            {"Crush bits", K::Linear, 2, 12, 5, "bits"},
            {"Crush rate", K::Linear, 1, 32, 6, "x"},
            {"Pitch", K::Linear, -24, 24, 12, "st"},
            {"Filter cutoff", K::Log, 100, 8000, 700, "Hz"},
        };
        const auto cn = chanceNames();
        for (int i = 0; i < kLanes; ++i) v.push_back({cn[size_t(i)], K::Linear, 0, 100, 100, "%"});
        for (int i = 0; i < kLanes; ++i) {
            ParamInfo p{kLaneNames[i], K::Linear, 0, 65535, 0, ""};
            p.inView = true; // the grid
            v.push_back(p);
        }
        return v;
    }();
    return ps;
}

const std::vector<FxPreset>& GlitchFx::Presets() const
{
    //                       steps: 1234567890123456
    static const std::vector<FxPreset> pr = {
        {"Init (empty)", grid({"", "", "", "", "", "", ""})},
        {"Stutter fills", grid({"............xxxx", "", "", "", "", "..............xx", ""})},
        {"Bar-end tape stop", grid({"", "", "............xxxx", "", "", "", ""})},
        {"Glitch hop", grid({"......xx......x.", "...x.......x....", "", "x...x...x...x...", "", "..............x.", ""},
                            {{kFirstChance + kGate, 60}})},
        {"IDM chaos", grid({"x..x..x.x..x.x..", ".x...x...x...x..", ".......x.......x", "..x...x...x...x.", "x.x.x.x.x.x.x.x.", "...x...x.x.x...x", ".x.x.x.x.x.x.x.x"},
                           {{kFirstChance + kRepeat, 40}, {kFirstChance + kReverse, 30}, {kFirstChance + kTape, 25}, {kFirstChance + kGate, 35},
                            {kFirstChance + kCrush, 30}, {kFirstChance + kPitch, 30}, {kFirstChance + kFilter, 35}, {kRepeatSize, 3}})},
        {"Trance gate", grid({"", "", "", "xxxxxxxxxxxxxxxx", "", "", ""}, {{kGateRate, 0}})},
        {"Lo-fi breaks", grid({"", "", "", "", "xxxxxxxxxxxxxxxx", "", "....x.......x..."}, {{kCrushBits, 6}, {kCrushRate, 8}, {kFirstChance + kFilter, 50}})},
        {"Reverse snare", grid({"", "...x.......x....", "", "", "", "", ""})},
        {"Pitch-up rolls", grid({"........xxxxxxxx", "", "", "", "", "............xxxx", ""}, {{kRepeatSize, 3}, {kPitchSt, 12}})},
        {"Random sprinkle", grid({"xxxxxxxxxxxxxxxx", "xxxxxxxxxxxxxxxx", "xxxxxxxxxxxxxxxx", "", "", "", ""},
                                 {{kFirstChance + kRepeat, 12}, {kFirstChance + kReverse, 8}, {kFirstChance + kTape, 5}})},
    };
    return pr;
}

std::string GlitchFx::Status() const
{
    const int s = playing.load(), f = fired.load();
    if (s < 0) return "waiting";
    std::string out = "step " + std::to_string(s + 1);
    for (int l = 0; l < kLanes; ++l)
        if (f & (1 << l)) out += std::string("  ") + kLaneNames[l];
    return out;
}

void GlitchFx::SetCell(int lane, int step, bool on)
{
    int m = int(Get(kFirstMask + lane));
    m = on ? m | (1 << step) : m & ~(1 << step);
    Set(kFirstMask + lane, float(m));
}

void GlitchFx::Clear()
{
    for (int l = 0; l < kLanes; ++l) Set(kFirstMask + l, 0);
}

void GlitchFx::Randomize()
{
    auto rnd = [&] { seed_ = seed_ * 1664525u + 1013904223u; return float(seed_ >> 8) / 16777216.f; };
    static const float kDensity[kLanes] = {.18f, .1f, .06f, .2f, .15f, .1f, .15f};
    for (int l = 0; l < kLanes; ++l) {
        int m = 0;
        for (int s = 0; s < 16; ++s)
            if (rnd() < kDensity[l]) m |= 1 << s;
        Set(kFirstMask + l, float(m));
    }
}

void GlitchFx::Prepare(int rate)
{
    rate_ = rate;
    buf_.assign(size_t(kRing) * 2, 0.f);
    t_ = 0;
    ownBeat_ = 0;
    step_ = -1;
    active_ = 0;
    wet_ = 0;
    playing = -1;
    fired = 0;
}

float GlitchFx::readAt(double pos, int c) const
{
    const int64_t i0 = int64_t(std::floor(pos));
    const float fr = float(pos - double(i0));
    const float a = buf_[size_t((i0 & kMask) * 2 + c)], b = buf_[size_t(((i0 + 1) & kMask) * 2 + c)];
    return a + (b - a) * fr;
}

void GlitchFx::startStep(int step, double stepLen)
{
    step_ = step;
    stepStart_ = t_;
    auto rnd = [&] { seed_ = seed_ * 1664525u + 1013904223u; return float(seed_ >> 8) / 16777216.f * 100.f; };
    int a = 0;
    for (int l = 0; l < kLanes; ++l) {
        if (!Cell(l, step)) continue;
        if (l == kTape && (active_ & (1 << kTape)) && step > 0) { a |= 1 << l; continue; } // a stop goes on over its run
        if (rnd() < Get(kFirstChance + l)) a |= 1 << l;
    }
    if ((a & (1 << kFilter)) && !(active_ & (1 << kFilter))) ic1_[0] = ic1_[1] = ic2_[0] = ic2_[1] = 0;
    if ((a & (1 << kTape)) && !((active_ & (1 << kTape)) && step > 0)) { // a new stop: as long as the marked steps in a row
        int run = 0;
        for (int s = step; s < Steps() && Cell(kTape, s); ++s) ++run;
        tapePos_ = double(t_);
        tapeSpeed_ = 1;
        tapeStart_ = t_;
        tapeLen_ = std::max(1, run) * stepLen;
    }
    active_ = a;
    playing = step;
    fired = a;
}

void GlitchFx::Process(float* lr, int frames, const FxContext& ctx)
{
    if (buf_.empty()) return;
    const double bpm = std::max(ctx.bpm, 1.0);
    const double beatPerSample = bpm / 60.0 / rate_;
    const double spb = rate_ * 60.0 / bpm; // samples per beat
    const int steps = Steps();
    const double stepBeats = kStepBeats[std::clamp(int(Get(kStepLen)), 0, 2)];
    const double stepLen = stepBeats * spb;
    const double repLen = std::max(32.0, kRepeatBeats[std::clamp(int(Get(kRepeatSize)), 0, 4)] * spb);
    const double gateLen = kGateBeats[std::clamp(int(Get(kGateRate)), 0, 2)] * spb;
    const float mix = Get(kMix) / 100.f;
    const double pitchRatio = std::exp2(double(Get(kPitchSt)) / 12.0);
    const float levels = std::exp2(Get(kCrushBits) - 1);
    const int hold = std::max(1, int(Get(kCrushRate)));
    const float g = std::tan(kPi * std::min(Get(kCutoff), rate_ * .45f) / float(rate_)), k = .5f; // resonant
    const float a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
    const float fadeStep = 1.f / (.003f * float(rate_)); // 3 ms
    const float edge = .0015f * float(rate_);           // a slice's fade in / out
    for (int i = 0; i < frames; ++i) {
        const float dry[2] = {lr[2 * i], lr[2 * i + 1]};
        buf_[size_t((t_ & kMask) * 2)] = dry[0];
        buf_[size_t((t_ & kMask) * 2 + 1)] = dry[1];
        // the step now: the song position while it plays, else its own clock
        const double beat = ctx.playing ? ctx.beat + i * beatPerSample : ownBeat_;
        if (!ctx.playing) ownBeat_ += beatPerSample;
        const int step = int(std::fmod(std::floor(beat / stepBeats), double(steps)));
        if (step != step_) startStep(std::clamp(step, 0, steps - 1), stepLen);
        const double k = double(t_ - stepStart_); // samples into the step

        float x[2] = {dry[0], dry[1]};
        const bool rep = active_ & (1 << kRepeat), rev = active_ & (1 << kReverse), tape = active_ & (1 << kTape), pit = active_ & (1 << kPitch);
        bool read = false;
        double pos = 0;
        float win = 1;
        if (tape) { // slowing down to a stop over the step
            tapeSpeed_ = std::max(0.0, 1.0 - double(t_ - tapeStart_) / tapeLen_);
            tapePos_ += tapeSpeed_ * tapeSpeed_ * 1.0; // a curve: it slows faster at first
            pos = std::min(tapePos_, double(t_));
            win = float(std::min(1.0, tapeSpeed_ * 8)); // fades out at the very end
            read = true;
        } else if (rev) { // the step before, backwards
            pos = double(stepStart_) - 1 - k;
            win = float(std::min({1.0, k / edge, (stepLen - k) / edge}));
            read = true;
        } else if (rep || pit) { // slices: the step's first (Pitch: the one before it), looped
            const double len = rep ? repLen : std::max(64.0, .0625 * spb);
            const double ratio = pit ? pitchRatio : 1.0;
            const double base = ratio > 1.0001 ? double(stepStart_) - len : double(stepStart_);
            const double inCycle = std::fmod(k * ratio, len);
            const double cycleK = std::fmod(k, len / ratio);
            pos = base + inCycle;
            win = float(std::min({1.0, cycleK / edge, (len / ratio - cycleK) / edge}));
            read = true;
        }
        if (read) for (int c = 0; c < 2; ++c) x[c] = readAt(pos, c) * win;
        if (active_ & (1 << kCrush)) {
            if (holdN_ <= 0) {
                for (int c = 0; c < 2; ++c) held_[c] = std::round(std::clamp(x[c], -1.f, 1.f) * levels) / levels;
                holdN_ = hold;
            }
            --holdN_;
            x[0] = held_[0];
            x[1] = held_[1];
        }
        if (active_ & (1 << kFilter))
            for (int c = 0; c < 2; ++c) {
                const float v3 = x[c] - ic2_[c];
                const float v1 = a1 * ic1_[c] + a2 * v3;
                const float v2 = ic2_[c] + a2 * ic1_[c] + a3 * v3;
                ic1_[c] = 2 * v1 - ic1_[c];
                ic2_[c] = 2 * v2 - ic2_[c];
                x[c] = v2;
            }
        // gate: on for the first half of each gate period (soft edges)
        const float gateTarget = (active_ & (1 << kGate)) ? (std::fmod(k, gateLen) < gateLen * .5 ? 1.f : 0.f) : 1.f;
        gateEnv_ += (gateTarget - gateEnv_) * std::min(1.f, fadeStep * 2);
        x[0] *= gateEnv_;
        x[1] *= gateEnv_;
        // the glitched part fades in / out at the switches
        const float target = active_ ? 1.f : 0.f;
        wet_ += std::clamp(target - wet_, -fadeStep, fadeStep);
        const float w = wet_ * mix;
        lr[2 * i] = dry[0] * (1 - w) + x[0] * w;
        lr[2 * i + 1] = dry[1] * (1 - w) + x[1] * w;
        ++t_;
    }
}

std::unique_ptr<Effect> MakeGlitchFx() { return std::make_unique<GlitchFx>(); }

} // namespace daw
