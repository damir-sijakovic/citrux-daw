#include "audio/Limiter.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {

constexpr float kWindowMs[] = {1.5f, 3.f, 6.f};

float dbToGain(float db) { return std::pow(10.f, db / 20.f); }
float gainToDb(float g) { return g > 1e-9f ? 20.f * std::log10(g) : -180.f; }

// True Peak: the signal between samples at 1/4, 2/4, 3/4, from a 16-tap windowed sinc per phase
// over the samples h[0..15] (oldest first); the interpolated points lie between h[7] and h[8]
struct Interp {
    float k[3][16];
    Interp()
    {
        for (int p = 0; p < 3; ++p) {
            const double t = (p + 1) / 4.0;
            double sum = 0;
            for (int j = 0; j < 16; ++j) {
                const double d = (j - 7) - t; // distance from the point
                const double sinc = std::sin(M_PI * d) / (M_PI * d);
                const double w = .5 + .5 * std::cos(M_PI * d / 8.5); // Hann over the taps
                k[p][j] = float(sinc * w);
                sum += sinc * w;
            }
            for (int j = 0; j < 16; ++j) k[p][j] = float(k[p][j] / sum); // unity at DC
        }
    }
};
const Interp kInterp;

float interPeak(const float* h)
{
    float m = 0;
    for (int p = 0; p < 3; ++p) {
        float y = 0;
        for (int j = 0; j < 16; ++j) y += kInterp.k[p][j] * h[j];
        m = std::max(m, std::fabs(y));
    }
    return m;
}

// soft clipper for Soft Clip mode: straight up to 'knee' x ceiling, then rounds into the ceiling
float softClip(float x, float ceil)
{
    const float knee = .6f * ceil, a = std::fabs(x);
    if (a <= knee) return x;
    const float room = ceil - knee;
    const float y = knee + room * std::tanh((a - knee) / room);
    return x < 0 ? -y : y;
}

} // namespace

const std::vector<ParamInfo>& Limiter::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Threshold", K::Linear, -24, 0, 0, "dB"},
        {"Output", K::Linear, -12, 0, -.3f, "dB"},
        {"Maximize", K::Toggle, 0, 1, 1},
        {"Release", K::Log, 1, 1000, 100, "ms", {}, kAuto},
        {"Auto release", K::Toggle, 0, 1, 0},
        {"Lookahead", K::Choice, 0, 2, 1, "", {"1.5 ms", "3 ms", "6 ms"}},
        {"Mode", K::Choice, 0, 2, 0, "", {"Standard", "Soft Clip", "True Peak"}},
        {"Link", K::Linear, 0, 100, 100, "%"},
        {"Routing", K::Choice, 0, 1, 0, "", {"L/R", "M/S"}},
    };
    return ps;
}

const std::vector<FxPreset>& Limiter::Presets() const
{
    static const std::vector<FxPreset> pr = {
        {"Master -0.3 dB", {{kThreshold, -3}, {kOutput, -.3f}, {kAuto, 1}, {kLookahead, 1}}},
        {"Loud master", {{kThreshold, -8}, {kOutput, -.3f}, {kAuto, 1}, {kLookahead, 2}}},
        {"Gentle soft clip", {{kThreshold, -4}, {kOutput, -.5f}, {kMode, SoftClip}, {kRelease, 60}}},
        {"True peak -1 dBTP", {{kThreshold, -4}, {kOutput, -1}, {kMode, TruePeak}, {kAuto, 1}, {kLookahead, 2}}},
        {"Drum bus", {{kThreshold, -6}, {kOutput, -1}, {kRelease, 30}, {kLookahead, 0}, {kLink, 80}}},
        {"Safety only", {{kThreshold, 0}, {kOutput, -.1f}, {kRelease, 200}}},
        {"Wide M/S", {{kThreshold, -4}, {kOutput, -.3f}, {kRouting, 1}, {kLink, 50}, {kAuto, 1}}},
    };
    return pr;
}

void Limiter::reset(int window)
{
    n_ = std::clamp(window, 1, kMaxWindow);
    for (int c = 0; c < 2; ++c) {
        std::fill(delay_[c], delay_[c] + kMaxWindow + kDetect, 0.f);
        std::fill(hist_[c], hist_[c] + 32, 0.f);
        std::fill(env_[c], env_[c] + kMaxWindow, 1.f);
        sum_[c] = n_;
        qh_[c] = qt_[c] = 0;
        rel_[c] = 1;
    }
    pos_ = t_ = dpos_ = hpos_ = 0;
    limitSec_ = 0;
}

void Limiter::Prepare(int rate)
{
    rate_ = float(rate);
    lastWindowChoice_ = std::clamp(int(Get(kLookahead)), 0, 2);
    reset(int(std::lround(kWindowMs[lastWindowChoice_] / 1000.f * rate_)));
    for (int c = 0; c < 2; ++c) { inPeak[c] = 0; outPeak[c] = 0; }
    reduction = 0;
}

std::string Limiter::Status() const
{
    char b[32];
    std::snprintf(b, sizeof b, "GR %.1f dB", reduction.load(std::memory_order_relaxed));
    return b;
}

void Limiter::Process(float* lr, int frames, const FxContext&)
{
    const int wc = std::clamp(int(Get(kLookahead)), 0, 2);
    if (wc != lastWindowChoice_) { // a new window: start clean (a short dropout of limiting state only)
        lastWindowChoice_ = wc;
        reset(int(std::lround(kWindowMs[wc] / 1000.f * rate_)));
    }
    const float thr = Get(kThreshold), outDb = Get(kOutput);
    const bool maximize = Get(kMaximize) >= .5f;
    const int mode = std::clamp(int(Get(kMode)), 0, 2);
    const bool ms = Get(kRouting) >= .5f, autoRel = Get(kAuto) >= .5f;
    const float link = Get(kLink) / 100.f;
    const float drive = maximize ? dbToGain(outDb - thr) : 1.f; // limiting starts where the input crosses Threshold
    const float ceil = dbToGain(maximize ? outDb : std::min(thr, outDb));
    // Soft Clip: the limiter lets peaks 2.5 dB over the ceiling through to the clipper, which rounds them in
    const float level = mode == SoftClip ? ceil * dbToGain(2.5f) : ceil;
    const float dt = 1.f / rate_;
    const int n = n_;

    float inPk[2] = {0, 0}, outPk[2] = {0, 0}, minG = 1;
    for (int i = 0; i < frames; ++i) {
        inPk[0] = std::max(inPk[0], std::fabs(lr[2 * i]));
        inPk[1] = std::max(inPk[1], std::fabs(lr[2 * i + 1]));
        float x[2] = {lr[2 * i] * drive, lr[2 * i + 1] * drive};
        if (ms) { const float m = .5f * (x[0] + x[1]), s = .5f * (x[0] - x[1]); x[0] = m; x[1] = s; }

        // detection runs kDetect samples behind the input (True Peak needs the samples after the
        // point too); the audio is delayed by the lookahead plus that
        for (int c = 0; c < 2; ++c) { hist_[c][hpos_] = hist_[c][hpos_ + 16] = x[c]; }
        hpos_ = (hpos_ + 1) & 15;
        float need[2], d[2];
        for (int c = 0; c < 2; ++c) {
            const float* h = hist_[c] + hpos_; // the last 16 samples, oldest first; h[7]: the sample detected now
            d[c] = h[7];
            float pk = std::fabs(h[7]);
            if (mode == TruePeak) pk = std::max(pk, interPeak(h));
            need[c] = pk > level ? level / pk : 1.f;
        }
        if (ms) { // M/S: also hold what L and R become (|M + S|, |M - S|), for both
            float pk = std::max(std::fabs(d[0] + d[1]), std::fabs(d[0] - d[1]));
            if (mode == TruePeak) {
                float l[16], r[16];
                const float *m = hist_[0] + hpos_, *sd = hist_[1] + hpos_;
                for (int j = 0; j < 16; ++j) { l[j] = m[j] + sd[j]; r[j] = m[j] - sd[j]; }
                pk = std::max(pk, std::max(interPeak(l), interPeak(r)));
            }
            if (pk > level) { need[0] = std::min(need[0], level / pk); need[1] = std::min(need[1], level / pk); }
        }
        if (link > 0) { // linked: each side moves towards the lower gain (in dB)
            const float lo = std::min(need[0], need[1]);
            for (float& g : need) g = link >= 1 ? lo : g * std::pow(lo / g, link);
        }

        // auto release: fast for short peaks, slower the longer limiting goes on (up to 2 s of it)
        float relMs = Get(kRelease);
        if (autoRel) relMs = 30.f + std::min(limitSec_, 2.f) * 300.f;
        const float rc = std::exp(-1.f / std::max(1.f, relMs / 1000.f * rate_));

        for (int c = 0; c < 2; ++c) {
            // sliding minimum over the last n + 1 samples (so every gain averaged below covers the sample n behind)
            float* qv = qv_[c];
            int* qi = qi_[c];
            int& h = qh_[c];
            int& t = qt_[c];
            while (t != h && qv[(t - 1 + kMaxWindow) % kMaxWindow] >= need[c]) t = (t - 1 + kMaxWindow) % kMaxWindow;
            qv[t] = need[c];
            qi[t] = t_;
            t = (t + 1) % kMaxWindow;
            while (qi[h] < t_ - n) h = (h + 1) % kMaxWindow;
            const float held = qv[h];
            // instant attack, smooth release
            float& r = rel_[c];
            r = held < r ? held : held + (r - held) * rc;
            // the average over the window: down fully when the peak comes out of the delay
            sum_[c] += double(r) - double(env_[c][pos_]);
            env_[c][pos_] = r;
            const float g = std::min(1.f, float(sum_[c] / n));
            const float dly = delay_[c][dpos_]; // the sample from n + kDetect steps ago
            delay_[c][dpos_] = x[c];
            x[c] = dly;
            need[c] = g; // now: the gain for that delayed sample
        }
        pos_ = (pos_ + 1) % n;
        dpos_ = (dpos_ + 1) % (n + kDetect);
        ++t_;
        if (t_ > (1 << 30)) { // keep the indices small
            for (int c = 0; c < 2; ++c)
                for (int k = qh_[c]; k != qt_[c]; k = (k + 1) % kMaxWindow) qi_[c][k] -= 1 << 29;
            t_ -= 1 << 29;
        }

        float y[2] = {x[0] * need[0], x[1] * need[1]};
        minG = std::min(minG, std::min(need[0], need[1]));
        if (ms) { const float l = y[0] + y[1], r = y[0] - y[1]; y[0] = l; y[1] = r; }
        for (int c = 0; c < 2; ++c) {
            if (mode == SoftClip) y[c] = softClip(y[c], ceil);
            y[c] = std::clamp(y[c], -ceil, ceil); // the ceiling, whatever got through
            outPk[c] = std::max(outPk[c], std::fabs(y[c]));
        }
        lr[2 * i] = y[0];
        lr[2 * i + 1] = y[1];
        limitSec_ = std::min(need[0], need[1]) < .89f ? limitSec_ + dt : std::max(0.f, limitSec_ - 2 * dt);
    }

    // meters: peaks fall about 20 dB/s, the reduction returns about as fast
    const float fall = std::pow(10.f, -20.f / 20.f * frames / rate_);
    for (int c = 0; c < 2; ++c) {
        inPeak[c].store(std::max(inPk[c], inPeak[c].load(std::memory_order_relaxed) * fall), std::memory_order_relaxed);
        outPeak[c].store(std::max(outPk[c], outPeak[c].load(std::memory_order_relaxed) * fall), std::memory_order_relaxed);
    }
    const float gr = gainToDb(minG);
    reduction.store(std::min(gr, reduction.load(std::memory_order_relaxed) * fall), std::memory_order_relaxed);
}

std::unique_ptr<Effect> MakeLimiter() { return std::make_unique<Limiter>(); }

} // namespace daw
