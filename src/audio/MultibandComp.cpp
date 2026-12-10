#include "audio/MultibandComp.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {
constexpr float kPi = 3.14159265358979f;
const char* const kBandNames[4] = {"Low", "Low-mid", "High-mid", "High"};

// a preset: global values, then per band (threshold, ratio, attack, release, gain)
struct B { float th, ra, at, re, ga; };
FxPreset preset(const char* name, float knee, float f1, float f2, float f3, B b0, B b1, B b2, B b3, float out = 0, float mix = 100)
{
    FxPreset p{name, {{MultibandComp::kKnee, knee}, {MultibandComp::kXover1, f1}, {MultibandComp::kXover2, f2}, {MultibandComp::kXover3, f3},
                      {MultibandComp::kOutput, out}, {MultibandComp::kMix, mix}}};
    const B bs[4] = {b0, b1, b2, b3};
    for (int b = 0; b < 4; ++b) {
        p.values.push_back({MultibandComp::P(b, MultibandComp::kThresh), bs[b].th});
        p.values.push_back({MultibandComp::P(b, MultibandComp::kRatio), bs[b].ra});
        p.values.push_back({MultibandComp::P(b, MultibandComp::kAttack), bs[b].at});
        p.values.push_back({MultibandComp::P(b, MultibandComp::kRelease), bs[b].re});
        p.values.push_back({MultibandComp::P(b, MultibandComp::kGain), bs[b].ga});
    }
    return p;
}
} // namespace

const char* MultibandComp::BandName(int b) { return kBandNames[std::clamp(b, 0, 3)]; }

void MultibandComp::Svf::set(float fc, int rate)
{
    const float g = std::tan(kPi * std::min(fc, float(rate) * .45f) / float(rate)), k = 1.41421356f;
    a1 = 1 / (1 + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
}

void MultibandComp::Svf::run(float x, float& lp, float& hp)
{
    const float k = 1.41421356f;
    const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1;
    ic2 = 2 * v2 - ic2;
    lp = v2;
    hp = x - k * v1 - v2;
}

const std::vector<ParamInfo>& MultibandComp::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v = {
            {"Input", K::Linear, -24, 24, 0, "dB"},
            {"Output", K::Linear, -24, 24, 0, "dB"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Knee", K::Linear, 0, 24, 6, "dB"},
            {"Detect", K::Choice, 0, 1, 1, "", {"Peak", "RMS"}},
            {"Low / low-mid", K::Log, 40, 600, 120, "Hz"},
            {"Low-mid / high-mid", K::Log, 300, 4000, 1000, "Hz"},
            {"High-mid / high", K::Log, 2000, 16000, 6000, "Hz"},
        };
        static const float defTh[4] = {-20, -20, -20, -22}, defRa[4] = {3, 2.5f, 2.5f, 3}, defAt[4] = {20, 10, 5, 2}, defRe[4] = {200, 150, 100, 80};
        static char names[4][kPerBand][32];
        static const char* what[kPerBand] = {"threshold", "ratio", "attack", "release", "gain", "solo", "bypass"};
        for (int b = 0; b < 4; ++b) {
            for (int k = 0; k < kPerBand; ++k) std::snprintf(names[b][k], 32, "%s %s", kBandNames[b], what[k]);
            v.push_back({names[b][0], K::Linear, -60, 0, defTh[b], "dB"});
            v.push_back({names[b][1], K::Log, 1, 20, defRa[b], ":1"});
            v.push_back({names[b][2], K::Log, .1f, 200, defAt[b], "ms"});
            v.push_back({names[b][3], K::Log, 10, 2000, defRe[b], "ms"});
            v.push_back({names[b][4], K::Linear, -24, 24, 0, "dB"});
            v.push_back({names[b][5], K::Toggle, 0, 1, 0, ""});
            v.push_back({names[b][6], K::Toggle, 0, 1, 0, ""});
        }
        return v;
    }();
    return ps;
}

const std::vector<FxPreset>& MultibandComp::Presets() const
{
    static const std::vector<FxPreset> pr = {
        preset("Gentle glue", 8, 120, 1000, 6000, {-18, 1.8f, 30, 250, 1}, {-18, 1.6f, 20, 200, 1}, {-18, 1.6f, 10, 150, 1}, {-20, 1.8f, 5, 120, 1}),
        preset("Mastering", 10, 100, 900, 7000, {-16, 2.2f, 40, 300, 1.5f}, {-16, 2, 25, 250, 1.5f}, {-16, 2, 15, 200, 1.5f}, {-18, 2.2f, 8, 150, 1.5f}),
        preset("Tame the lows", 6, 150, 1000, 6000, {-28, 4, 25, 200, 0}, {0, 1, 10, 150, 0}, {0, 1, 5, 100, 0}, {0, 1, 2, 80, 0}),
        preset("De-ess", 4, 120, 1000, 5500, {0, 1, 20, 200, 0}, {0, 1, 10, 150, 0}, {0, 1, 5, 100, 0}, {-32, 6, .5f, 60, 0}),
        preset("Vocal control", 6, 200, 1200, 6500, {-26, 3, 15, 150, 0}, {-22, 2.5f, 8, 120, 1}, {-24, 3, 3, 90, 1}, {-30, 4, 1, 70, 0}),
        preset("Drum punch", 4, 110, 1500, 7000, {-24, 4, 30, 120, 3}, {-24, 3, 15, 100, 2}, {-22, 3, 8, 80, 2}, {-24, 3, 2, 60, 2}),
        preset("Heavy squash", 4, 120, 1000, 6000, {-36, 8, 5, 120, 8}, {-36, 8, 3, 100, 8}, {-36, 8, 2, 80, 8}, {-36, 8, 1, 60, 8}, -2),
        preset("Parallel crush", 2, 120, 1000, 6000, {-40, 12, 2, 100, 12}, {-40, 12, 1, 80, 12}, {-40, 12, .5f, 60, 12}, {-40, 12, .3f, 50, 12}, -4, 40),
        preset("Bright air", 8, 120, 1000, 8000, {-20, 1.5f, 30, 250, 0}, {-20, 1.5f, 15, 200, 0}, {-20, 2, 8, 150, 1}, {-26, 2.5f, 3, 100, 4}),
    };
    return pr;
}

void MultibandComp::Prepare(int rate)
{
    rate_ = rate;
    for (int c = 0; c < 2; ++c) { x1_[c] = x2_[c] = x3_[c] = ap1_[c] = ap3_[c] = Lr4{}; }
    f1_ = f2_ = f3_ = -1;
    for (int b = 0; b < kBands; ++b) { ms_[b] = pk_[b] = grS_[b] = 0; meter_[b] = -100; level_[b] = -100; gr_[b] = 0; }
}

std::string MultibandComp::Status() const
{
    char s[64];
    std::snprintf(s, sizeof s, "GR %.1f / %.1f / %.1f / %.1f dB", ReductionDb(0), ReductionDb(1), ReductionDb(2), ReductionDb(3));
    return s;
}

void MultibandComp::Process(float* lr, int frames, const FxContext&)
{
    // the crossovers (kept in order: each at least an octave above the one below)
    const float f1 = Get(kXover1), f2 = std::max(Get(kXover2), f1 * 2), f3 = std::max(Get(kXover3), f2 * 2);
    if (f1 != f1_ || f2 != f2_ || f3 != f3_) {
        f1_ = f1; f2_ = f2; f3_ = f3;
        for (int c = 0; c < 2; ++c) { x1_[c].set(f1, rate_); x2_[c].set(f2, rate_); x3_[c].set(f3, rate_); ap1_[c].set(f1, rate_); ap3_[c].set(f3, rate_); }
    }
    const float inG = std::pow(10.f, Get(kInput) / 20.f), outG = std::pow(10.f, Get(kOutput) / 20.f), mix = Get(kMix) / 100.f;
    const float knee = Get(kKnee);
    const bool rms = Get(kDetect) >= .5f;
    const float rmsK = 1 - std::exp(-1.f / (.01f * float(rate_))); // 10 ms
    float th[kBands], slope[kBands], atK[kBands], reK[kBands], makeup[kBands];
    bool on[kBands], solo[kBands], anySolo = false;
    for (int b = 0; b < kBands; ++b) {
        th[b] = Get(P(b, kThresh));
        slope[b] = 1 / std::max(1.f, Get(P(b, kRatio))) - 1; // dB of gain per dB over (<= 0)
        atK[b] = 1 - std::exp(-1.f / (Get(P(b, kAttack)) * .001f * float(rate_)));
        reK[b] = 1 - std::exp(-1.f / (Get(P(b, kRelease)) * .001f * float(rate_)));
        makeup[b] = Get(P(b, kGain));
        on[b] = Get(P(b, kBypass)) < .5f;
        solo[b] = Get(P(b, kSolo)) >= .5f;
        anySolo |= solo[b];
    }
    float peakBlock[kBands] = {}, grBlock[kBands] = {};
    for (int i = 0; i < frames; ++i) {
        float band[kBands][2];
        for (int c = 0; c < 2; ++c) {
            const float x = lr[2 * i + c] * inG;
            float lo, hi;
            x2_[c].split(x, lo, hi);
            lo = ap3_[c].allpass(lo); // each half also takes the other half's crossover phase: a flat sum
            hi = ap1_[c].allpass(hi);
            x1_[c].split(lo, band[0][c], band[1][c]);
            x3_[c].split(hi, band[2][c], band[3][c]);
        }
        float wet[2] = {0, 0}, dry[2] = {0, 0};
        for (int b = 0; b < kBands; ++b) {
            const float l = band[b][0], r = band[b][1];
            float det;
            if (rms) {
                ms_[b] += ((l * l + r * r) * .5f - ms_[b]) * rmsK;
                det = std::sqrt(std::max(ms_[b], 0.f)) * 1.41421356f; // (a sine's RMS shown as its peak)
            } else { // the peak, held: up at once, down at the Release (a steady tone gets a steady gain)
                const float x = std::max(std::fabs(l), std::fabs(r));
                pk_[b] = x > pk_[b] ? x : pk_[b] + (x - pk_[b]) * reK[b];
                det = pk_[b];
            }
            const float lev = 20 * std::log10(det + 1e-9f);
            // the static curve with a soft knee
            const float over = lev - th[b];
            float gr;
            if (knee > 0 && std::fabs(over) < knee * .5f) gr = slope[b] * (over + knee * .5f) * (over + knee * .5f) / (2 * knee);
            else gr = over > 0 ? slope[b] * over : 0;
            grS_[b] += (gr - grS_[b]) * (gr < grS_[b] ? atK[b] : reK[b]);
            const float g = on[b] ? std::pow(10.f, (grS_[b] + makeup[b]) / 20.f) : 1.f;
            const bool heard = !anySolo || solo[b];
            for (int c = 0; c < 2; ++c) {
                dry[c] += band[b][c];
                if (heard) wet[c] += band[b][c] * g;
            }
            peakBlock[b] = std::max(peakBlock[b], det);
            grBlock[b] = std::min(grBlock[b], on[b] ? grS_[b] : 0.f);
        }
        for (int c = 0; c < 2; ++c) // the dry part: the same crossovers unprocessed (no phasing against the wet)
            lr[2 * i + c] = dry[c] / inG * (1 - mix) + wet[c] * outG * mix;
    }
    for (int b = 0; b < kBands; ++b) {
        const float db = 20 * std::log10(peakBlock[b] + 1e-9f);
        meter_[b] = std::max(db, meter_[b] - 1.5f); // falls ~ 1.5 dB per block
        level_[b].store(meter_[b], std::memory_order_relaxed);
        gr_[b].store(grBlock[b], std::memory_order_relaxed);
    }
}

std::unique_ptr<Effect> MakeMultibandComp() { return std::make_unique<MultibandComp>(); }

} // namespace daw
