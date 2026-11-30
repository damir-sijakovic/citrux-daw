// Low Pass: a high cut with a choice of slope (6 / 12 / 24 / 36 / 48 dB per octave, Butterworth
// cascades), resonance at the cutoff, and where it works: both channels, the sides only (the highs
// above the cutoff stay in the middle: a darker, narrower top) or the middle only. The cutoff glides
// (no zipper noise): sweep it with automation.
#include "audio/Effects.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;

// Butterworth: the Q of each 2-pole stage for an order of 2, 4, 6, 8
const float kQ2[] = {.7071f};
const float kQ4[] = {.5412f, 1.3066f};
const float kQ6[] = {.5176f, .7071f, 1.9319f};
const float kQ8[] = {.5098f, .6013f, .9000f, 2.5629f};

class LowPass : public Effect {
public:
    enum { kCutoff, kSlope, kReso, kApply };

    const char* TypeId() const override { return "lowpass"; }
    const char* Name() const override { return "Low Pass"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Cutoff", K::Log, 40, 20000, 5000, "Hz"},
            {"Slope", K::Choice, 0, 4, 2, "", {"6 dB/oct", "12 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct"}},
            {"Resonance", K::Linear, 0, 100, 0, "%"},
            {"Apply to", K::Choice, 0, 2, 0, "", {"Both channels", "Sides only", "Mid only"}},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Air cut 12 kHz", {{kCutoff, 12000}, {kSlope, 2}}},
            {"Warm 6 kHz", {{kCutoff, 6000}, {kSlope, 1}}},
            {"Dark 2 kHz", {{kCutoff, 2000}, {kSlope, 2}}},
            {"Muffled (next room) 600 Hz", {{kCutoff, 600}, {kSlope, 3}}},
            {"Underwater 300 Hz", {{kCutoff, 300}, {kSlope, 4}, {kReso, 20}}},
            {"Lo-fi 3.5 kHz", {{kCutoff, 3500}, {kSlope, 4}}},
            {"Resonant sweep", {{kCutoff, 1200}, {kSlope, 2}, {kReso, 70}}},
            {"Gentle 6 dB", {{kCutoff, 4000}, {kSlope, 0}}},
            {"Soften the sides 5 kHz", {{kCutoff, 5000}, {kSlope, 1}, {kApply, 1}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        char b[48];
        const float c = Get(kCutoff);
        if (c < 1000) std::snprintf(b, sizeof b, "%.0f Hz", c);
        else std::snprintf(b, sizeof b, "%.1f kHz", c / 1000);
        return b;
    }
    void Prepare(int rate) override
    {
        rate_ = float(rate);
        for (auto& ch : s_)
            for (auto& st : ch) st[0] = st[1] = 0;
        for (float& z : one_) z = 0;
        logCut_ = -1;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const int slope = std::clamp(int(Get(kSlope)), 0, 4);
        const int apply = std::clamp(int(Get(kApply)), 0, 2);
        const float reso = Get(kReso) / 100.f;
        const float target = std::log2(std::min(Get(kCutoff), rate_ * .45f));
        if (logCut_ < 0) logCut_ = target;
        // the 2-pole stages of this slope (6 dB: one 1-pole stage instead)
        const float* qs = slope == 1 ? kQ2 : slope == 2 ? kQ4 : slope == 3 ? kQ6 : slope == 4 ? kQ8 : nullptr;
        const int n = slope == 0 ? 0 : slope == 1 ? 1 : slope == 2 ? 2 : slope == 3 ? 3 : 4;
        const float glide = 1.f - std::exp(-1.f / (.02f * rate_)) ; // 20 ms per step of the cutoff
        float g = 0, a1[4] = {}, a2[4] = {}, a3[4] = {}, k[4] = {}, p1 = 0;
        for (int i = 0; i < frames; ++i) {
            if ((i & 7) == 0) { // coefficients every 8 frames
                logCut_ += (target - logCut_) * (1.f - std::pow(1.f - glide, 8.f));
                g = std::tan(kPi * std::exp2(logCut_) / rate_);
                for (int s = 0; s < n; ++s) {
                    float q = qs[s];
                    if (s == n - 1) q *= 1 + reso * 8; // resonance: the last stage peaks
                    k[s] = 1.f / q;
                    a1[s] = 1.f / (1.f + g * (g + k[s]));
                    a2[s] = g * a1[s];
                    a3[s] = g * a2[s];
                }
                p1 = g / (1 + g); // 1-pole
            }
            float x[2] = {lr[2 * i], lr[2 * i + 1]};
            if (apply != 0) { const float m = .5f * (x[0] + x[1]), sd = .5f * (x[0] - x[1]); x[0] = m; x[1] = sd; }
            for (int c = 0; c < 2; ++c) {
                if ((apply == 1 && c == 0) || (apply == 2 && c == 1)) continue; // the part that stays
                float v = x[c];
                if (n == 0) { // 6 dB: one pole
                    const float lp = one_[c] + p1 * (v - one_[c]);
                    one_[c] = 2 * lp - one_[c];
                    v = lp;
                }
                for (int s = 0; s < n; ++s) {
                    float& ic1 = s_[c][s][0];
                    float& ic2 = s_[c][s][1];
                    const float v3 = v - ic2;
                    const float v1 = a1[s] * ic1 + a2[s] * v3;
                    const float v2 = ic2 + a2[s] * ic1 + a3[s] * v3;
                    ic1 = 2 * v1 - ic1;
                    ic2 = 2 * v2 - ic2;
                    v = v2; // the low pass
                }
                x[c] = v;
            }
            if (apply != 0) { const float l = x[0] + x[1], r = x[0] - x[1]; x[0] = l; x[1] = r; }
            lr[2 * i] = x[0];
            lr[2 * i + 1] = x[1];
        }
    }

private:
    float rate_ = 48000;
    float s_[2][4][2] = {}; // channel, stage, state
    float one_[2] = {};
    float logCut_ = -1;
};

} // namespace

std::unique_ptr<Effect> MakeLowPass() { return std::make_unique<LowPass>(); }

} // namespace daw
