#pragma once
// Multiband Compressor: the sound split into four bands (Low, Low-mid, High-mid, High) at three
// crossovers (Linkwitz-Riley 4th order, phase-matched: the bands add back up flat), each band
// with its own compressor: Threshold, Ratio, Attack, Release, Gain (makeup), Solo, Bypass.
// Global: Knee (soft), Detect (Peak or RMS), the two sides linked (the image stays), Input,
// Output, Mix (parallel: the dry part goes through the same crossovers, no phasing).
// No delay. The view shows each band's level, threshold and gain reduction (drag a band to set
// its threshold; S / B under it: solo / bypass).
#include "audio/Effects.h"
#include <atomic>

namespace daw {

class MultibandComp : public Effect {
public:
    static constexpr int kBands = 4, kPerBand = 7;
    enum { kInput, kOutput, kMix, kKnee, kDetect, kXover1, kXover2, kXover3, kFirstBand };
    enum { kThresh, kRatio, kAttack, kRelease, kGain, kSolo, kBypass };
    static int P(int band, int what) { return kFirstBand + band * kPerBand + what; }
    static const char* BandName(int b);

    const char* TypeId() const override { return "multiband"; }
    const char* Name() const override { return "Multiband Compressor"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    const char* ViewTag() const override { return "fxmultiband"; }
    void Prepare(int rate) override;
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;

    // per band, for the view: the input level (dB, after Input) and the gain reduction (dB, <= 0)
    float LevelDb(int b) const { return level_[b].load(std::memory_order_relaxed); }
    float ReductionDb(int b) const { return gr_[b].load(std::memory_order_relaxed); }

private:
    struct Svf { // trapezoidal state-variable filter, Q 0.707 (a Butterworth 2nd-order section)
        float a1 = 0, a2 = 0, a3 = 0, ic1 = 0, ic2 = 0;
        void set(float fc, int rate);
        void run(float x, float& lp, float& hp);
    };
    struct Lr4 { // Linkwitz-Riley 4th order: low + high add up to an allpass
        Svf lp1, lp2, hp1, hp2;
        void set(float fc, int rate) { lp1.set(fc, rate); lp2.set(fc, rate); hp1.set(fc, rate); hp2.set(fc, rate); }
        void split(float x, float& lo, float& hi)
        {
            float l, h, d;
            lp1.run(x, l, d); lp2.run(l, lo, d);
            hp1.run(x, d, h); hp2.run(h, d, hi);
        }
        float allpass(float x) { float lo, hi; split(x, lo, hi); return lo + hi; }
    };
    int rate_ = 48000;
    Lr4 x1_[2], x2_[2], x3_[2], ap1_[2], ap3_[2];
    float f1_ = -1, f2_ = -1, f3_ = -1;
    float ms_[kBands] = {};  // RMS detector (mean square)
    float pk_[kBands] = {};  // Peak detector (instant rise, falls at the band's Release)
    float grS_[kBands] = {}; // the smoothed gain reduction (dB)
    float meter_[kBands] = {};
    std::atomic<float> level_[kBands], gr_[kBands];
};

std::unique_ptr<Effect> MakeMultibandComp();

} // namespace daw
