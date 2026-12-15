#pragma once
// Helpers shared by the effects split out of Effects.cpp (internal: include it only in effect sources).
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace daw::fx {

inline constexpr float kPi = 3.14159265f;
inline float dbToGain(float db) { return std::pow(10.f, db / 20.f); }
// one-pole coefficient for a time constant in seconds
inline float smoothCoef(float seconds, int rate) { return 1.f - std::exp(-1.f / std::max(1.f, seconds * rate)); }

/* ------------------------------------------------------------ modulated delay (chorus, flanger) */

// Circular buffer read at a fractional distance into the past (linear interpolation).
struct ModLine {
    std::vector<float> buf;
    size_t w = 0;
    void init(size_t n) { buf.assign(std::max<size_t>(n, 4), 0.f); w = 0; }
    void push(float x) { buf[w] = x; if (++w == buf.size()) w = 0; }
    float read(double samplesAgo) const // >= 1: 1 = the last pushed sample
    {
        const double n = double(buf.size());
        double p = double(w) - std::clamp(samplesAgo, 1.0, n - 2);
        if (p < 0) p += n;
        const size_t i0 = size_t(p), i1 = (i0 + 1) % buf.size();
        const float t = float(p - double(i0));
        return buf[i0] + (buf[i1] - buf[i0]) * t;
    }
    // 4-point Hermite: smoother than linear when the read position moves continuously (vibrato)
    float readCubic(double samplesAgo) const // >= 2
    {
        const size_t n = buf.size();
        double p = double(w) - std::clamp(samplesAgo, 2.0, double(n) - 3);
        if (p < 0) p += double(n);
        const size_t i0 = size_t(p);
        const float t = float(p - double(i0));
        const float xm1 = buf[(i0 + n - 1) % n], x0 = buf[i0], x1 = buf[(i0 + 1) % n], x2 = buf[(i0 + 2) % n];
        const float c1 = .5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2 * x1 - .5f * x2, c3 = .5f * (x2 - xm1) + 1.5f * (x0 - x1);
        return ((c3 * t + c2) * t + c1) * t + x0;
    }
};

/* ------------------------------------------------------------ 2x oversampling */

// Runs a nonlinearity at twice the sample rate, so the harmonics it makes above the Nyquist
// frequency are filtered out instead of folding back (aliasing): zero-stuffed input -> half-band
// low-pass -> f() on both points -> half-band -> every second sample. 15 samples of latency;
// DelayDry gives a dry signal the same delay (a parallel mix must not comb).
struct Oversample2x {
    static constexpr int kTaps = 31, kHist = 16, kHist2 = 32, kLatency = 15; // (31 - 1) / 2 at 2x = 15
    static const float* Taps()
    {
        static const auto h = [] { // Blackman-windowed sinc at a quarter of the doubled rate
            std::array<float, kTaps> t{};
            for (int k = 0; k < kTaps; ++k) {
                const double m = k - (kTaps - 1) / 2.0;
                const double sinc = m == 0 ? .5 : std::sin(M_PI * m / 2) / (M_PI * m);
                const double w = .42 - .5 * std::cos(2 * M_PI * k / (kTaps - 1)) + .08 * std::cos(4 * M_PI * k / (kTaps - 1));
                t[size_t(k)] = float(sinc * w);
            }
            return t;
        }();
        return h.data();
    }
    template <class F> float Run(float x, F&& f) // f is called twice per sample, in order, at the doubled rate
    {
        const float* h = Taps();
        up[pos] = x;
        float u0 = 0, u1 = 0; // the two upsampled points (polyphase halves of the filter, gain 2)
        for (int k = 0; k < kTaps / 2 + 1; ++k) {
            const float v = up[(pos - k + kHist) % kHist];
            if (2 * k < kTaps) u0 += h[2 * k] * v;
            if (2 * k + 1 < kTaps) u1 += h[2 * k + 1] * v;
        }
        pos = (pos + 1) % kHist;
        down[dpos] = f(2 * u0);
        dpos = (dpos + 1) % kHist2;
        down[dpos] = f(2 * u1);
        dpos = (dpos + 1) % kHist2;
        float y = 0;
        for (int k = 0; k < kTaps; ++k) y += h[k] * down[(dpos - 1 - k + 2 * kHist2) % kHist2];
        return y;
    }
    float DelayDry(float x)
    {
        const float d = dry[ddp];
        dry[ddp] = x;
        ddp = (ddp + 1) % kLatency;
        return d;
    }
    float up[kHist] = {}, down[kHist2] = {}, dry[kLatency] = {};
    int pos = 0, dpos = 0, ddp = 0;
};

} // namespace daw::fx
