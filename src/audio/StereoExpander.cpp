// Stereo Expander (split out of Effects.cpp; registered there in EffectTypes).
#include "audio/Effects.h"
#include "audio/FxUtil.h"
#include "NoteNames.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace daw {

using namespace fx;

namespace {

/* ------------------------------------------------------------ stereo expander */

// Mid/side stereo widener. Only the side signal is changed, so the mono sum L + R stays the
// same at any setting (mono-compatible). Width scales the existing side; Expand adds a delayed
// copy of the mid into the side, which widens even mono sources; Bass mono high-passes the
// side so the low end stays centred; Auto gain keeps the loudness of the input. The header
// shows the stereo correlation: +1 mono, 0 wide, negative = out of phase (mono problems).
class StereoExpander : public Effect {
public:
    enum { kWidth, kExpand, kDelay, kBassMono, kAutoGain };

    const char* TypeId() const override { return "stereo"; }
    const char* Name() const override { return "Stereo Expander"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Width", K::Linear, 0, 200, 130, "%"},
            {"Expand", K::Linear, 0, 100, 0, "%"},
            {"Delay", K::Linear, 1, 30, 12, "ms"},
            {"Bass mono", K::Log, 20, 500, 120, "Hz"},
            {"Auto gain", K::Toggle, 0, 1, 1},
        };
        return ps;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        line_.init(size_t(rate * .035) + 4);
        width_ = expand_ = delay_ = -1;
        hp1_ = hp2_ = 0;
        eIn_ = eOut_ = 1e-6f;
        gain_ = 1;
        cLR_ = cLL_ = cRR_ = 0;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const float widthT = Get(kWidth) / 100.f, expandT = Get(kExpand) / 100.f, delayT = Get(kDelay) / 1000.f * rate_;
        if (width_ < 0) { width_ = widthT; expand_ = expandT; delay_ = delayT; }
        const float glide = smoothCoef(.05f, rate_);
        // high-pass on the side (state-variable, Q 0.707); 20 Hz = off
        const float fc = Get(kBassMono);
        const bool bassMono = fc > 20.5f;
        const float g = std::tan(kPi * fc / rate_), k = 1.41421356f;
        const float a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
        const bool agc = Get(kAutoGain) >= .5f;
        const float eCoef = smoothCoef(.3f, rate_), gCoef = smoothCoef(.2f, rate_);
        for (int i = 0; i < frames; ++i) {
            width_ += (widthT - width_) * glide;
            expand_ += (expandT - expand_) * glide;
            delay_ += (delayT - delay_) * glide;
            const float l = lr[2 * i], r = lr[2 * i + 1];
            const float m = (l + r) * .5f, sd = (l - r) * .5f;
            line_.push(m);
            float s2 = sd * width_ + line_.read(1 + delay_) * expand_;
            if (bassMono) {
                const float v3 = s2 - hp2_;
                const float v1 = a1 * hp1_ + a2 * v3;
                const float v2 = hp2_ + a2 * hp1_ + a3 * v3;
                hp1_ = 2 * v1 - hp1_;
                hp2_ = 2 * v2 - hp2_;
                s2 = s2 - k * v1 - v2; // high-pass output
            }
            float ol = m + s2, orr = m - s2;
            if (agc) { // match the output's power to the input's (slow, so it does not pump)
                eIn_ += (l * l + r * r - eIn_) * eCoef;
                eOut_ += (ol * ol + orr * orr - eOut_) * eCoef;
                const float target = std::clamp(std::sqrt((eIn_ + 1e-9f) / (eOut_ + 1e-9f)), .25f, 2.f);
                gain_ += (target - gain_) * gCoef;
            } else gain_ += (1 - gain_) * gCoef;
            ol *= gain_;
            orr *= gain_;
            lr[2 * i] = ol;
            lr[2 * i + 1] = orr;
            cLR_ += (ol * orr - cLR_) * eCoef;
            cLL_ += (ol * ol - cLL_) * eCoef;
            cRR_ += (orr * orr - cRR_) * eCoef;
        }
        const float den = std::sqrt(cLL_ * cRR_);
        corr_.store(den > 1e-9f ? std::clamp(cLR_ / den, -1.f, 1.f) : 1.f, std::memory_order_relaxed);
    }
    std::string Status() const override
    {
        char b[32];
        std::snprintf(b, sizeof b, "corr %+.2f", corr_.load(std::memory_order_relaxed));
        return b;
    }

private:
    int rate_ = 48000;
    ModLine line_;
    float width_ = -1, expand_ = -1, delay_ = -1;
    float hp1_ = 0, hp2_ = 0;
    float eIn_ = 1e-6f, eOut_ = 1e-6f, gain_ = 1;
    float cLR_ = 0, cLL_ = 0, cRR_ = 0;
    std::atomic<float> corr_{1};
};


} // namespace

std::unique_ptr<Effect> MakeStereoExpander() { return std::make_unique<StereoExpander>(); }

} // namespace daw
