// Shimmer: a lush reverb with a pitch shifter inside its feedback: every pass round the tail comes
// back an octave (or a fifth ...) higher, so the tail rises and shines like a choir of glass.
//   The reverb: pre-delay, four allpass diffusers per side, then eight delay lines mixed into each
//   other (a Hadamard feedback network), each damped (Tone: a high cut) and slowly modulated (Mod:
//   no metallic ringing); Decay is the time to fall 60 dB; Size scales the lines (room .. cathedral).
//   The shimmer: the tail, pitched by Pitch (two crossfading read heads in a short delay), cleaned
//   of lows (Low cut: no mud as it builds) and fed back in by Shimmer. The pitched path is kept
//   below the level where it would grow by itself (a soft limit on top), so even long settings
//   die away. Width, Mix (dry / wet). No delay on the dry sound.
#include "audio/Effects.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kLines = 8;
const float kLineMs[kLines] = {29.7f, 37.1f, 41.1f, 43.7f, 53.3f, 59.9f, 67.7f, 73.1f}; // (no common factors: no flutter)
const float kDiffMs[4] = {4.7f, 3.6f, 12.7f, 9.3f};

struct Delay { // a circular buffer read at a fractional delay
    std::vector<float> b;
    int w = 0;
    void init(int n) { b.assign(size_t(std::max(4, n)), 0.f); w = 0; }
    void push(float x) { b[size_t(w)] = x; w = (w + 1) % int(b.size()); }
    float read(float d) const // d samples ago (1 .. size-2)
    {
        float rp = float(w) - d;
        const float n = float(b.size());
        while (rp < 0) rp += n;
        const int i0 = int(rp);
        const float fr = rp - float(i0);
        const float a = b[size_t(i0 % int(b.size()))], c = b[size_t((i0 + 1) % int(b.size()))];
        return a + (c - a) * fr;
    }
};

struct Allpass { // Schroeder allpass (diffusion)
    Delay d;
    int len = 1;
    float run(float x, float g = .7f)
    {
        const float z = d.read(float(len));
        const float y = -g * x + z;
        d.push(x + g * y);
        return y;
    }
};

class Shimmer : public Effect {
public:
    enum { kMix, kDecay, kSize, kShimmer, kPitch, kTone, kLowCut, kPreDelay, kMod, kWidth, kCount };

    const char* TypeId() const override { return "shimmer"; }
    const char* Name() const override { return "Shimmer"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Mix", K::Linear, 0, 100, 35, "%"},
            {"Decay", K::Log, .3f, 30, 6, "s"},
            {"Size", K::Linear, 0, 100, 70, "%"},
            {"Shimmer", K::Linear, 0, 100, 50, "%"},
            {"Pitch", K::Choice, 0, 5, 0, "", {"+12 (octave)", "+7 (fifth)", "+5 (fourth)", "+24 (two octaves)", "-12 (octave down)", "+19 (octave + fifth)"}},
            {"Tone", K::Log, 1000, 18000, 9000, "Hz"},
            {"Low cut", K::Log, 20, 2000, 250, "Hz"},
            {"Pre-delay", K::Linear, 0, 250, 20, "ms"},
            {"Mod", K::Linear, 0, 100, 40, "%"},
            {"Width", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Classic shimmer", {}},
            {"Heavenly pad", {{kMix, 45}, {kDecay, 12}, {kSize, 90}, {kShimmer, 70}, {kTone, 11000}}},
            {"Subtle sparkle", {{kMix, 20}, {kDecay, 3}, {kSize, 55}, {kShimmer, 30}}},
            {"Fifths cathedral", {{kMix, 40}, {kDecay, 10}, {kSize, 100}, {kShimmer, 55}, {kPitch, 1}}},
            {"Infinite ascent", {{kMix, 50}, {kDecay, 30}, {kSize, 100}, {kShimmer, 90}, {kTone, 12000}, {kLowCut, 400}}},
            {"Dark descent", {{kMix, 40}, {kDecay, 9}, {kSize, 85}, {kShimmer, 60}, {kPitch, 4}, {kTone, 5000}, {kLowCut, 60}}},
            {"Plain hall (no shimmer)", {{kMix, 30}, {kDecay, 4}, {kSize, 80}, {kShimmer, 0}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        static const char* const p[] = {"+12", "+7", "+5", "+24", "-12", "+19"};
        char b[48];
        std::snprintf(b, sizeof b, "%.1f s  %s  %.0f%%", Get(kDecay), p[std::clamp(int(Get(kPitch)), 0, 5)], Get(kShimmer));
        return b;
    }
    void Prepare(int rate) override
    {
        sr_ = float(rate);
        const float maxScale = 1.6f;
        for (int i = 0; i < kLines; ++i) {
            line_[i].init(int(kLineMs[i] / 1000.f * sr_ * maxScale) + 64);
            damp_[i] = 0;
            lfo_[i] = float(i) * .79f;
        }
        for (int c = 0; c < 2; ++c) {
            for (int k = 0; k < 4; ++k) {
                diff_[c][k].len = int(kDiffMs[k] / 1000.f * sr_ * (c ? 1.07f : 1.f));
                diff_[c][k].d.init(diff_[c][k].len + 4);
            }
            pre_[c].init(int(.26f * sr_) + 4);
            shift_[c].init(int(.2f * sr_));
            hp_[c] = shimOut_[c] = 0;
        }
        phase_ = 0;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const float mix = Get(kMix) / 100.f;
        const float scale = .5f + 1.1f * Get(kSize) / 100.f;
        const float rt60 = std::max(.1f, Get(kDecay));
        float len[kLines], gain[kLines];
        for (int i = 0; i < kLines; ++i) {
            len[i] = kLineMs[i] / 1000.f * sr_ * scale;
            gain[i] = std::pow(10.f, -3.f * len[i] / (rt60 * sr_)); // -60 dB over Decay
        }
        // the pitched feedback adds energy each pass: take a little from the lines so the tail always dies away
        {
            const float sN = Get(kShimmer) / 100.f;
            for (int i = 0; i < kLines; ++i) gain[i] *= 1.f - .012f * sN * sN;
        }
        const float dampK = 1.f - std::exp(-2 * kPi * Get(kTone) / sr_);
        const float hpK = 1.f - std::exp(-2 * kPi * Get(kLowCut) / sr_);
        // the shimmer feedback: kept under the level where the pitched path would grow on its own
        const float shimN = Get(kShimmer) / 100.f;
        const float shim = shimN * 1.8f;
        static const float kRatio[] = {2.f, 1.4983f, 1.3348f, 4.f, .5f, 2.9966f};
        const float ratio = kRatio[std::clamp(int(Get(kPitch)), 0, 5)];
        const float win = .06f * sr_; // the shifter's window (samples)
        const float pre = Get(kPreDelay) / 1000.f * sr_ + 1;
        const float modDepth = Get(kMod) / 100.f * .0012f * sr_; // up to 1.2 ms
        const float width = Get(kWidth) / 100.f;
        for (int s = 0; s < frames; ++s) {
            const float inL = lr[2 * s], inR = lr[2 * s + 1];
            // pre-delay, diffusion
            pre_[0].push(inL);
            pre_[1].push(inR);
            float d[2] = {pre_[0].read(pre), pre_[1].read(pre)};
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < 4; ++k) d[c] = diff_[c][k].run(d[c]);
            // the lines' outputs (modulated reads), damped
            float x[kLines];
            for (int i = 0; i < kLines; ++i) {
                lfo_[i] += 2 * kPi * (.11f + .07f * float(i)) / sr_;
                if (lfo_[i] > 2 * kPi) lfo_[i] -= 2 * kPi;
                const float o = line_[i].read(len[i] + modDepth * (1 + std::sin(lfo_[i])) * .5f + 2);
                damp_[i] += (o - damp_[i]) * dampK;
                x[i] = damp_[i];
            }
            // wet out: the lines in two sets (L / R), then the shimmer from them
            float wl = 0, wr = 0;
            for (int i = 0; i < kLines; ++i) (i & 1 ? wr : wl) += x[i] * (i & 2 ? -1.f : 1.f);
            wl *= .35f;
            wr *= .35f;
            float sh[2] = {0, 0};
            if (shim > 0) {
                phase_ += (1.f - ratio) / win;
                phase_ -= std::floor(phase_);
                const float w[2] = {wl, wr};
                for (int c = 0; c < 2; ++c) {
                    shift_[c].push(w[c]);
                    float y = 0;
                    for (int h = 0; h < 2; ++h) {
                        float p = phase_ + .5f * float(h);
                        p -= std::floor(p);
                        y += shift_[c].read(1.f + p * win) * std::sin(kPi * p); // two heads, sine-faded where they jump
                    }
                    hp_[c] += (y - hp_[c]) * hpK; // Low cut
                    y -= hp_[c];
                    sh[c] = std::tanh(y * shim * 1.5f) / 1.5f; // (a soft ceiling)
                }
            }
            // feedback: the Hadamard mix of the lines (energy kept), each line's decay; in: the input + the shimmer
            float m[kLines];
            for (int i = 0; i < kLines; ++i) m[i] = x[i];
            for (int h = 1; h < kLines; h <<= 1)
                for (int i = 0; i < kLines; i += 2 * h)
                    for (int j = i; j < i + h; ++j) { const float a = m[j], b = m[j + h]; m[j] = a + b; m[j + h] = a - b; }
            const float norm = 1.f / std::sqrt(float(kLines));
            for (int i = 0; i < kLines; ++i) {
                const float feed = (i < kLines / 2 ? d[0] + sh[0] : d[1] + sh[1]) * (i & 1 ? -.5f : .5f);
                line_[i].push(m[i] * norm * gain[i] + feed);
            }
            // width (mid / side), mix
            const float mid = .5f * (wl + wr), side = .5f * (wl - wr) * width;
            lr[2 * s] = inL * (1 - mix) + (mid + side) * mix * 1.4f;
            lr[2 * s + 1] = inR * (1 - mix) + (mid - side) * mix * 1.4f;
        }
    }

private:
    float sr_ = 48000;
    Delay line_[kLines], pre_[2], shift_[2];
    Allpass diff_[2][4];
    float damp_[kLines] = {}, lfo_[kLines] = {};
    float hp_[2] = {}, shimOut_[2] = {};
    float phase_ = 0;
};

} // namespace

std::unique_ptr<Effect> MakeShimmer() { return std::make_unique<Shimmer>(); }

} // namespace daw
