// Spectral Bender (split out of Effects.cpp; registered there in EffectTypes).
#include "audio/Effects.h"
#include "audio/FxUtil.h"
#include "NoteNames.h"
#include "ui/Fft.h"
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

/* ------------------------------------------------------------ spectral bender */

// Bends a sound between pure tones and pure noise in the frequency domain, after the idea of
// Anarchy Sound Software's Convoluter (2003; our own implementation). The signal is cut into
// overlapping frames (2048-point FFT, 1024 bands, 4x overlap); each frame's magnitude spectrum is
// convolved with a bell-shaped kernel Width bands wide (the "spectral convolution matrix").
// Depth + blends toward that smoothed spectrum and scrambles the phases (pure noise with the
// input's spectral envelope at +100 %); Depth - does the inverse: bands that stand above the
// smoothed spectrum are raised, the rest pushed down (the sound collapses toward its strongest
// sine-like peaks). Each frame keeps its energy. Latency: one frame (2048 samples); Mix delays
// the dry signal to match.
class SpectralBender : public Effect {
public:
    enum { kDepth, kWidth, kMix, kCount };
    static constexpr int kN = 2048, kHop = kN / 4, kBins = kN / 2;

    const char* TypeId() const override { return "spectral"; }
    const char* Name() const override { return "Spectral Bender"; }
    const char* ViewTag() const override { return "fxspectral"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Depth", K::Linear, -100, 100, 50, "%"},
            {"Width", K::Log, 1, 1000, 64, "bands"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Half noise", {}},
            {"Pure noise", {{kDepth, 100}, {kWidth, 16}}},
            {"Breathy", {{kDepth, 40}, {kWidth, 8}}},
            {"Smeared", {{kDepth, 75}, {kWidth, 400}}},
            {"Whistle tones", {{kDepth, -80}, {kWidth, 32}}},
            {"Pure sines", {{kDepth, -100}, {kWidth, 128}}},
            {"Metallic", {{kDepth, -60}, {kWidth, 6}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (Chan& c : ch_) {
            c.in.assign(kN, 0.f);
            c.out.assign(kN, 0.f);
            c.hop.assign(kHop, 0.f);
            c.ready.assign(kHop, 0.f);
            c.dry.assign(kN, 0.f); // the frames' latency: kN samples
            c.k = 0;
            c.dp = 0;
        }
        win_.resize(kN);
        X_.assign(kN, {});      // scratch, so the audio thread never allocates
        conv_.assign(kN, {});
        kSpec_.assign(kN, {});
        m_.assign(kBins + 1, 0.f);
        sm_.assign(kBins + 1, 0.f);
        M_.assign(kBins + 1, 0.f);
        ones_.assign(kBins + 1, 1.f);
        norm_.assign(kBins + 1, 1.f);
        for (int i = 0; i < kN; ++i) win_[size_t(i)] = float(std::sqrt(.5 - .5 * std::cos(2 * M_PI * i / kN))); // sqrt-Hann, periodic
        width_ = -1;
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        const float mix = Get(kMix) / 100.f;
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) {
                Chan& s = ch_[c];
                const float x = lr[2 * i + c];
                s.hop[size_t(s.k)] = x;
                const float y = s.ready[size_t(s.k)];
                // the dry signal, as late as the frames
                const float dry = s.dry[size_t(s.dp)];
                s.dry[size_t(s.dp)] = x;
                s.dp = (s.dp + 1) % int(s.dry.size());
                lr[2 * i + c] = dry * (1 - mix) + y * mix;
                if (++s.k == kHop) {
                    s.k = 0;
                    frame(s);
                }
            }
    }

    // the kernel the view draws: kBins values, peak 1 (UI thread; recomputed from the parameters)
    static void Kernel(float width, std::vector<float>& out)
    {
        out.assign(kBins, 0.f);
        const int half = std::max(0, int(std::lround(width * .5f)));
        for (int j = -half; j <= half; ++j)
            if (kBins / 2 + j >= 0 && kBins / 2 + j < kBins)
                out[size_t(kBins / 2 + j)] = half ? float(.5 + .5 * std::cos(M_PI * j / (half + 1))) : 1.f;
    }

private:
    struct Chan {
        std::vector<float> in, out, hop, ready, dry;
        int k = 0, dp = 0;
        uint32_t rnd = 0x2545F491u;
    };

    // the kernel's spectrum (for convolving a magnitude spectrum by FFT) and the edge correction
    void makeKernel()
    {
        const float w = Get(kWidth);
        if (w == width_) return;
        width_ = w;
        const int half = std::max(0, int(std::lround(w * .5f)));
        std::fill(kSpec_.begin(), kSpec_.end(), std::complex<float>());
        float sum = 0;
        for (int j = -half; j <= half; ++j) {
            const float v = half ? float(.5 + .5 * std::cos(M_PI * j / (half + 1))) : 1.f;
            kSpec_[size_t((j + kN) % kN)] = v;
            sum += v;
        }
        for (auto& v : kSpec_) v /= sum;
        FftInPlace(kSpec_);
        convolve(ones_, norm_); // how much of the kernel falls inside the spectrum, per band
    }

    void convolve(const std::vector<float>& m, std::vector<float>& r) // zero-padded to kN: no wrap-around
    {
        std::fill(conv_.begin(), conv_.end(), std::complex<float>());
        for (size_t i = 0; i < m.size(); ++i) conv_[i] = m[i];
        FftInPlace(conv_);
        for (int i = 0; i < kN; ++i) conv_[size_t(i)] = std::conj(conv_[size_t(i)] * kSpec_[size_t(i)]);
        FftInPlace(conv_); // inverse via conj
        for (size_t i = 0; i < m.size(); ++i) r[i] = conv_[i].real() / kN;
    }

    void frame(Chan& s)
    {
        makeKernel();
        std::copy(s.in.begin() + kHop, s.in.end(), s.in.begin());
        std::copy(s.hop.begin(), s.hop.end(), s.in.end() - kHop);
        auto& X = X_;
        for (int i = 0; i < kN; ++i) X[size_t(i)] = s.in[size_t(i)] * win_[size_t(i)];
        FftInPlace(X);
        const float d = Get(kDepth) / 100.f;
        if (d != 0) {
            auto& m = m_;
            auto& sm = sm_;
            auto& M = M_;
            double e0 = 0;
            for (int b = 0; b <= kBins; ++b) { m[size_t(b)] = std::abs(X[size_t(b)]); e0 += double(m[size_t(b)]) * m[size_t(b)]; }
            convolve(m, sm);
            for (int b = 0; b <= kBins; ++b) sm[size_t(b)] /= std::max(norm_[size_t(b)], 1e-6f);
            double e1 = 0;
            for (int b = 0; b <= kBins; ++b) {
                float v;
                if (d > 0) v = (1 - d) * m[size_t(b)] + d * sm[size_t(b)];
                else v = m[size_t(b)] * std::min(std::pow(m[size_t(b)] / (sm[size_t(b)] + 1e-9f), -d * 3), 1e3f);
                M[size_t(b)] = v;
                e1 += double(v) * v;
            }
            const float g = e1 > 1e-20 ? float(std::sqrt(e0 / e1)) : 0.f; // keep the frame's energy
            for (int b = 0; b <= kBins; ++b) {
                float ph = std::arg(X[size_t(b)]);
                if (d > 0 && b > 0 && b < kBins) { // scramble the phases toward noise
                    s.rnd = s.rnd * 1664525u + 1013904223u;
                    ph += d * float(M_PI) * (float(s.rnd >> 8) / 8388608.f - 1);
                }
                X[size_t(b)] = std::polar(M[size_t(b)] * g, ph);
            }
            X[0] = X[0].real();
            X[kBins] = X[kBins].real();
            for (int b = 1; b < kBins; ++b) X[size_t(kN - b)] = std::conj(X[size_t(b)]);
        }
        for (auto& v : X) v = std::conj(v); // inverse FFT via conj
        FftInPlace(X);
        std::copy(s.out.begin() + kHop, s.out.end(), s.out.begin());
        std::fill(s.out.end() - kHop, s.out.end(), 0.f);
        // sqrt-Hann in and out at 4x overlap sums to 2; scrambled phases add incoherently between
        // the overlapping frames (up to -6 dB at Depth +100): made up
        const float dd = std::max(0.f, Get(kDepth) / 100.f);
        const float scale = .5f / kN * std::pow(10.f, 6.f * std::pow(dd, 1.3f) / 20);
        for (int i = 0; i < kN; ++i) s.out[size_t(i)] += X[size_t(i)].real() * win_[size_t(i)] * scale;
        std::copy(s.out.begin(), s.out.begin() + kHop, s.ready.begin());
    }

    int rate_ = 48000;
    Chan ch_[2];
    std::vector<float> win_, norm_, m_, sm_, M_, ones_;
    std::vector<std::complex<float>> kSpec_, X_, conv_;
    float width_ = -1;
};


} // namespace

void SpectralKernel(float widthBands, std::vector<float>& out) { SpectralBender::Kernel(widthBands, out); }

std::unique_ptr<Effect> MakeSpectralBender() { return std::make_unique<SpectralBender>(); }

} // namespace daw
