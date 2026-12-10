// Transient Shaper: the punch (Attack) and the tail (Sustain) of every hit made louder or quieter,
// with no threshold: it follows the shape of the sound, not its level, so a quiet hit is shaped
// like a loud one. Two pairs of envelope followers on the louder of the two sides:
//   attack: a fast-rising and a slow-rising follower (same release); while the fast one is ahead
//           (the first few ms of a hit) their ratio in dB is the attack part;
//   sustain: a fast-falling and a slow-falling follower (same attack); while the slow one stays
//           above (the ring and room after the hit) their ratio in dB is the sustain part.
// The gain (dB) = Attack x attack part + Sustain x sustain part, kept within +-24 dB, the same for
// both sides (the stereo image stays). Speed sets how long counts as the attack (tight: a click;
// loose: the whole body). Clip: a soft limit near 0 dBFS (a big attack boost cannot overload).
// No delay.
#include "audio/Effects.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {

class TransientShaper : public Effect {
public:
    enum { kAttack, kSustain, kSpeed, kOutput, kClip, kMix, kCount };
    const char* TypeId() const override { return "transient"; }
    const char* Name() const override { return "Transient Shaper"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Attack", K::Linear, -100, 100, 0, "%"},
            {"Sustain", K::Linear, -100, 100, 0, "%"},
            {"Speed", K::Linear, 0, 100, 50, "%"},
            {"Output", K::Linear, -24, 12, 0, "dB"},
            {"Clip", K::Toggle, 0, 1, 1, ""},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Punchy kick", {{kAttack, 60}, {kSustain, -20}, {kSpeed, 55}, {kOutput, -2}, {kClip, 1}, {kMix, 100}}},
            {"Snappy snare", {{kAttack, 80}, {kSustain, 0}, {kSpeed, 30}, {kOutput, -3}, {kClip, 1}, {kMix, 100}}},
            {"Tight drums", {{kAttack, 20}, {kSustain, -70}, {kSpeed, 50}, {kOutput, 0}, {kClip, 1}, {kMix, 100}}},
            {"Roomy drums", {{kAttack, 0}, {kSustain, 70}, {kSpeed, 50}, {kOutput, -4}, {kClip, 1}, {kMix, 100}}},
            {"Soft pluck", {{kAttack, -60}, {kSustain, 20}, {kSpeed, 40}, {kOutput, 0}, {kClip, 1}, {kMix, 100}}},
            {"De-click", {{kAttack, -40}, {kSustain, 0}, {kSpeed, 5}, {kOutput, 0}, {kClip, 1}, {kMix, 100}}},
            {"Parallel smack", {{kAttack, 100}, {kSustain, -40}, {kSpeed, 40}, {kOutput, -4}, {kClip, 1}, {kMix, 50}}},
            {"Dry hits", {{kAttack, 30}, {kSustain, -100}, {kSpeed, 70}, {kOutput, 0}, {kClip, 1}, {kMix, 100}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        char b[32];
        std::snprintf(b, sizeof b, "%+.1f dB", shownDb_.load(std::memory_order_relaxed));
        return b;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        aFast_ = aSlow_ = sFast_ = sSlow_ = 0;
        gainDb_ = 0;
        peakDb_ = 0;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const float atk = Get(kAttack) / 100.f, sus = Get(kSustain) / 100.f;
        const float speed = Get(kSpeed) / 100.f;
        const float out = std::pow(10.f, Get(kOutput) / 20.f);
        // (only when the shaper can add level: at Attack / Sustain <= 0 and Output <= 0 dB the sound is untouched)
        const bool clip = Get(kClip) >= .5f && (atk > 0 || sus > 0 || out > 1.0001f);
        const float mix = Get(kMix) / 100.f;
        auto coef = [&](float ms) { return 1.f - std::exp(-1.f / (ms * .001f * rate_)); };
        // Speed 0 (tight) .. 100 (loose)
        const float kFastUp = coef(.3f), kSlowUp = coef(2.f + 18.f * speed);           // the attack pair's rise
        const float kAtkDown = coef(40.f + 160.f * speed);                             // ... and their fall
        const float kSusUp = coef(1.f);                                                // the sustain pair's rise
        const float kFastDown = coef(15.f + 45.f * speed), kSlowDown = coef(150.f + 450.f * speed); // ... and fall
        const float kGain = coef(.5f); // the gain itself slightly smoothed (no zipper clicks)
        const float floor = 1e-5f;     // -100 dB: below it the followers rest (silence is not shaped)
        float peak = 0;
        for (int i = 0; i < frames; ++i) {
            const float l = lr[2 * i], r = lr[2 * i + 1];
            const float x = std::max(std::fabs(l), std::fabs(r));
            aFast_ += (x - aFast_) * (x > aFast_ ? kFastUp : kAtkDown);
            aSlow_ += (x - aSlow_) * (x > aSlow_ ? kSlowUp : kAtkDown);
            sFast_ += (x - sFast_) * (x > sFast_ ? kSusUp : kFastDown);
            sSlow_ += (x - sSlow_) * (x > sSlow_ ? kSusUp : kSlowDown);
            float target = 0;
            if (aFast_ > floor) {
                const float aDb = 20.f * std::log10(aFast_ / std::max(aSlow_, floor)); // >= 0 at a hit
                const float sDb = 20.f * std::log10(std::max(sSlow_, floor) / std::max(sFast_, floor)); // >= 0 in a tail
                target = atk * std::max(0.f, aDb) * .8f + sus * std::max(0.f, sDb) * 1.2f;
            }
            // the tail fades towards silence: the sustain part fades out with it below -70 dB
            if (sSlow_ < 3e-4f) target *= sSlow_ / 3e-4f;
            target = std::clamp(target, -24.f, 24.f);
            gainDb_ += (target - gainDb_) * kGain;
            const float g = std::pow(10.f, gainDb_ / 20.f) * out;
            float yl = l * g, yr = r * g;
            if (clip) { yl = soft(yl); yr = soft(yr); }
            lr[2 * i] = l * (1 - mix) + yl * mix;
            lr[2 * i + 1] = r * (1 - mix) + yr * mix;
            if (std::fabs(gainDb_) > std::fabs(peak)) peak = gainDb_;
        }
        // the readout: the biggest change of this block, held a little
        peakDb_ = std::fabs(peak) >= std::fabs(peakDb_) ? peak : peakDb_ * .9f;
        shownDb_.store(peakDb_, std::memory_order_relaxed);
    }

private:
    static float soft(float x) // unchanged below 0.8, then bends smoothly towards 1.0
    {
        const float a = std::fabs(x);
        if (a <= .8f) return x;
        return std::copysign(.8f + .2f * std::tanh((a - .8f) / .2f), x);
    }
    int rate_ = 48000;
    float aFast_ = 0, aSlow_ = 0, sFast_ = 0, sSlow_ = 0, gainDb_ = 0, peakDb_ = 0;
    std::atomic<float> shownDb_{0};
};

} // namespace

std::unique_ptr<Effect> MakeTransientShaper() { return std::make_unique<TransientShaper>(); }

} // namespace daw
