// Sample Reducer (split out of Effects.cpp; registered there in EffectTypes).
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


/* ------------------------------------------------------------ sample reducer */

// A remake of "Sample Reducer" (TbT, Beta v1.0, 2003), from its compiled code. A counter runs at
// the reduced rate (knob^2 x the host rate; the rate glides to a new knob setting by 1/1024 of
// the distance + 1 Hz per sample); each time it passes a whole number the input joins a 4-sample
// history, and a 4-point Hermite curve is read at a position t that depends on the mode:
//   1 the counter's fraction (smooth), 2 always 0 (sample and hold), 3 / 4 / 5 the lowest bit of
//   n / n^3 / n^2 (jumps between neighbours: glitchy bit noise), 6 / 7 as 1, plus a 401-sample
//   comb read 400 x knob ahead of the write position: the input is averaged with it, mode 6 feeds
//   the output x 1.3 back, mode 7 writes input - 1.2 x output (its right channel takes the left
//   input, as the original did).
// Output clipped to +-0.9999, as the original.
class SampleReducer : public Effect {
public:
    enum { kRate, kMode, kMix, kCount };

    const char* TypeId() const override { return "samplereducer"; }
    const char* Name() const override { return "Sample Reducer"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Sample rate", K::Linear, 0, 100, 100, "%"}, // the original knob: rate = knob^2 x host rate
            {"Mode", K::Choice, 0, 6, 0, "",
             {"1 Smooth", "2 Hold", "3 Odd / even", "4 Cube bits", "5 Square bits", "6 Comb feedback", "7 Comb negative"}},
            {"Mix", K::Linear, 0, 100, 100, "%"}, // dry / wet (not in the original: 100 % = the original)
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Off (full rate)", {}},
            {"Telephone smooth", {{kRate, 40.8f}}},          // ~8 kHz at 48 kHz
            {"Lo-fi hold 11 kHz", {{kRate, 47.9f}, {kMode, 1}}},
            {"Crunchy 4 kHz", {{kRate, 28.9f}, {kMode, 1}}},
            {"Glitch bits", {{kRate, 35}, {kMode, 4}}},
            {"Cube grit", {{kRate, 55}, {kMode, 3}}},
            {"Comb echo", {{kRate, 60}, {kMode, 5}}},
            {"Comb negative", {{kRate, 70}, {kMode, 6}}},
        };
        return pr;
    }

    void Prepare(int rate) override // the original's resume()
    {
        rate_ = rate;
        const double a = Get(kRate) / 100.0;
        counter_ = 0;
        prevInt_ = -1;
        cur_ = double(ftol(a * a * rate));
        for (auto& h : hist_) h.fill(0.f);
        for (auto& b : buf_) b.fill(0.f);
        w_ = 0;
        for (auto& d : dry_) d[0] = d[1] = 0;
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        const double fs = rate_;
        const double a = Get(kRate) / 100.0;
        const long long target = ftol(a * a * fs);
        const int mode = int(Get(kMode));
        const bool full = target == ftol(fs) && mode <= 5;
        const float mix = Get(kMix) / 100.f;
        for (int i = 0; i < frames; ++i) {
            float x[2] = {lr[2 * i] - 1e-10f, lr[2 * i + 1] - 1e-10f};
            if (mode >= 5) { // comb: average with the buffer, 400 x knob ahead of the write position
                const int d = int(ftol(a * -400.0));
                const int r = (w_ - d) % 400;
                for (int c = 0; c < 2; ++c) x[c] = std::clamp((buf_[c][size_t(r)] + x[c]) * .5f, -1.f, 1.f);
            }
            bool fresh = true; // a new sample enters the history
            if (full) counter_ = 0;
            else {
                counter_ += cur_ / fs + 1e-10;
                fresh = ftol(counter_) != ftol(prevInt_);
            }
            if (fresh) {
                const long long n = ftol(counter_);
                prevInt_ = double(n);
                if (prevInt_ == counter_) counter_ = 0;
                for (int c = 0; c < 2; ++c) {
                    auto& h = hist_[c];
                    h[0] = h[1]; h[1] = h[2]; h[2] = h[3]; h[3] = x[c];
                }
            }
            // the rate glides to the knob
            if (ftol(cur_) != target) {
                if (ftol(cur_) < target) cur_ += (double(target) - cur_) * (1.0 / 1024) + 1;
                if (ftol(cur_) > target) cur_ -= (cur_ - double(target)) * (1.0 / 1024) + 1;
            }
            float t = 0;
            switch (mode) {
            case 1: t = float(prevInt_ - double(ftol(prevInt_))); break; // 0: hold
            case 2: t = float(ftol(counter_) & 1); break;
            case 3: t = float(ftol(counter_ * counter_ * counter_) & 1); break;
            case 4: t = float(ftol(counter_ * counter_) & 1); break;
            default: t = float(counter_ - double(ftol(counter_))); break; // 1, 6, 7
            }
            float y[2];
            for (int c = 0; c < 2; ++c) { // 4-point Hermite
                const auto& h = hist_[c];
                const float cc = (h[2] - h[0]) * .5f, v = h[1] - h[2], w = cc + v;
                const float aa = w + v + (h[3] - h[1]) * .5f, b = w + aa;
                y[c] = std::clamp(((aa * t - b) * t + cc) * t + h[1] + 1e-10f, -.9999f, .9999f);
            }
            if (mode >= 5) {
                if (mode == 5)
                    for (int c = 0; c < 2; ++c) buf_[c][size_t(w_)] = y[c] * 1.3f + 1e-10f;
                else
                    for (int c = 0; c < 2; ++c) buf_[c][size_t(w_)] = std::clamp(x[0] - 1.2f * y[c] + 1e-10f, -1.f, 1.f);
                if (++w_ > 400) w_ = 0;
            }
            for (int c = 0; c < 2; ++c) { // the dry signal 2 samples later, as the reducer at full rate
                const float dry = dry_[c][1];
                dry_[c][1] = dry_[c][0];
                dry_[c][0] = lr[2 * i + c];
                lr[2 * i + c] = dry * (1 - mix) + y[c] * mix;
            }
        }
        shown_.store(float(ftol(cur_)), std::memory_order_relaxed);
    }

    std::string Status() const override
    {
        char b[48];
        std::snprintf(b, sizeof b, "%.0f Hz", shown_.load(std::memory_order_relaxed));
        return b;
    }

private:
    // the original's float -> integer: truncation through a 64-bit integer (its low 32 bits used
    // for the bit modes; a value beyond the 64-bit range gives the "integer indefinite" 0)
    static long long ftol(double v)
    {
        if (!(std::fabs(v) < 9.2e18)) return 0; // x87 indefinite: 0x8000000000000000, low bits 0
        return (long long)v;
    }
    int rate_ = 48000;
    double counter_ = 0, prevInt_ = -1, cur_ = 0;
    std::array<float, 4> hist_[2]{};
    std::array<float, 401> buf_[2]{};
    int w_ = 0;
    float dry_[2][2] = {};
    std::atomic<float> shown_{0};
};


} // namespace

std::unique_ptr<Effect> MakeSampleReducer() { return std::make_unique<SampleReducer>(); }

} // namespace daw
