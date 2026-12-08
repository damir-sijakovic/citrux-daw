// Pitch Shifter: the audio up / down by Pitch (+-24 semitones) and Fine (+-100 cents), the tempo kept.
//   Spectral (phase vocoder): each block of the sound to frequencies (FFT, Hann, 4x overlap), every
//     partial (a spectral peak and its bins) moved as a block to its new frequency, its phases kept
//     locked to the peak's (no phasiness), back to sound. Clean on chords,
//     pads and whole mixes; drum hits get a little soft. Quality = the block: Low 1024 / Normal 2048
//     / High 4096 samples (a longer block: cleaner lows, softer hits, more delay).
//   Delay-line: two read heads moving through a short delay (faster: up, slower: down), crossfaded
//     as each one jumps back. Quick and cheap, with a warble; Quality = the window 20 / 40 / 80 ms.
// Both have to hear some sound before they can shift it: the output is late by the shown delay. Mix
// keeps dry and shifted together (the dry part delayed as much).
#include "audio/Effects.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <string>
#include <vector>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kMaxN = 4096;

// radix-2 FFT with a precomputed twiddle table (size n, a power of two up to kMaxN)
class Fft {
public:
    void Init(int n)
    {
        if (n == n_) return;
        n_ = n;
        tw_.resize(size_t(n / 2));
        for (int k = 0; k < n / 2; ++k) tw_[size_t(k)] = std::polar(1.f, -2 * kPi * float(k) / float(n));
        rev_.resize(size_t(n));
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) r |= ((i >> b) & 1) << (bits - 1 - b);
            rev_[size_t(i)] = r;
        }
    }
    void Run(std::complex<float>* a, bool inverse) const
    {
        const int n = n_;
        for (int i = 0; i < n; ++i)
            if (i < rev_[size_t(i)]) std::swap(a[i], a[rev_[size_t(i)]]);
        for (int len = 2; len <= n; len <<= 1) {
            const int step = n / len;
            for (int i = 0; i < n; i += len)
                for (int k = 0; k < len / 2; ++k) {
                    std::complex<float> w = tw_[size_t(k * step)];
                    if (inverse) w = std::conj(w);
                    const std::complex<float> u = a[i + k], v = a[i + k + len / 2] * w;
                    a[i + k] = u + v;
                    a[i + k + len / 2] = u - v;
                }
        }
    }

private:
    int n_ = 0;
    std::vector<std::complex<float>> tw_;
    std::vector<int> rev_;
};

float wrapPi(float x)
{
    x = std::fmod(x + kPi, 2 * kPi);
    if (x < 0) x += 2 * kPi;
    return x - kPi;
}

class PitchShifter : public Effect {
public:
    enum { kPitch, kFine, kMode, kQuality, kMix, kCount };

    const char* TypeId() const override { return "pitchshift"; }
    const char* Name() const override { return "Pitch Shifter"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Pitch", K::Linear, -24, 24, 0, "st"},
            {"Fine", K::Linear, -100, 100, 0, "ct"},
            {"Mode", K::Choice, 0, 1, 0, "", {"Spectral", "Delay-line"}},
            {"Quality", K::Choice, 0, 2, 1, "", {"Low (short delay)", "Normal", "High (long delay)"}},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Octave up", {{kPitch, 12}, {kFine, 0}, {kMode, 0}, {kMix, 100}}},
            {"Octave down", {{kPitch, -12}, {kFine, 0}, {kMode, 0}, {kMix, 100}}},
            {"Sub octave layer", {{kPitch, -12}, {kFine, 0}, {kMode, 0}, {kMix, 40}}},
            {"Octave up layer", {{kPitch, 12}, {kFine, 0}, {kMode, 0}, {kMix, 35}}},
            {"Fifth up harmony", {{kPitch, 7}, {kFine, 0}, {kMode, 0}, {kMix, 45}}},
            {"Major third harmony", {{kPitch, 4}, {kFine, 0}, {kMode, 0}, {kMix, 45}}},
            {"Fourth down", {{kPitch, -5}, {kFine, 0}, {kMode, 0}, {kMix, 100}}},
            {"Doubler (detune)", {{kPitch, 0}, {kFine, -12}, {kMode, 1}, {kQuality, 0}, {kMix, 50}}},
            {"Chipmunk", {{kPitch, 9}, {kFine, 0}, {kMode, 1}, {kQuality, 0}, {kMix, 100}}},
            {"Monster", {{kPitch, -9}, {kFine, 0}, {kMode, 1}, {kQuality, 2}, {kMix, 100}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        char b[64];
        const float st = Get(kPitch) + Get(kFine) / 100;
        std::snprintf(b, sizeof b, "%+.2f st  %.0f ms", st, latency() * 1000.0 / rate_);
        return b;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        const int maxDelay = std::max(kMaxN, int(.08 * rate) + 8);
        dry_.assign(size_t(2 * (maxDelay + 1)), 0.f);
        dryLen_ = maxDelay + 1;
        dryW_ = 0;
        for (Chan& c : ch_) {
            c.in.assign(kMaxN, 0.f);
            c.out.assign(2 * kMaxN, 0.f);
            c.lastPhase.assign(kMaxN / 2 + 1, 0.f);
            c.sumPhase.assign(kMaxN / 2 + 1, 0.f);
            c.line.assign(size_t(int(.08 * rate) * 2 + 8), 0.f);
        }
        buf_.assign(kMaxN, {});
        mag_.assign(kMaxN / 2 + 1, 0.f);
        frq_.assign(kMaxN / 2 + 1, 0.f);
        ph_.assign(kMaxN / 2 + 1, 0.f);
        acc_.assign(kMaxN / 2 + 1, {});
        peaks_.reserve(kMaxN / 2);
        win_.assign(kMaxN, 0.f);
        mode_ = n_ = -1;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const int mode = std::clamp(int(Get(kMode)), 0, 1);
        const int q = std::clamp(int(Get(kQuality)), 0, 2);
        const int n = 1024 << q;
        if (mode != mode_ || n != n_) reset(mode, n);
        const float ratio = std::exp2((Get(kPitch) + Get(kFine) / 100.f) / 12.f);
        const float mix = Get(kMix) / 100.f;
        const int lat = latency();
        for (int i = 0; i < frames; ++i) {
            const float x[2] = {lr[2 * i], lr[2 * i + 1]};
            // the dry part, as late as the shifted one
            dry_[size_t(2 * dryW_)] = x[0];
            dry_[size_t(2 * dryW_ + 1)] = x[1];
            const int rd = (dryW_ - lat + dryLen_ * 2) % dryLen_;
            dryW_ = (dryW_ + 1) % dryLen_;
            float y[2];
            if (mode == 0) spectralStep(x, y, ratio);
            else delayStep(x, y, ratio);
            for (int c = 0; c < 2; ++c) lr[2 * i + c] = dry_[size_t(2 * rd + c)] * (1 - mix) + y[c] * mix;
        }
    }

private:
    struct Chan {
        std::vector<float> in, out;              // Spectral: the input block, the overlap-add output
        std::vector<float> lastPhase, sumPhase;  // per bin
        std::vector<float> line;                 // Delay-line
    };

    int latency() const
    {
        const int q = std::clamp(int(Get(kQuality)), 0, 2);
        if (int(Get(kMode)) == 1) return int(.02f * float(1 << q) * float(rate_) / 2); // half the window
        return 1024 << q; // (a sample comes out one block after it went in)
    }

    void reset(int mode, int n)
    {
        mode_ = mode;
        n_ = n;
        hop_ = n / 4;
        fft_.Init(n);
        for (int k = 0; k < n; ++k) win_[size_t(k)] = .5f - .5f * std::cos(2 * kPi * float(k) / float(n));
        for (Chan& c : ch_) {
            std::fill(c.in.begin(), c.in.end(), 0.f);
            std::fill(c.out.begin(), c.out.end(), 0.f);
            std::fill(c.lastPhase.begin(), c.lastPhase.end(), 0.f);
            std::fill(c.sumPhase.begin(), c.sumPhase.end(), 0.f);
            std::fill(c.line.begin(), c.line.end(), 0.f);
        }
        fill_ = n - hop_; // the first block once a hop has come in
        lineW_ = 0;
        phase_ = 0;
        std::fill(dry_.begin(), dry_.end(), 0.f);
    }

    // Spectral: collect a hop, then shift the last n samples; the output trails by n
    void spectralStep(const float* x, float* y, float ratio)
    {
        const int n = n_;
        for (int c = 0; c < 2; ++c) {
            ch_[c].in[size_t(fill_)] = x[c];
            y[c] = ch_[c].out[size_t(fill_ - (n - hop_))]; // (0 .. hop-1)
        }
        if (++fill_ < n) return;
        fill_ = n - hop_;
        for (int c = 0; c < 2; ++c) {
            frame(ch_[c], ratio);
            std::copy(ch_[c].in.begin() + hop_, ch_[c].in.begin() + n, ch_[c].in.begin()); // slide by a hop
        }
    }

    void frame(Chan& ch, float ratio)
    {
        const int n = n_, half = n / 2;
        const float expect = 2 * kPi * float(hop_) / float(n); // a bin's phase advance per hop
        for (int k = 0; k < n; ++k) buf_[size_t(k)] = {ch.in[size_t(k)] * win_[size_t(k)], 0.f};
        fft_.Run(buf_.data(), false);
        // analysis: each bin's magnitude and true frequency (in bins)
        for (int k = 0; k <= half; ++k) {
            const float m = std::abs(buf_[size_t(k)]), ph = std::arg(buf_[size_t(k)]);
            const float d = wrapPi(ph - ch.lastPhase[size_t(k)] - float(k) * expect);
            ch.lastPhase[size_t(k)] = ph;
            ph_[size_t(k)] = ph;
            mag_[size_t(k)] = m;
            frq_[size_t(k)] = float(k) + d / expect;
        }
        // the shift (peak shifting, phase locked): every partial (a peak and the bins around it, down to
        // the lowest bin between it and the next peak) moved as a block to ratio x its frequency; the
        // bins keep their phases relative to the peak, the peak's phase runs on at its new frequency
        float maxMag = 0;
        for (int k = 0; k <= half; ++k) maxMag = std::max(maxMag, mag_[size_t(k)]);
        peaks_.clear();
        for (int k = 1; k < half; ++k)
            if (mag_[size_t(k)] > mag_[size_t(k - 1)] && mag_[size_t(k)] >= mag_[size_t(k + 1)] && mag_[size_t(k)] > maxMag * 1e-5f) peaks_.push_back(k);
        std::fill(acc_.begin(), acc_.begin() + half + 1, std::complex<float>{});
        for (size_t pi = 0; pi < peaks_.size(); ++pi) {
            const int p = peaks_[pi];
            int lo = 0, hi = half; // the region: to the lowest bin between this peak and its neighbours
            if (pi > 0) { lo = peaks_[pi - 1]; for (int k = peaks_[pi - 1]; k < p; ++k) if (mag_[size_t(k)] < mag_[size_t(lo)]) lo = k; lo += 1; }
            if (pi + 1 < peaks_.size()) { hi = p; for (int k = p; k < peaks_[pi + 1]; ++k) if (mag_[size_t(k)] < mag_[size_t(hi)]) hi = k; }
            const float f = frq_[size_t(p)] * ratio;            // the partial's new frequency (bins)
            const int q = int(std::lround(f));
            if (q < 0 || q > half) continue;
            const int delta = q - p;
            // the peak's phase, run on a hop (no shift: the input's own, so it passes through unchanged)
            const float outPh = std::fabs(ratio - 1) < 1e-5f ? ph_[size_t(p)] : ch.sumPhase[size_t(q)] + f * expect;
            const float ref = ph_[size_t(p)];
            for (int k = lo; k <= hi; ++k) {
                const int j = k + delta;
                if (j < 0 || j > half) continue;
                acc_[size_t(j)] += std::polar(mag_[size_t(k)], outPh + ph_[size_t(k)] - ref);
            }
        }
        for (int k = 0; k <= half; ++k) {
            buf_[size_t(k)] = acc_[size_t(k)];
            ch.sumPhase[size_t(k)] = std::abs(acc_[size_t(k)]) > 0 ? std::arg(acc_[size_t(k)]) : ch.sumPhase[size_t(k)];
        }
        for (int k = half + 1; k < n; ++k) buf_[size_t(k)] = std::conj(buf_[size_t(n - k)]);
        fft_.Run(buf_.data(), true);
        // overlap-add (Hann in and out at 4x overlap: a sum of 1.5)
        const float g = 1.f / (float(n) * 1.5f);
        std::copy(ch.out.begin() + hop_, ch.out.begin() + 2 * n, ch.out.begin());
        std::fill(ch.out.begin() + 2 * n - hop_, ch.out.begin() + 2 * n, 0.f);
        for (int k = 0; k < n; ++k) ch.out[size_t(k)] += buf_[size_t(k)].real() * win_[size_t(k)] * g;
    }

    // Delay-line: two heads half a window apart, each moving through the window and faded at its jump
    void delayStep(const float* x, float* y, float ratio)
    {
        const int q = std::clamp(int(Get(kQuality)), 0, 2);
        const float win = .02f * float(1 << q) * float(rate_); // samples
        const int len = int(ch_[0].line.size());
        for (int c = 0; c < 2; ++c) ch_[c].line[size_t(lineW_)] = x[c];
        phase_ += (1.f - ratio) / win; // the delay grows (down) or shrinks (up)
        phase_ -= std::floor(phase_);
        for (int c = 0; c < 2; ++c) {
            float s = 0;
            for (int h = 0; h < 2; ++h) {
                float p = phase_ + .5f * float(h);
                p -= std::floor(p);
                const float d = 1.f + p * win;               // delay of this head
                float rp = float(lineW_) - d;
                while (rp < 0) rp += float(len);
                const int i0 = int(rp);
                const float fr = rp - float(i0);
                const float a = ch_[c].line[size_t(i0 % len)], b = ch_[c].line[size_t((i0 + 1) % len)];
                s += (a + (b - a) * fr) * std::sin(kPi * p); // faded out where it jumps (p = 0 / 1)
            }
            y[c] = s; // (sine fades half a window apart: their powers add to one)
        }
        lineW_ = (lineW_ + 1) % len;
    }

    int rate_ = 48000, mode_ = -1, n_ = -1, hop_ = 512, fill_ = 0, lineW_ = 0;
    float phase_ = 0;
    Fft fft_;
    Chan ch_[2];
    std::vector<std::complex<float>> buf_;
    std::vector<float> mag_, frq_, ph_, win_;
    std::vector<std::complex<float>> acc_;
    std::vector<int> peaks_;
    std::vector<float> dry_;
    int dryLen_ = 1, dryW_ = 0;
};

} // namespace

std::unique_ptr<Effect> MakePitchShifter() { return std::make_unique<PitchShifter>(); }

} // namespace daw
