// Frequency Shifter: every frequency moved by Shift Hz (not by an interval, as a pitch shifter
// does): harmonics stop being harmonic, so small shifts detune and beat (phasing, a lively chorus),
// big ones turn metallic, bell-like, like a radio between stations. Single-sideband: the signal and
// a 90-degree copy of it (two allpass chains, a Hilbert pair) mixed with a sine / cosine at Shift.
// Feedback sends the output round again (a shift each pass: the endless rising / falling "barber
// pole" spirals); Spread shifts the right side the other way (wide, swirling). Direction Both keeps
// the up and the down copy and drops the original: ring modulation (robot voices, clangy bells).
// No delay.
#include "audio/Effects.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {

constexpr double kTwoPi = 6.283185307179586;

// one path of the Hilbert pair: four second-order allpass sections in z^-2 (O. Niemitalo's design:
// the two paths stay ~90 degrees apart from ~20 Hz to ~20 kHz at 44.1 / 48 kHz)
struct AllpassChain {
    double c[4] = {};
    double x1[4] = {}, x2[4] = {}, y1[4] = {}, y2[4] = {};
    void set(const double* a) { for (int i = 0; i < 4; ++i) c[i] = a[i] * a[i]; }
    double run(double x)
    {
        for (int i = 0; i < 4; ++i) {
            const double y = c[i] * (x + y2[i]) - x2[i];
            x2[i] = x1[i]; x1[i] = x;
            y2[i] = y1[i]; y1[i] = y;
            x = y;
        }
        return x;
    }
    void clear() { for (int i = 0; i < 4; ++i) x1[i] = x2[i] = y1[i] = y2[i] = 0; }
};

const double kA[4] = {0.6923878, 0.9360654322959, 0.9882295226860, 0.9987488452737};
const double kB[4] = {0.4021921162426, 0.8561710882420, 0.9722909545651, 0.9952884791278};

class FreqShifter : public Effect {
public:
    enum { kShift, kFine, kFeedback, kSpread, kMix, kDirection, kCount };
    const char* TypeId() const override { return "freqshift"; }
    const char* Name() const override { return "Frequency Shifter"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Shift", K::Linear, -2000, 2000, 50, "Hz"},
            {"Fine", K::Linear, -10, 10, 0, "Hz"},
            {"Feedback", K::Linear, 0, 95, 0, "%"},
            {"Spread", K::Linear, 0, 100, 0, "%"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Direction", K::Choice, 0, 2, 0, "", {"Up", "Down", "Both (ring mod)"}},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Slow phasing", {{kShift, 0}, {kFine, .5f}, {kFeedback, 0}, {kSpread, 0}, {kMix, 50}, {kDirection, 0}}},
            {"Wide shimmer", {{kShift, 3}, {kFine, 0}, {kFeedback, 0}, {kSpread, 100}, {kMix, 50}, {kDirection, 0}}},
            {"Detuned radio", {{kShift, 120}, {kFine, 0}, {kFeedback, 0}, {kSpread, 0}, {kMix, 100}, {kDirection, 0}}},
            {"Metal bells", {{kShift, 470}, {kFine, 0}, {kFeedback, 20}, {kSpread, 30}, {kMix, 100}, {kDirection, 0}}},
            {"Rising spiral", {{kShift, 4}, {kFine, 0}, {kFeedback, 80}, {kSpread, 0}, {kMix, 60}, {kDirection, 0}}},
            {"Falling spiral", {{kShift, -4}, {kFine, 0}, {kFeedback, 80}, {kSpread, 0}, {kMix, 60}, {kDirection, 0}}},
            {"Dark down", {{kShift, -300}, {kFine, 0}, {kFeedback, 0}, {kSpread, 0}, {kMix, 100}, {kDirection, 0}}},
            {"Ring: robot voice", {{kShift, 30}, {kFine, 0}, {kFeedback, 0}, {kSpread, 0}, {kMix, 100}, {kDirection, 2}}},
            {"Ring: bells", {{kShift, 440}, {kFine, 0}, {kFeedback, 0}, {kSpread, 0}, {kMix, 100}, {kDirection, 2}}},
            {"Ring: sci-fi", {{kShift, 1200}, {kFine, 0}, {kFeedback, 25}, {kSpread, 20}, {kMix, 80}, {kDirection, 2}}},
            {"Ring: tremolo", {{kShift, 6}, {kFine, 0}, {kFeedback, 0}, {kSpread, 0}, {kMix, 100}, {kDirection, 2}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        char b[32];
        const int dir = int(Get(kDirection));
        const float hz = Get(kShift) + Get(kFine);
        if (dir == 2) std::snprintf(b, sizeof b, "ring %.1f Hz", std::fabs(hz));
        else std::snprintf(b, sizeof b, "%+.1f Hz", dir == 1 ? -hz : hz);
        return b;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        for (int c = 0; c < 2; ++c) {
            a_[c].set(kA);
            b_[c].set(kB);
            a_[c].clear();
            b_[c].clear();
            prevB_[c] = fb_[c] = 0;
        }
        phase_ = phaseR_ = 0;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const double hz = double(Get(kShift)) + double(Get(kFine));
        const double inc = hz / rate_;
        const float fb = Get(kFeedback) / 100.f, mix = Get(kMix) / 100.f;
        const double spread = Get(kSpread) / 100.0; // the right side: the shift times (1 - 2 x spread)
        const int dir = std::clamp(int(Get(kDirection)), 0, 2);
        const double imK = dir == 0 ? 1 : dir == 1 ? -1 : 0; // Down: the other sideband; Both: none dropped
        const double reK = dir == 2 ? std::sqrt(2.0) : 1;    // (ring: two half-level copies, same loudness)
        for (int i = 0; i < frames; ++i) {
            const double cl = std::cos(kTwoPi * phase_), sl = std::sin(kTwoPi * phase_);
            const double cr = std::cos(kTwoPi * phaseR_), sr = std::sin(kTwoPi * phaseR_);
            for (int c = 0; c < 2; ++c) {
                const float x = lr[2 * i + c];
                const double in = double(x) + double(fb) * fb_[c];
                const double re = a_[c].run(in);
                const double im = prevB_[c]; // (the b path one sample late: the pair lines up)
                prevB_[c] = b_[c].run(in);
                const double y = reK * (c == 0 ? re * cl : re * cr) + imK * (c == 0 ? im * sl : im * sr); // (+: up)
                fb_[c] = std::tanh(y); // (kept bounded)
                lr[2 * i + c] = float(double(x) * (1 - mix) + y * mix);
            }
            phase_ += inc;
            phase_ -= std::floor(phase_);
            phaseR_ += inc * (1 - 2 * spread);
            phaseR_ -= std::floor(phaseR_);
        }
    }

private:
    int rate_ = 48000;
    AllpassChain a_[2], b_[2];
    double prevB_[2] = {}, fb_[2] = {};
    double phase_ = 0, phaseR_ = 0; // the oscillator at Shift (left / right)
};

} // namespace

std::unique_ptr<Effect> MakeFreqShifter() { return std::make_unique<FreqShifter>(); }

} // namespace daw
