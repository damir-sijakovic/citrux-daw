// Voice Changer: pitch and formant of a voice, separately (PSOLA). The voice's pitch period is found
// (YIN, on a 4x decimated copy); grains two periods long are cut pitch-synchronously and laid down
// again at the new pitch's spacing (Pitch, +-12 st: the formants stay), each read faster or slower
// (Formant, +-12 st: male <-> female without changing the pitch). Robotic: the grains at one fixed
// rate, a monotone robot (Pitch sets its note). Mix: dry / effect (the dry part delayed as much as
// the effect, so mixing does not comb). Mono in (the sum), the same out on both sides. ~43 ms latency.
#include "audio/Effects.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace daw {

namespace {

constexpr int kRing = 1 << 14, kMask = kRing - 1;
constexpr int kLatency = 2048;           // samples the output trails the input (the longest grain fits)
constexpr int kDec = 4;                  // pitch detection on every 4th sample
constexpr int kYinW = 512, kYinMax = 220; // detection window, longest period (decimated samples)
constexpr int kDecRing = 1024;

class VoiceChanger : public Effect {
public:
    enum { kFormant, kPitch, kRobotic, kMix, kCount };

    const char* TypeId() const override { return "voicechanger"; }
    const char* Name() const override { return "Voice Changer"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Formant", K::Linear, -12, 12, 0, "st"}, // - bigger (male) .. + smaller (female)
            {"Pitch", K::Linear, -12, 12, 0, "st"},
            {"Robotic", K::Toggle, 0, 1, 0},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Male -> female", {{kPitch, 6}, {kFormant, 4}}},
            {"Female -> male", {{kPitch, -6}, {kFormant, -4}}},
            {"Deep voice", {{kPitch, -7}, {kFormant, -3}}},
            {"Monster", {{kPitch, -12}, {kFormant, -8}}},
            {"Chipmunk", {{kPitch, 12}, {kFormant, 8}}},
            {"Child", {{kPitch, 5}, {kFormant, 6}}},
            {"Same voice, an octave up", {{kPitch, 12}}},
            {"Robot", {{kRobotic, 1}, {kPitch, 0}}},
            {"Low robot", {{kRobotic, 1}, {kPitch, -7}, {kFormant, -2}}},
            {"Giant (formant only)", {{kFormant, -9}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        const float hz = shownHz_.load(std::memory_order_relaxed);
        if (hz <= 0) return "no pitch (unvoiced)";
        char b[48];
        std::snprintf(b, sizeof b, "voice %.0f Hz", hz);
        return b;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        in_.assign(kRing, 0.f);
        acc_.assign(kRing, 0.f);
        win_.assign(kRing, 0.f);
        dry_.assign(kRing * 2, 0.f);
        dec_.assign(kDecRing, 0.f);
        yin_.assign(kYinMax + 1, 0.f);
        t_ = 0;
        nextMark_ = kLatency;
        anaMark_ = 0;
        decAcc_ = 0;
        decN_ = 0;
        decPos_ = 0;
        sinceDetect_ = 0;
        period_ = defaultPeriod();
        shownHz_ = 0;
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        if (in_.empty()) return;
        const float pitch = std::exp2(Get(kPitch) / 12.f);
        const float form = std::exp2(Get(kFormant) / 12.f);
        const bool robot = Get(kRobotic) >= .5f;
        const float mix = Get(kMix) / 100.f;
        const float robotPeriod = float(rate_) / (130.f * pitch); // the robot's note: 130 Hz, moved by Pitch
        for (int i = 0; i < frames; ++i) {
            const float L = lr[2 * i], R = lr[2 * i + 1];
            const float x = .5f * (L + R);
            in_[size_t(t_ & kMask)] = x;
            dry_[size_t((t_ & kMask) * 2)] = L;
            dry_[size_t((t_ & kMask) * 2 + 1)] = R;
            // pitch detection: a decimated copy (a 4-sample average), analysed every 64 of its samples
            decAcc_ += x;
            if (++decN_ == kDec) {
                dec_[size_t(decPos_ & (kDecRing - 1))] = decAcc_ / kDec;
                ++decPos_;
                decAcc_ = 0;
                decN_ = 0;
                if (++sinceDetect_ >= 64) { sinceDetect_ = 0; detect(); }
            }
            // the output trails the input: the grains whose time has come, then this sample
            const int64_t t = t_ - kLatency;
            while (t >= 0 && double(t) >= nextMark_) {
                grain(int64_t(nextMark_), form);
                nextMark_ += robot ? robotPeriod : std::max(16.f, period_ / pitch);
            }
            float y = 0;
            if (t >= 0) {
                const size_t k = size_t(t & kMask);
                y = acc_[k] / std::max(win_[k], 1.f); // overlapping grains: their windows' sum
                acc_[k] = win_[k] = 0;
            }
            const size_t dk = size_t((std::max<int64_t>(t, 0) & kMask) * 2);
            const float dL = t >= 0 ? dry_[dk] : 0.f, dR = t >= 0 ? dry_[dk + 1] : 0.f;
            lr[2 * i] = dL * (1 - mix) + y * mix;
            lr[2 * i + 1] = dR * (1 - mix) + y * mix;
            ++t_;
        }
    }

private:
    float defaultPeriod() const { return .006f * float(rate_); } // unvoiced: short grains

    // YIN: the period of the newest kYinW decimated samples (cumulative mean normalised difference)
    void detect()
    {
        if (decPos_ < kYinW + kYinMax) return;
        const int64_t start = decPos_ - kYinW - kYinMax;
        auto at = [&](int64_t i) { return dec_[size_t(i & (kDecRing - 1))]; };
        float energy = 0;
        for (int j = 0; j < kYinW; ++j) energy += at(start + j) * at(start + j);
        if (energy / kYinW < 1e-7f) { shownHz_ = 0; return; } // silence: keep the last period
        const int tauMin = std::max(2, int(float(rate_) / kDec / 900.f));
        yin_[0] = 1;
        float run = 0;
        int best = -1;
        for (int tau = 1; tau <= kYinMax; ++tau) {
            float d = 0;
            for (int j = 0; j < kYinW; ++j) {
                const float e = at(start + j) - at(start + j + tau);
                d += e * e;
            }
            run += d;
            yin_[size_t(tau)] = run > 0 ? d * float(tau) / run : 1.f;
        }
        for (int tau = tauMin; tau < kYinMax; ++tau)
            if (yin_[size_t(tau)] < .15f) { // the first dip under the threshold, then its bottom
                while (tau + 1 < kYinMax && yin_[size_t(tau + 1)] < yin_[size_t(tau)]) ++tau;
                best = tau;
                break;
            }
        if (best < 0) { // no clear period: unvoiced (s, f, breath)
            period_ += (defaultPeriod() - period_) * .5f;
            shownHz_ = 0;
            return;
        }
        // parabolic interpolation around the dip
        float tau = float(best);
        if (best > 1 && best < kYinMax) {
            const float a = yin_[size_t(best - 1)], b = yin_[size_t(best)], c = yin_[size_t(best + 1)];
            const float den = a - 2 * b + c;
            if (std::fabs(den) > 1e-9f) tau += .5f * (a - c) / den;
        }
        const float p = tau * kDec;
        period_ = std::fabs(p - period_) > period_ * .25f ? p : period_ + (p - period_) * .5f; // jumps follow at once
        shownHz_ = float(rate_) / p;
    }

    // one grain at output time m: two analysis periods around the analysis mark nearest m, read
    // `form` times as fast (the formants move), Hann windowed, added to the output
    void grain(int64_t m, float form)
    {
        const float P = std::clamp(period_, 16.f, float(kLatency) * .45f);
        if (anaMark_ < double(m) - 2 * P || anaMark_ > double(m)) anaMark_ = double(m); // (re)start
        while (anaMark_ + P <= double(m)) anaMark_ += P; // pitch-synchronous: marks one period apart
        const double c = anaMark_;
        const float H = P / form; // half a grain, in output samples
        const int len = std::max(2, int(2 * H));
        for (int k = 0; k < len; ++k) {
            const float j = (float(k) - H) * form; // analysis offset from the mark
            const double src = c + double(j);
            const int64_t s0 = int64_t(std::floor(src));
            const float fr = float(src - double(s0));
            const float a = in_[size_t(s0 & kMask)], b = in_[size_t((s0 + 1) & kMask)];
            const float w = .5f - .5f * std::cos(2 * 3.14159265f * float(k) / float(len));
            const size_t o = size_t((m + k) & kMask);
            acc_[o] += (a + (b - a) * fr) * w;
            win_[o] += w;
        }
    }

    int rate_ = 48000;
    std::vector<float> in_, acc_, win_, dry_, dec_, yin_;
    int64_t t_ = 0, decPos_ = 0;
    double nextMark_ = kLatency, anaMark_ = 0;
    float decAcc_ = 0, period_ = 288;
    int decN_ = 0, sinceDetect_ = 0;
    std::atomic<float> shownHz_{0};
};

} // namespace

std::unique_ptr<Effect> MakeVoiceChanger() { return std::make_unique<VoiceChanger>(); }

} // namespace daw
