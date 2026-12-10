#include "audio/Convolution.h"
#include "audio/Sampler.h" // LoadWav
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr float kMaxSeconds = 8;
const char* const kSources[] = {"Sample file", "Small room", "Medium room", "Large hall", "Plate", "Cathedral", "Cabinet", "Telephone"};
constexpr int kSourceCount = 8;

// RBJ biquad coefficients (b0, b1, b2, a1, a2), a0 = 1
struct Bq { float b0, b1, b2, a1, a2; };
Bq lowpass(float f, float q, float sr)
{
    const float w = 2 * kPi * f / sr, c = std::cos(w), a = std::sin(w) / (2 * q), a0 = 1 + a;
    return {(1 - c) / 2 / a0, (1 - c) / a0, (1 - c) / 2 / a0, -2 * c / a0, (1 - a) / a0};
}
Bq highpass(float f, float q, float sr)
{
    const float w = 2 * kPi * f / sr, c = std::cos(w), a = std::sin(w) / (2 * q), a0 = 1 + a;
    return {(1 + c) / 2 / a0, -(1 + c) / a0, (1 + c) / 2 / a0, -2 * c / a0, (1 - a) / a0};
}
Bq peak(float f, float q, float db, float sr)
{
    const float A = std::pow(10.f, db / 40), w = 2 * kPi * f / sr, c = std::cos(w), a = std::sin(w) / (2 * q), a0 = 1 + a / A;
    return {(1 + a * A) / a0, -2 * c / a0, (1 - a * A) / a0, -2 * c / a0, (1 - a / A) / a0};
}
float runBq(const Bq& q, float x, float* s) // s: x1, x2, y1, y2
{
    const float y = q.b0 * x + q.b1 * s[0] + q.b2 * s[1] - q.a1 * s[2] - q.a2 * s[3];
    s[1] = s[0]; s[0] = x; s[3] = s[2]; s[2] = y;
    return y;
}

struct Rng {
    uint32_t s;
    float operator()() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 8388608.f - 1; } // -1..1
};

// a room / hall: early reflections, then decaying noise that darkens as it fades (two channels, decorrelated)
void genSpace(std::vector<float>* out, int sr, float rt60, float len, float erMs, int erCount, float fcStart, float fcEnd, float fadeMs, uint32_t seed)
{
    const int n = int(len * float(sr));
    for (int c = 0; c < 2; ++c) {
        out[c].assign(size_t(n), 0.f);
        Rng r{seed + 7919u * uint32_t(c)};
        float lp = 0;
        for (int t = 0; t < n; ++t) {
            const float sec = float(t) / float(sr);
            const float env = std::exp(-6.9078f * sec / rt60) * std::min(1.f, sec * 1000.f / std::max(fadeMs, .01f));
            const float fc = fcStart * std::pow(fcEnd / fcStart, sec / len);
            lp += (r() - lp) * (1 - std::exp(-2 * kPi * fc / float(sr)));
            out[c][size_t(t)] = lp * env;
        }
        for (int i = 0; i < erCount; ++i) { // early reflections: single echoes, quieter later
            const float at = erMs * (.08f + .92f * (r() * .5f + .5f)) / 1000.f;
            const int t = int(at * float(sr));
            if (t < n) out[c][size_t(t)] += (r() > 0 ? 1.f : -1.f) * (.25f + .2f * r()) * std::exp(-3 * at / (erMs / 1000.f));
        }
    }
}

// a filtered click (cabinet, telephone): mono
void genFiltered(std::vector<float>* out, int sr, int len, const std::vector<Bq>& chain)
{
    out[0].assign(size_t(len), 0.f);
    std::vector<std::array<float, 4>> st(chain.size(), std::array<float, 4>{});
    for (int t = 0; t < len; ++t) {
        float x = t == 0 ? 1.f : 0.f;
        for (size_t k = 0; k < chain.size(); ++k) x = runBq(chain[k], x, st[k].data());
        out[0][size_t(t)] = x;
    }
}

} // namespace

struct Convolution::Kernel {
    int parts = 0;        // tail partitions (the IR after its first kB samples)
    int channels = 1;     // the IR's: 1 (both sides the same) or 2
    std::vector<float> headRev[2];                // the first kB taps, reversed
    std::vector<std::complex<float>> H;           // [channel][part][bin]
    // running state
    std::vector<std::complex<float>> fdl;         // [slot][2 sides][bin]: the spectra of past input blocks
    int fdlPos = 0;
    std::vector<float> hist[2];                   // the head's input history (doubled: contiguous windows)
    int hpos = 0;
    std::vector<float> prev[2], cur[2], tail[2];  // the last full block, the block filling, the tail's output now
    int pos = 0;
    std::vector<std::complex<float>> work, acc[2];
    SpectralFft fft;

    std::complex<float>* h(int c, int p) { return H.data() + (size_t(c) * size_t(parts) + size_t(p)) * kBins; }
    std::complex<float>* slot(int s, int side) { return fdl.data() + (size_t(s) * 2 + size_t(side)) * kBins; }
};

const std::vector<ParamInfo>& Convolution::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Source", K::Choice, 0, kSourceCount - 1, 3, "", std::vector<const char*>(kSources, kSources + kSourceCount)},
        {"Mix", K::Linear, 0, 100, 30, "%"},
        {"Gain", K::Linear, -24, 12, 0, "dB"},
        {"Pre-delay", K::Linear, 0, 250, 0, "ms"},
        {"Length", K::Linear, 5, 100, 100, "%"},
        {"Low cut", K::Log, 20, 1000, 20, "Hz"},
        {"High cut", K::Log, 1000, 20000, 20000, "Hz"},
        {"Width", K::Linear, 0, 150, 100, "%"},
        {"Reverse", K::Toggle, 0, 1, 0, ""},
    };
    return ps;
}

const std::vector<FxPreset>& Convolution::Presets() const
{
    auto P = [](const char* n, float src, float mix, float gain, float pre, float len, float lc, float hc, float width, float rev) {
        return FxPreset{n, {{kSource, src}, {kMix, mix}, {kGain, gain}, {kPreDelay, pre}, {kLength, len}, {kLowCut, lc}, {kHighCut, hc}, {kWidth, width}, {kReverse, rev}}};
    };
    static const std::vector<FxPreset> pr = {
        P("Small room", 1, 25, 0, 0, 100, 80, 16000, 100, 0),
        P("Vocal room", 2, 22, 0, 15, 100, 150, 12000, 100, 0),
        P("Concert hall", 3, 30, 0, 20, 100, 60, 18000, 110, 0),
        P("Bright plate", 4, 28, 0, 10, 100, 200, 20000, 100, 0),
        P("Cathedral", 5, 40, 0, 30, 100, 60, 14000, 120, 0),
        P("Reverse swell", 3, 45, 0, 0, 60, 100, 16000, 120, 1),
        P("Guitar cabinet", 6, 100, 0, 0, 100, 20, 20000, 0, 0),
        P("Telephone", 7, 100, 0, 0, 100, 20, 20000, 0, 0),
        P("Your sample", 0, 35, 0, 0, 100, 20, 20000, 100, 0),
    };
    return pr;
}

Convolution::Convolution()
{
    ResetParams();
    thread_ = std::thread([this] { worker(); });
}

Convolution::~Convolution()
{
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

std::string Convolution::FilePath() const
{
    std::lock_guard<std::mutex> l(pathM_);
    return path_;
}

void Convolution::SetFilePath(const std::string& path)
{
    {
        std::lock_guard<std::mutex> l(pathM_);
        path_ = path;
    }
    ++pathRev_;
}

Convolution::Shape Convolution::GetShape() const
{
    std::lock_guard<std::mutex> l(shapeM_);
    return shape_;
}

std::string Convolution::Status() const
{
    const Shape s = GetShape();
    if (!s.error.empty()) return s.error;
    if (s.channels == 0) return "loading...";
    char b[160];
    std::snprintf(b, sizeof b, "%s, %.2f s", s.name.c_str(), s.seconds);
    return b;
}

// the IR wanted now: rebuilt when the source, the file, Length, Reverse or the rate change
void Convolution::worker()
{
    int builtSrc = -1, builtRev = -1, builtRate = -1, builtPath = -1;
    float builtLen = -1;
    while (!stop_) {
        const int src = std::clamp(int(Get(kSource)), 0, kSourceCount - 1);
        const float len = Get(kLength);
        const int rev = Get(kReverse) >= .5f ? 1 : 0, rate = rate_.load(), pr = pathRev_.load();
        if (src != builtSrc || len != builtLen || rev != builtRev || rate != builtRate || (src == kSourceFile && pr != builtPath)) {
            builtSrc = src; builtLen = len; builtRev = rev; builtRate = rate; builtPath = pr;
            Shape shape;
            auto k = build(src, FilePath(), len, rev != 0, rate, shape);
            {
                std::lock_guard<std::mutex> l(shapeM_);
                shape_ = std::move(shape);
            }
            std::lock_guard<std::mutex> l(swapM_);
            pending_ = std::move(k); // (an old kernel left here by the audio thread is freed now, on this thread)
            pendingReady_ = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
}

std::unique_ptr<Convolution::Kernel> Convolution::build(int source, const std::string& path, float lengthPct, bool reverse, int rate, Shape& shape)
{
    std::vector<float> ir[2];
    int nch = 1;
    const float sr = float(rate);
    switch (source) {
    case kSourceFile: {
        if (path.empty()) { shape.error = "no sample: click LOAD SAMPLE"; return nullptr; }
        std::string err;
        auto s = LoadWav(path, err);
        if (!s || s->frames == 0) { shape.error = err.empty() ? "could not read the sample" : err; return nullptr; }
        nch = std::min(2, s->channels);
        shape.name = s->name;
        // to the engine's rate (linear interpolation), at most kMaxSeconds
        const double step = double(s->rate) / rate;
        const size_t outN = std::min(size_t(double(s->frames) / step), size_t(kMaxSeconds * sr));
        for (int c = 0; c < nch; ++c) {
            ir[c].resize(outN);
            for (size_t i = 0; i < outN; ++i) {
                const double p = double(i) * step;
                const size_t a = std::min(size_t(p), s->frames - 1), b = std::min(a + 1, s->frames - 1);
                const float f = float(p - double(a));
                ir[c][i] = s->data[a * size_t(s->channels) + size_t(c)] * (1 - f) + s->data[b * size_t(s->channels) + size_t(c)] * f;
            }
        }
        break;
    }
    case 1: genSpace(ir, rate, .45f, .7f, 22, 10, 9000, 2500, .5f, 11); nch = 2; break;    // small room
    case 2: genSpace(ir, rate, .9f, 1.3f, 40, 14, 10000, 2500, 2, 23); nch = 2; break;     // medium room
    case 3: genSpace(ir, rate, 2.3f, 3.2f, 80, 18, 11000, 2200, 12, 37); nch = 2; break;   // large hall
    case 4: genSpace(ir, rate, 1.7f, 2.5f, 1, 0, 15000, 6000, .3f, 53); nch = 2; break;    // plate: dense from the start, bright
    case 5: genSpace(ir, rate, 4.8f, 6.5f, 130, 24, 8000, 1400, 25, 71); nch = 2; break;   // cathedral
    case 6: genFiltered(ir, rate, int(.04f * sr), {highpass(75, .8f, sr), peak(120, 1, 4, sr), peak(2300, 2, 6, sr), peak(800, 1.5f, -3, sr),
                                                   lowpass(4500, .7f, sr), lowpass(5500, .7f, sr)}); shape.name = "Cabinet"; break;
    default: genFiltered(ir, rate, int(.03f * sr), {highpass(320, .7f, sr), highpass(320, .7f, sr), peak(1700, 1.2f, 5, sr),
                                                   lowpass(3300, .7f, sr), lowpass(3300, .7f, sr)}); shape.name = "Telephone"; break;
    }
    if (source != kSourceFile && shape.name.empty()) shape.name = kSources[source];
    // Length: cut shorter, the end faded (5 %, at least 256 samples)
    size_t n = ir[0].size();
    const size_t keep = std::max<size_t>(64, size_t(double(n) * std::clamp(lengthPct, 5.f, 100.f) / 100.0));
    if (keep < n) {
        n = keep;
        const size_t fade = std::min(n, std::max<size_t>(256, n / 20));
        for (int c = 0; c < nch; ++c) {
            ir[c].resize(n);
            for (size_t i = 0; i < fade; ++i) ir[c][n - 1 - i] *= float(i) / float(fade);
        }
    }
    if (reverse)
        for (int c = 0; c < nch; ++c) std::reverse(ir[c].begin(), ir[c].end());
    // evened out: the same energy for every IR (the wet part about as loud as the input)
    double e = 0;
    for (int c = 0; c < nch; ++c)
        for (float x : ir[c]) e += double(x) * x;
    e /= nch;
    if (e < 1e-12) { shape.error = "the sample is silent"; return nullptr; }
    const float g = float(1 / std::sqrt(e));
    for (int c = 0; c < nch; ++c)
        for (float& x : ir[c]) x *= g;
    // the view's shape
    shape.channels = nch;
    shape.seconds = float(n) / sr;
    float top = 1e-9f;
    for (int c = 0; c < nch; ++c) {
        shape.peaks[c].assign(kPeaks, 0.f);
        for (size_t i = 0; i < n; ++i) {
            float& p = shape.peaks[c][std::min<size_t>(kPeaks - 1, i * kPeaks / n)];
            p = std::max(p, std::fabs(ir[c][i]));
        }
        for (float p : shape.peaks[c]) top = std::max(top, p);
    }
    for (int c = 0; c < nch; ++c)
        for (float& p : shape.peaks[c]) p = std::sqrt(p / top); // (a square-root scale: the tail stays visible)

    auto k = std::make_unique<Kernel>();
    k->channels = nch;
    k->parts = n > size_t(kB) ? int((n - kB + kB - 1) / kB) : 0;
    k->fft.Init(kN);
    for (int c = 0; c < nch; ++c) {
        k->headRev[c].assign(kB, 0.f);
        for (int i = 0; i < kB && size_t(i) < n; ++i) k->headRev[c][size_t(kB - 1 - i)] = ir[c][size_t(i)];
    }
    k->H.assign(size_t(nch) * size_t(k->parts) * kBins, {});
    std::vector<std::complex<float>> w(kN);
    for (int c = 0; c < nch; ++c)
        for (int p = 0; p < k->parts; ++p) {
            std::fill(w.begin(), w.end(), std::complex<float>{});
            const size_t at = size_t(kB) * size_t(p + 1);
            for (int i = 0; i < kB && at + size_t(i) < n; ++i) w[size_t(i)] = ir[c][at + size_t(i)];
            k->fft.Run(w.data(), false);
            std::copy(w.begin(), w.begin() + kBins, k->h(c, p));
        }
    k->fdl.assign(size_t(std::max(1, k->parts)) * 2 * kBins, {});
    for (int c = 0; c < 2; ++c) {
        k->hist[c].assign(2 * kB, 0.f);
        k->prev[c].assign(kB, 0.f);
        k->cur[c].assign(kB, 0.f);
        k->tail[c].assign(kB, 0.f);
        k->acc[c].assign(kBins, {});
    }
    k->work.assign(kN, {});
    return k;
}

void Convolution::Prepare(int rate)
{
    rate_ = rate;
    const size_t maxPre = size_t(.25 * rate) + 2;
    for (int c = 0; c < 2; ++c) { pre_[c].assign(maxPre, 0.f); for (float& s : lc_[c]) s = 0; for (float& s : hc_[c]) s = 0; }
    prePos_ = 0;
}

void Convolution::Process(float* lr, int frames, const FxContext&)
{
    if (pendingReady_.load(std::memory_order_acquire)) { // a new IR: swapped in, the old one left to the worker to free
        std::unique_lock<std::mutex> l(swapM_, std::try_to_lock);
        if (l.owns_lock()) {
            std::swap(cur_, pending_);
            pendingReady_ = false;
        }
    }
    const float mix = Get(kMix) / 100.f;
    Kernel* k = cur_.get();
    if (!k || pre_[0].empty()) { // nothing to convolve with yet: the dry part only
        for (int i = 0; i < 2 * frames; ++i) lr[i] *= 1 - mix;
        return;
    }
    const float sr = float(rate_.load());
    const float gain = std::pow(10.f, Get(kGain) / 20.f), width = Get(kWidth) / 100.f;
    const int preN = std::clamp(int(Get(kPreDelay) / 1000.f * sr), 0, int(pre_[0].size()) - 1);
    const float lcF = Get(kLowCut), hcF = Get(kHighCut);
    const bool useLc = lcF > 20.5f, useHc = hcF < std::min(19900.f, sr * .45f);
    const Bq lc = highpass(lcF, .707f, sr), hc = lowpass(std::min(hcF, sr * .45f), .707f, sr);
    const int ps = int(pre_[0].size());
    for (int i = 0; i < frames; ++i) {
        float x[2];
        for (int c = 0; c < 2; ++c) { // the pre-delay
            pre_[c][size_t(prePos_)] = lr[2 * i + c];
            x[c] = pre_[c][size_t((prePos_ - preN + ps) % ps)];
        }
        prePos_ = (prePos_ + 1) % ps;
        float y[2];
        for (int c = 0; c < 2; ++c) {
            // the head: the IR's first kB taps, directly (no delay)
            auto& h = k->hist[c];
            h[size_t(k->hpos)] = x[c];
            h[size_t(k->hpos + kB)] = x[c];
            const float* win = h.data() + k->hpos + 1;
            const float* taps = k->headRev[k->channels == 2 ? c : 0].data();
            float s = 0;
            for (int j = 0; j < kB; ++j) s += taps[j] * win[j];
            y[c] = s + k->tail[c][size_t(k->pos)];
            k->cur[c][size_t(k->pos)] = x[c];
        }
        k->hpos = (k->hpos + 1) % kB;
        if (++k->pos == kB) { // a block is full: the tail's output for the next block
            k->pos = 0;
            if (k->parts > 0) {
                auto& w = k->work;
                for (int t = 0; t < kB; ++t) {
                    w[size_t(t)] = {k->prev[0][size_t(t)], k->prev[1][size_t(t)]}; // both sides in one transform
                    w[size_t(t + kB)] = {k->cur[0][size_t(t)], k->cur[1][size_t(t)]};
                }
                k->fft.Run(w.data(), false);
                k->fdlPos = (k->fdlPos + 1) % k->parts;
                std::complex<float>* xl = k->slot(k->fdlPos, 0);
                std::complex<float>* xr = k->slot(k->fdlPos, 1);
                for (int b = 0; b < kBins; ++b) { // the two real spectra out of the one complex one
                    const std::complex<float> z = w[size_t(b)], zc = std::conj(w[size_t((kN - b) % kN)]);
                    xl[b] = (z + zc) * .5f;
                    xr[b] = (z - zc) * std::complex<float>(0, -.5f);
                }
                for (int c = 0; c < 2; ++c) std::fill(k->acc[c].begin(), k->acc[c].end(), std::complex<float>{});
                for (int p = 0; p < k->parts; ++p) { // part p+1 of the IR meets the input block p blocks back
                    const int s = (k->fdlPos - p + k->parts) % k->parts;
                    for (int c = 0; c < 2; ++c) {
                        const std::complex<float>* X = k->slot(s, c);
                        const std::complex<float>* Hp = k->h(k->channels == 2 ? c : 0, p);
                        std::complex<float>* A = k->acc[c].data();
                        for (int b = 0; b < kBins; ++b) A[b] += X[b] * Hp[b];
                    }
                }
                for (int b = 0; b < kBins; ++b) w[size_t(b)] = k->acc[0][size_t(b)] + std::complex<float>(0, 1) * k->acc[1][size_t(b)];
                for (int b = kBins; b < kN; ++b)
                    w[size_t(b)] = std::conj(k->acc[0][size_t(kN - b)]) + std::complex<float>(0, 1) * std::conj(k->acc[1][size_t(kN - b)]);
                k->fft.Run(w.data(), true);
                for (int t = 0; t < kB; ++t) { // overlap-save: the second half is the output
                    k->tail[0][size_t(t)] = w[size_t(t + kB)].real() / kN;
                    k->tail[1][size_t(t)] = w[size_t(t + kB)].imag() / kN;
                }
            }
            std::swap(k->prev[0], k->cur[0]);
            std::swap(k->prev[1], k->cur[1]);
        }
        // the wet part: filters, width, gain
        for (int c = 0; c < 2; ++c) {
            if (useLc) y[c] = runBq(lc, y[c], lc_[c]);
            if (useHc) y[c] = runBq(hc, y[c], hc_[c]);
        }
        const float m = (y[0] + y[1]) * .5f, sd = (y[0] - y[1]) * .5f * width;
        lr[2 * i] = lr[2 * i] * (1 - mix) + (m + sd) * gain * mix;
        lr[2 * i + 1] = lr[2 * i + 1] * (1 - mix) + (m - sd) * gain * mix;
    }
}

std::unique_ptr<Effect> MakeConvolution() { return std::make_unique<Convolution>(); }

} // namespace daw
