// The spectral effects: Spectral Freeze, Smear, Robot, Whisper and Gate. They share one engine
// (SpectralFx): the sound in overlapping blocks (Hann, 4x overlap) to frequencies (FFT), each
// effect changes the spectrum, back to sound (overlap-add). The block: Quality Low 1024 / Normal
// 2048 / High 4096 samples (longer: finer in frequency, softer in time); the output is one block
// late (21 / 43 / 85 ms at 48 kHz); Mix blends the dry sound, delayed as much, so they stay in sync.
// Each effect sees every band's level, phase and true frequency (from the phase change between
// blocks) and writes the bands it wants.
#include "audio/Effects.h"
#include "audio/SpectralFft.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kMaxN = 4096;

class SpectralFx : public Effect {
public:
    void Prepare(int rate) override
    {
        rate_ = rate;
        dry_.assign(size_t(2 * (kMaxN + 1)), 0.f);
        for (Chan& c : ch_) {
            c.in.assign(kMaxN, 0.f);
            c.out.assign(2 * kMaxN, 0.f);
            c.lastPhase.assign(kMaxN / 2 + 1, 0.f);
        }
        buf_.assign(kMaxN, {});
        mag_.assign(kMaxN / 2 + 1, 0.f);
        ph_.assign(kMaxN / 2 + 1, 0.f);
        frq_.assign(kMaxN / 2 + 1, 0.f);
        win_.assign(kMaxN, 0.f);
        n_ = -1;
        OnPrepare();
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const int n = BlockSize();
        if (n != n_) reset(n);
        const float mix = MixAmount();
        for (int i = 0; i < frames; ++i) {
            const float x[2] = {lr[2 * i], lr[2 * i + 1]};
            dry_[size_t(2 * dryW_)] = x[0];
            dry_[size_t(2 * dryW_ + 1)] = x[1];
            const int rd = (dryW_ - n + 2 * (kMaxN + 1)) % (kMaxN + 1); // n samples ago
            dryW_ = (dryW_ + 1) % (kMaxN + 1);
            float y[2];
            for (int c = 0; c < 2; ++c) {
                ch_[c].in[size_t(fill_)] = x[c];
                y[c] = ch_[c].out[size_t(fill_ - (n - hop_))];
            }
            if (++fill_ >= n) {
                fill_ = n - hop_;
                BeginFrame();
                for (int c = 0; c < 2; ++c) {
                    frame(c);
                    std::copy(ch_[c].in.begin() + hop_, ch_[c].in.begin() + n, ch_[c].in.begin());
                }
            }
            for (int c = 0; c < 2; ++c) lr[2 * i + c] = dry_[size_t(2 * rd + c)] * (1 - mix) + y[c] * mix;
        }
    }

protected:
    // what a frame's spectrum looks like to an effect (one channel): bands 0..half
    struct Frame {
        int ch, n, half;
        float expect;      // a band's phase advance per hop at its centre frequency
        const float* mag;  // levels
        const float* ph;   // phases
        const float* frq;  // true frequencies, in bands (k + the deviation)
        std::complex<float>* out; // write the new spectrum here (0..half)
    };
    virtual int BlockSize() const = 0;
    virtual float MixAmount() const = 0;
    virtual void Spectrum(Frame& f) = 0;
    virtual void OnPrepare() {}
    virtual void OnReset() {} // the block size changed: state per band starts again
    virtual void BeginFrame() {} // once per hop, before the two channels
    float Rnd() { seed_ = seed_ * 1664525u + 1013904223u; return float(seed_ >> 8) / 16777216.f; } // 0..1
    int Rate() const { return rate_; }
    int Hop() const { return hop_; }
    std::string DelayText() const
    {
        char b[24];
        std::snprintf(b, sizeof b, "%.0f ms", double(BlockSize()) * 1000.0 / rate_);
        return b;
    }
    static int QualityBlock(float q) { return 1024 << std::clamp(int(q), 0, 2); }

private:
    struct Chan {
        std::vector<float> in, out, lastPhase;
    };

    void reset(int n)
    {
        n_ = n;
        hop_ = n / 4;
        fft_.Init(n);
        for (int k = 0; k < n; ++k) win_[size_t(k)] = .5f - .5f * std::cos(2 * kPi * float(k) / float(n));
        for (Chan& c : ch_) {
            std::fill(c.in.begin(), c.in.end(), 0.f);
            std::fill(c.out.begin(), c.out.end(), 0.f);
            std::fill(c.lastPhase.begin(), c.lastPhase.end(), 0.f);
        }
        std::fill(dry_.begin(), dry_.end(), 0.f);
        fill_ = n - hop_;
        OnReset();
    }

    void frame(int c)
    {
        Chan& ch = ch_[c];
        const int n = n_, half = n / 2;
        const float expect = 2 * kPi * float(hop_) / float(n);
        for (int k = 0; k < n; ++k) buf_[size_t(k)] = {ch.in[size_t(k)] * win_[size_t(k)], 0.f};
        fft_.Run(buf_.data(), false);
        for (int k = 0; k <= half; ++k) {
            const float m = std::abs(buf_[size_t(k)]), p = std::arg(buf_[size_t(k)]);
            const float d = WrapPi(p - ch.lastPhase[size_t(k)] - float(k) * expect);
            ch.lastPhase[size_t(k)] = p;
            mag_[size_t(k)] = m;
            ph_[size_t(k)] = p;
            frq_[size_t(k)] = float(k) + d / expect;
        }
        Frame f{c, n, half, expect, mag_.data(), ph_.data(), frq_.data(), buf_.data()};
        Spectrum(f); // writes buf_[0..half]
        buf_[0] = {buf_[0].real(), 0.f};
        buf_[size_t(half)] = {buf_[size_t(half)].real(), 0.f};
        for (int k = half + 1; k < n; ++k) buf_[size_t(k)] = std::conj(buf_[size_t(n - k)]);
        fft_.Run(buf_.data(), true);
        const float g = 1.f / (float(n) * 1.5f); // Hann in and out at 4x overlap: a sum of 1.5
        std::copy(ch.out.begin() + hop_, ch.out.begin() + 2 * n, ch.out.begin());
        std::fill(ch.out.begin() + 2 * n - hop_, ch.out.begin() + 2 * n, 0.f);
        for (int k = 0; k < n; ++k) ch.out[size_t(k)] += buf_[size_t(k)].real() * win_[size_t(k)] * g;
    }

    int rate_ = 48000, n_ = -1, hop_ = 512, fill_ = 0, dryW_ = 0;
    uint32_t seed_ = 0x2545f491u;
    SpectralFft fft_;
    Chan ch_[2];
    std::vector<std::complex<float>> buf_;
    std::vector<float> mag_, ph_, frq_, win_, dry_;
};

using K = ParamInfo::Kind;
const ParamInfo kQuality = {"Quality", K::Choice, 0, 2, 1, "", {"Low (21 ms)", "Normal (43 ms)", "High (85 ms)"}};

/* ------------------------------------------------------------ Spectral Freeze */

// Freeze on: the sound of that moment held for ever (each band at its level and frequency, its
// phase running on), faded in over Fade; Blur jitters the phases (a smoother, airier drone) and
// lets the levels shimmer. Freeze off: the frozen sound fades out, the input plays through.
class SpectralFreeze : public SpectralFx {
public:
    enum { kFreeze, kFade, kBlur, kMix, kQual, kCount };
    const char* TypeId() const override { return "sfreeze"; }
    const char* Name() const override { return "Spectral Freeze"; }
    const std::vector<ParamInfo>& Params() const override
    {
        static const std::vector<ParamInfo> ps = {
            {"Freeze", K::Toggle, 0, 1, 0},
            {"Fade", K::Log, 1, 5000, 150, "ms"},
            {"Blur", K::Linear, 0, 100, 20, "%"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            kQuality,
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Instant hold", {{kFade, 5}, {kBlur, 0}, {kMix, 100}}},
            {"Soft drone", {{kFade, 400}, {kBlur, 40}, {kMix, 100}, {kQual, 2}}},
            {"Airy pad", {{kFade, 1200}, {kBlur, 80}, {kMix, 100}, {kQual, 2}}},
            {"Drone under the dry", {{kFade, 600}, {kBlur, 30}, {kMix, 50}, {kQual, 2}}},
        };
        return pr;
    }
    std::string Status() const override { return std::string(Get(kFreeze) >= .5f ? "FROZEN  " : "live  ") + DelayText(); }

protected:
    int BlockSize() const override { return QualityBlock(Get(kQual)); }
    float MixAmount() const override { return Get(kMix) / 100.f; }
    void OnPrepare() override { OnReset(); }
    void OnReset() override
    {
        for (int c = 0; c < 2; ++c) {
            hold_[c].assign(kMaxN / 2 + 1, 0.f);
            hfrq_[c].assign(kMaxN / 2 + 1, 0.f);
            run_[c].assign(kMaxN / 2 + 1, 0.f);
            drift_[c].assign(kMaxN / 2 + 1, 0.f);
        }
        amount_ = 0;
        frozen_ = false;
    }
    void BeginFrame() override
    {
        const bool on = Get(kFreeze) >= .5f;
        captureNow_ = on && !frozen_;
        frozen_ = on;
        const float step = float(Hop()) / (std::max(1.f, Get(kFade)) / 1000.f * float(Rate()));
        amount_ = std::clamp(amount_ + (on ? step : -step), 0.f, 1.f);
    }
    void Spectrum(Frame& f) override
    {
        auto& hold = hold_[f.ch];
        auto& hf = hfrq_[f.ch];
        auto& run = run_[f.ch];
        if (captureNow_) // this block is the one held
            for (int k = 0; k <= f.half; ++k) {
                hold[size_t(k)] = f.mag[k];
                hf[size_t(k)] = f.frq[k];
                run[size_t(k)] = f.ph[k];
            }
        const float blur = Get(kBlur) / 100.f;
        for (int k = 0; k <= f.half; ++k) {
            const std::complex<float> live = std::polar(f.mag[k], f.ph[k]);
            if (amount_ <= 0) { f.out[k] = live; continue; }
            // Blur: each band's frequency wanders a little (a slow random walk: a living drone, no level loss)
            float& dr = drift_[f.ch][size_t(k)];
            dr = std::clamp(dr + blur * .02f * (Rnd() * 2 - 1), -blur * .25f, blur * .25f);
            run[size_t(k)] = WrapPi(run[size_t(k)] + (hf[size_t(k)] + dr) * f.expect);
            const float m = hold[size_t(k)];
            f.out[k] = live * (1 - amount_) + std::polar(m, run[size_t(k)]) * amount_;
        }
    }

private:
    std::vector<float> hold_[2], hfrq_[2], run_[2], drift_[2];
    float amount_ = 0;
    bool frozen_ = false, captureNow_ = false;
};

/* ------------------------------------------------------------ Spectral Smear */

// Every band's level drags out over Time (a rise follows Attack): the sound turns into a wash that
// lingers after it, half reverb, half dream; the bands keep running at their own frequencies.
class SpectralSmear : public SpectralFx {
public:
    enum { kTime, kAttack, kMix, kQual, kCount };
    const char* TypeId() const override { return "ssmear"; }
    const char* Name() const override { return "Spectral Smear"; }
    const std::vector<ParamInfo>& Params() const override
    {
        static const std::vector<ParamInfo> ps = {
            {"Time", K::Log, 20, 20000, 1500, "ms"},
            {"Attack", K::Log, 1, 5000, 10, "ms"},
            {"Mix", K::Linear, 0, 100, 60, "%"},
            kQuality,
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Short blur", {{kTime, 300}, {kAttack, 5}, {kMix, 50}}},
            {"Dream wash", {{kTime, 3000}, {kAttack, 40}, {kMix, 60}, {kQual, 2}}},
            {"Endless haze", {{kTime, 15000}, {kAttack, 200}, {kMix, 70}, {kQual, 2}}},
            {"Swell in", {{kTime, 2000}, {kAttack, 1500}, {kMix, 100}, {kQual, 2}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        char b[48];
        std::snprintf(b, sizeof b, "%.1f s  %s", Get(kTime) / 1000.f, DelayText().c_str());
        return b;
    }

protected:
    int BlockSize() const override { return QualityBlock(Get(kQual)); }
    float MixAmount() const override { return Get(kMix) / 100.f; }
    void OnPrepare() override { OnReset(); }
    void OnReset() override
    {
        for (int c = 0; c < 2; ++c) { lvl_[c].assign(kMaxN / 2 + 1, 0.f); run_[c].assign(kMaxN / 2 + 1, 0.f); frq_[c].assign(kMaxN / 2 + 1, 0.f); }
    }
    void Spectrum(Frame& f) override
    {
        const float hopSec = float(Hop()) / float(Rate());
        const float fall = std::exp(-hopSec / (Get(kTime) / 1000.f * .25f)); // (to -35 dB or so over Time)
        const float rise = 1.f - std::exp(-hopSec / (Get(kAttack) / 1000.f));
        auto& lvl = lvl_[f.ch];
        auto& run = run_[f.ch];
        for (int k = 0; k <= f.half; ++k) {
            float& l = lvl[size_t(k)];
            const float m = f.mag[k];
            l = m > l ? l + (m - l) * rise : std::max(m, l * fall);
            // the phase: the input's while it is the louder part, else running on at the frequency it had then
            if (m >= l * .9f) { run[size_t(k)] = f.ph[k]; frq_[f.ch][size_t(k)] = f.frq[k]; }
            else run[size_t(k)] = WrapPi(run[size_t(k)] + frq_[f.ch][size_t(k)] * f.expect);
            f.out[k] = std::polar(l, run[size_t(k)]);
        }
    }

private:
    std::vector<float> lvl_[2], run_[2], frq_[2];
};

/* ------------------------------------------------------------ Spectral Robot */

// Every block starts its bands at phase zero: whatever goes in comes out at one buzzing pitch (the
// block rate), words and timbre kept: the classic robot voice. Voice: Low / Mid / High.
class SpectralRobot : public SpectralFx {
public:
    enum { kVoice, kMix, kCount };
    const char* TypeId() const override { return "srobot"; }
    const char* Name() const override { return "Spectral Robot"; }
    const std::vector<ParamInfo>& Params() const override
    {
        static const std::vector<ParamInfo> ps = {
            {"Voice", K::Choice, 0, 2, 1, "", {"High (188 Hz)", "Mid (94 Hz)", "Low (47 Hz)"}},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Robot", {{kVoice, 1}, {kMix, 100}}},
            {"Tiny robot", {{kVoice, 0}, {kMix, 100}}},
            {"Giant robot", {{kVoice, 2}, {kMix, 100}}},
            {"Half human", {{kVoice, 1}, {kMix, 50}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        char b[48];
        std::snprintf(b, sizeof b, "%.0f Hz  %s", double(Rate()) / (BlockSize() / 4), DelayText().c_str());
        return b;
    }

protected:
    int BlockSize() const override { return QualityBlock(Get(kVoice)); }
    float MixAmount() const override { return Get(kMix) / 100.f; }
    void Spectrum(Frame& f) override
    {
        for (int k = 0; k <= f.half; ++k) f.out[k] = {f.mag[k], 0.f};
    }
};

/* ------------------------------------------------------------ Spectral Whisper */

// The bands' phases scrambled: the sound becomes breathy noise in its own shape (a whispered
// voice, a ghostly synth); Amount: how much (the rest keeps its own phases).
class SpectralWhisper : public SpectralFx {
public:
    enum { kAmount, kMix, kQual, kCount };
    const char* TypeId() const override { return "swhisper"; }
    const char* Name() const override { return "Spectral Whisper"; }
    const std::vector<ParamInfo>& Params() const override
    {
        static const std::vector<ParamInfo> ps = {
            {"Amount", K::Linear, 0, 100, 100, "%"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Quality", K::Choice, 0, 2, 0, "", {"Low (21 ms)", "Normal (43 ms)", "High (85 ms)"}},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Whisper", {{kAmount, 100}, {kMix, 100}, {kQual, 0}}},
            {"Breathy", {{kAmount, 45}, {kMix, 100}, {kQual, 0}}},
            {"Ghost", {{kAmount, 100}, {kMix, 100}, {kQual, 2}}},
            {"Air layer", {{kAmount, 100}, {kMix, 35}, {kQual, 0}}},
        };
        return pr;
    }
    std::string Status() const override { return DelayText(); }

protected:
    int BlockSize() const override { return QualityBlock(Get(kQual)); }
    float MixAmount() const override { return Get(kMix) / 100.f; }
    void Spectrum(Frame& f) override
    {
        const float a = Get(kAmount) / 100.f;
        const float g = std::pow(2.14f, a); // scrambled phases add up incoherently (-6.6 dB at 100 %): made up
        for (int k = 0; k <= f.half; ++k) f.out[k] = std::polar(f.mag[k] * g, f.ph[k] + a * (Rnd() * 2 - 1) * kPi);
    }
};

/* ------------------------------------------------------------ Spectral Gate */

// Keeps only the bands within Range dB of the block's loudest (the rest silenced, over a Soft
// knee): thin, whistly, underwater; little Range takes the hiss out. Invert keeps the quiet ones
// instead: the noise, breath and room under a sound.
class SpectralGate : public SpectralFx {
public:
    enum { kRange, kSoft, kInvert, kMix, kQual, kCount };
    const char* TypeId() const override { return "sgate"; }
    const char* Name() const override { return "Spectral Gate"; }
    const std::vector<ParamInfo>& Params() const override
    {
        static const std::vector<ParamInfo> ps = {
            {"Range", K::Linear, 1, 90, 30, "dB"},
            {"Soft", K::Linear, 0, 24, 6, "dB"},
            {"Invert", K::Toggle, 0, 1, 0},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            kQuality,
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Clean up hiss", {{kRange, 60}, {kSoft, 12}, {kInvert, 0}, {kMix, 100}}},
            {"Whistle tones", {{kRange, 18}, {kSoft, 3}, {kInvert, 0}, {kMix, 100}, {kQual, 2}}},
            {"Underwater", {{kRange, 10}, {kSoft, 2}, {kInvert, 0}, {kMix, 100}, {kQual, 2}}},
            {"Only the noise", {{kRange, 30}, {kSoft, 6}, {kInvert, 1}, {kMix, 100}}},
            {"Breath layer", {{kRange, 24}, {kSoft, 6}, {kInvert, 1}, {kMix, 40}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        char b[48];
        std::snprintf(b, sizeof b, "%s%.0f dB  %s", Get(kInvert) >= .5f ? "below " : "top ", Get(kRange), DelayText().c_str());
        return b;
    }

protected:
    int BlockSize() const override { return QualityBlock(Get(kQual)); }
    float MixAmount() const override { return Get(kMix) / 100.f; }
    void Spectrum(Frame& f) override
    {
        float peak = 1e-12f;
        for (int k = 0; k <= f.half; ++k) peak = std::max(peak, f.mag[k]);
        const float range = Get(kRange), soft = std::max(.01f, Get(kSoft));
        const bool inv = Get(kInvert) >= .5f;
        for (int k = 0; k <= f.half; ++k) {
            const float below = 20.f * std::log10(peak / std::max(f.mag[k], 1e-12f)); // dB under the loudest
            float keep = std::clamp((range + soft / 2 - below) / soft, 0.f, 1.f);       // 1 within Range, 0 under it
            if (inv) keep = 1 - keep;
            f.out[k] = std::polar(f.mag[k] * keep, f.ph[k]);
        }
    }
};

} // namespace

std::unique_ptr<Effect> MakeSpectralFreeze() { return std::make_unique<SpectralFreeze>(); }
std::unique_ptr<Effect> MakeSpectralSmear() { return std::make_unique<SpectralSmear>(); }
std::unique_ptr<Effect> MakeSpectralRobot() { return std::make_unique<SpectralRobot>(); }
std::unique_ptr<Effect> MakeSpectralWhisper() { return std::make_unique<SpectralWhisper>(); }
std::unique_ptr<Effect> MakeSpectralGate() { return std::make_unique<SpectralGate>(); }

} // namespace daw
