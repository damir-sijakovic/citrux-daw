#include "audio/Effects.h"
#include "ui/Fft.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>

namespace daw {

/* ------------------------------------------------------------ parameters */

float ParamToNorm(const ParamInfo& p, float v)
{
    v = std::clamp(v, p.min, p.max);
    if (p.max <= p.min) return 0;
    if (p.kind == ParamInfo::Kind::Log && p.min > 0) return std::log(v / p.min) / std::log(p.max / p.min);
    return (v - p.min) / (p.max - p.min);
}

float ParamFromNorm(const ParamInfo& p, float n)
{
    n = std::clamp(n, 0.f, 1.f);
    float v = p.kind == ParamInfo::Kind::Log && p.min > 0 ? p.min * std::pow(p.max / p.min, n) : p.min + n * (p.max - p.min);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    return std::clamp(v, p.min, p.max);
}

std::string FormatParam(const ParamInfo& p, float v)
{
    char b[48];
    switch (p.kind) {
    case ParamInfo::Kind::Hidden: return std::to_string(int(v));
    case ParamInfo::Kind::SidechainRef: return v >= 1 ? "#" + std::to_string(int(v)) : "Off";
    case ParamInfo::Kind::ChannelRef: return v >= 1 ? "CH " + std::to_string(int(v)) : "None";
    case ParamInfo::Kind::Choice: {
        const int i = int(std::lround(v));
        return i >= 0 && i < int(p.choices.size()) ? p.choices[i] : "?";
    }
    case ParamInfo::Kind::Toggle: return v >= .5f ? "On" : "Off";
    default: break;
    }
    const std::string unit = p.unit;
    if (unit == "Hz" && v >= 1000) std::snprintf(b, sizeof b, "%.1f kHz", v / 1000);
    else if (unit == "ms" && v >= 1000) std::snprintf(b, sizeof b, "%.2f s", v / 1000);
    else if (unit == ":1") std::snprintf(b, sizeof b, "%.1f:1", v);
    else if (std::fabs(v) >= 100 || unit == "%") std::snprintf(b, sizeof b, "%.0f %s", v, p.unit);
    else if (std::fabs(v) >= 10) std::snprintf(b, sizeof b, "%.1f %s", v, p.unit);
    else std::snprintf(b, sizeof b, "%.2f %s", v, p.unit);
    return b;
}

void Effect::Set(int i, float v)
{
    const auto& ps = Params();
    if (i < 0 || i >= int(ps.size())) return;
    v = std::clamp(v, ps[i].min, ps[i].max);
    if (ps[i].kind != ParamInfo::Kind::Linear && ps[i].kind != ParamInfo::Kind::Log) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

void Effect::ResetParams()
{
    const auto& ps = Params();
    for (size_t i = 0; i < ps.size() && i < kMaxParams; ++i) p_[i].store(ps[i].def, std::memory_order_relaxed);
}

void Effect::ApplyPreset(size_t i)
{
    const auto& pr = Presets();
    if (i >= pr.size()) return;
    // what presets do not set stays: hidden values (a modulator's target, a Sidechain's ID), the
    // channel / sidechain picked
    const auto& ps = Params();
    std::vector<float> keep(ps.size());
    auto kept = [&](size_t k) { return ps[k].kind == ParamInfo::Kind::Hidden || ps[k].kind == ParamInfo::Kind::SidechainRef || ps[k].kind == ParamInfo::Kind::ChannelRef; };
    for (size_t k = 0; k < ps.size() && k < size_t(kMaxParams); ++k) keep[k] = Get(int(k));
    ResetParams();
    for (size_t k = 0; k < ps.size() && k < size_t(kMaxParams); ++k)
        if (kept(k)) p_[k].store(keep[k], std::memory_order_relaxed);
    for (const auto& [k, v] : pr[i].values) Set(k, v);
}

int Effect::MatchPreset() const
{
    const auto& ps = Params();
    const auto& pr = Presets();
    for (size_t i = 0; i < pr.size(); ++i) {
        bool same = true;
        for (size_t k = 0; k < ps.size() && same; ++k) {
            if (ps[k].kind == ParamInfo::Kind::Hidden || ps[k].kind == ParamInfo::Kind::SidechainRef || ps[k].kind == ParamInfo::Kind::ChannelRef) continue;
            float want = ps[k].def;
            for (const auto& [idx, v] : pr[i].values)
                if (size_t(idx) == k) want = v;
            same = std::fabs(Get(int(k)) - want) < 1e-4f * std::max(1.f, std::fabs(want));
        }
        if (same) return int(i);
    }
    return -1;
}

/* ------------------------------------------------------------ echo */

namespace {

// Stereo delay with feedback, high-cut in the feedback path, tempo sync and ping-pong.
// The dry signal always passes; Wet sets the echo level.
class Echo : public Effect {
public:
    enum { kTime, kSync, kFeedback, kWet, kDamp, kPingPong };

    const char* TypeId() const override { return "echo"; }
    const char* Name() const override { return "Echo"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Time", K::Log, 1, 2000, 375, "ms", {}, kSync},
            {"Sync", K::Choice, 0, 8, 4, "", {"Off", "1/16", "1/8 T", "1/8", "1/8 D", "1/4", "1/4 D", "1/2", "1 bar"}},
            {"Feedback", K::Linear, 0, 95, 40, "%"},
            {"Wet", K::Linear, 0, 100, 35, "%"},
            {"Damp", K::Log, 500, 20000, 6000, "Hz"},
            {"Ping-pong", K::Toggle, 0, 1, 0},
        };
        return ps;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        size_ = size_t(rate) * 4 + 4; // 4 s: "1 bar" down to 60 BPM
        bufL_.assign(size_, 0.f);
        bufR_.assign(size_, 0.f);
        write_ = 0;
        delay_ = -1;
        lpL_ = lpR_ = 0;
    }

    void Process(float* lr, int frames, const FxContext& ctx) override
    {
        if (size_ == 0) return;
        static const double kBeats[] = {0, .25, 1.0 / 3, .5, .75, 1, 1.5, 2, 4};
        const int sync = std::clamp(int(Get(kSync)), 0, 8);
        const double seconds = sync ? kBeats[sync] * 60.0 / std::max(ctx.bpm, 1.0) : Get(kTime) / 1000.0;
        const double target = std::clamp(seconds * rate_, 1.0, double(size_ - 3));
        if (delay_ < 0) delay_ = target;
        const double glide = 1.0 - std::exp(-1.0 / (0.05 * rate_)); // time changes glide over ~50 ms (tape-style, no clicks)
        const float fb = Get(kFeedback) / 100.f, wet = Get(kWet) / 100.f;
        const float damp = 1.f - std::exp(-2.f * 3.14159265f * Get(kDamp) / rate_);
        const bool pp = Get(kPingPong) >= .5f;

        for (int i = 0; i < frames; ++i) {
            delay_ += (target - delay_) * glide;
            double rp = double(write_) - delay_;
            if (rp < 0) rp += double(size_);
            const size_t r0 = size_t(rp), r1 = (r0 + 1) % size_;
            const float t = float(rp - double(r0));
            const float dl = bufL_[r0] + (bufL_[r1] - bufL_[r0]) * t;
            const float dr = bufR_[r0] + (bufR_[r1] - bufR_[r0]) * t;
            lpL_ += (dl - lpL_) * damp;
            lpR_ += (dr - lpR_) * damp;
            const float inL = lr[2 * i], inR = lr[2 * i + 1];
            if (pp) { // input enters the left line, the repeats bounce between the sides
                bufL_[write_] = (inL + inR) * .5f + lpR_ * fb;
                bufR_[write_] = lpL_ * fb;
            } else {
                bufL_[write_] = inL + lpL_ * fb;
                bufR_[write_] = inR + lpR_ * fb;
            }
            lr[2 * i] = inL + dl * wet;
            lr[2 * i + 1] = inR + dr * wet;
            write_ = (write_ + 1) % size_;
        }
    }

private:
    int rate_ = 48000;
    size_t size_ = 0, write_ = 0;
    std::vector<float> bufL_, bufR_;
    double delay_ = -1; // current delay in frames (glides to the target)
    float lpL_ = 0, lpR_ = 0;
};

constexpr float kPi = 3.14159265f;
float dbToGain(float db) { return std::pow(10.f, db / 20.f); }
// one-pole coefficient for a time constant in seconds
float smoothCoef(float seconds, int rate) { return 1.f - std::exp(-1.f / std::max(1.f, seconds * rate)); }

/* ------------------------------------------------------------ filter */

// State-variable filter (trapezoidal, stable when the cutoff moves). Cutoff glides in the
// log domain so sweeping it does not zipper.
class Filter : public Effect {
public:
    enum { kType, kCutoff, kReso };

    const char* TypeId() const override { return "filter"; }
    const char* Name() const override { return "Filter"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Type", K::Choice, 0, 3, 0, "", {"Low-pass", "High-pass", "Band-pass", "Notch"}},
            {"Cutoff", K::Log, 20, 20000, 2000, "Hz"},
            {"Resonance", K::Linear, 0, 100, 20, "%"},
        };
        return ps;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        for (auto& st : s_) st[0] = st[1] = 0;
        logCut_ = -1;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const int type = int(Get(kType));
        const float target = std::log2(std::min(Get(kCutoff), rate_ * .45f));
        if (logCut_ < 0) logCut_ = target;
        const float q = .707f * std::pow(25.f, Get(kReso) / 100.f); // 0.7 .. 17.7
        const float k = 1.f / q, glide = smoothCoef(.02f, rate_);
        float a1 = 0, a2 = 0, a3 = 0;
        for (int i = 0; i < frames; ++i) {
            if ((i & 7) == 0) { // coefficients every 8 frames
                logCut_ += (target - logCut_) * (1.f - std::pow(1.f - glide, 8.f));
                const float g = std::tan(kPi * std::exp2(logCut_) / rate_);
                a1 = 1.f / (1.f + g * (g + k));
                a2 = g * a1;
                a3 = g * a2;
            }
            for (int c = 0; c < 2; ++c) {
                float& ic1 = s_[c][0];
                float& ic2 = s_[c][1];
                const float v0 = lr[2 * i + c];
                const float v3 = v0 - ic2;
                const float v1 = a1 * ic1 + a2 * v3;
                const float v2 = ic2 + a2 * ic1 + a3 * v3;
                ic1 = 2 * v1 - ic1;
                ic2 = 2 * v2 - ic2;
                const float low = v2, band = v1, high = v0 - k * v1 - v2;
                lr[2 * i + c] = type == 0 ? low : type == 1 ? high : type == 2 ? band * k : low + high;
            }
        }
    }

private:
    int rate_ = 48000;
    float s_[2][2] = {};
    float logCut_ = -1;
};

/* ------------------------------------------------------------ reverb */

// Freeverb (Jezar): 8 parallel damped combs + 4 series allpasses per side, with pre-delay.
class Reverb : public Effect {
public:
    enum { kSize, kDamp, kWidth, kPreDelay, kWet, kDry };

    const char* TypeId() const override { return "reverb"; }
    const char* Name() const override { return "Reverb"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Size", K::Linear, 0, 100, 60, "%"},
            {"Damp", K::Linear, 0, 100, 40, "%"},
            {"Width", K::Linear, 0, 100, 100, "%"},
            {"Pre-delay", K::Linear, 0, 200, 10, "ms"},
            {"Wet", K::Linear, 0, 100, 25, "%"},
            {"Dry", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        static const int combs[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        static const int alls[4] = {556, 441, 341, 225};
        const double sc = rate / 44100.0;
        for (int c = 0; c < 2; ++c) {
            const int spread = c ? 23 : 0;
            for (int i = 0; i < 8; ++i) comb_[c][i].init(int((combs[i] + spread) * sc));
            for (int i = 0; i < 4; ++i) all_[c][i].init(int((alls[i] + spread) * sc));
        }
        pre_.assign(size_t(rate * .2) + 2, 0.f);
        preW_ = 0;
        wet_ = dry_ = -1;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const float fb = Get(kSize) / 100.f * .28f + .7f;
        const float damp = Get(kDamp) / 100.f * .4f;
        const float width = Get(kWidth) / 100.f;
        const float wetT = Get(kWet) / 100.f * 3.f, dryT = Get(kDry) / 100.f;
        if (wet_ < 0) { wet_ = wetT; dry_ = dryT; }
        const float glide = smoothCoef(.02f, rate_);
        const size_t preN = pre_.size();
        const size_t delay = std::min(preN - 1, size_t(Get(kPreDelay) / 1000.f * rate_));
        for (int i = 0; i < frames; ++i) {
            wet_ += (wetT - wet_) * glide;
            dry_ += (dryT - dry_) * glide;
            const float inL = lr[2 * i], inR = lr[2 * i + 1];
            pre_[preW_] = (inL + inR) * .015f;
            const float in = pre_[(preW_ + preN - delay) % preN];
            preW_ = (preW_ + 1) % preN;
            float out[2];
            for (int c = 0; c < 2; ++c) {
                float acc = 0;
                for (auto& cb : comb_[c]) acc += cb.process(in, fb, damp);
                for (auto& ap : all_[c]) acc = ap.process(acc);
                out[c] = acc;
            }
            const float w1 = wet_ * (width / 2 + .5f), w2 = wet_ * ((1 - width) / 2);
            lr[2 * i] = out[0] * w1 + out[1] * w2 + inL * dry_;
            lr[2 * i + 1] = out[1] * w1 + out[0] * w2 + inR * dry_;
        }
    }

private:
    struct Comb {
        std::vector<float> buf;
        size_t idx = 0;
        float store = 0;
        void init(int n) { buf.assign(size_t(std::max(n, 1)), 0.f); idx = 0; store = 0; }
        float process(float in, float fb, float damp)
        {
            const float out = buf[idx];
            store = out * (1 - damp) + store * damp;
            buf[idx] = in + store * fb;
            if (++idx >= buf.size()) idx = 0;
            return out;
        }
    };
    struct Allpass {
        std::vector<float> buf;
        size_t idx = 0;
        void init(int n) { buf.assign(size_t(std::max(n, 1)), 0.f); idx = 0; }
        float process(float in)
        {
            const float b = buf[idx];
            buf[idx] = in + b * .5f;
            if (++idx >= buf.size()) idx = 0;
            return b - in;
        }
    };
    int rate_ = 48000;
    Comb comb_[2][8];
    Allpass all_[2][4];
    std::vector<float> pre_;
    size_t preW_ = 0;
    float wet_ = -1, dry_ = -1;
};

/* ------------------------------------------------------------ compressor */

// Feed-forward peak compressor, stereo linked, soft knee, gain smoothing in dB.
// Mix < 100 % gives parallel compression.
class Compressor : public Effect {
public:
    enum { kThreshold, kRatio, kAttack, kRelease, kKnee, kMakeup, kMix, kSidechain };

    const char* TypeId() const override { return "compressor"; }
    const char* Name() const override { return "Compressor"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Threshold", K::Linear, -60, 0, -18, "dB"},
            {"Ratio", K::Log, 1, 20, 4, ":1"},
            {"Attack", K::Log, .1f, 100, 10, "ms"},
            {"Release", K::Log, 10, 1000, 120, "ms"},
            {"Knee", K::Linear, 0, 12, 6, "dB"},
            {"Makeup", K::Linear, 0, 24, 0, "dB"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Sidechain", K::SidechainRef, 0, float(kMaxSidechainId), 0},
        };
        return ps;
    }
    void Prepare(int rate) override { rate_ = rate; env_ = 0; key_ = 0; }
    void Process(float* lr, int frames, const FxContext& ctx) override
    {
        // Sidechain: the detector follows the Sidechain's control value (ramped across the block)
        // instead of this signal; without a live Sidechain it compresses its own input
        const int sc = int(Get(kSidechain));
        float keyNow = 0;
        const bool keyed = sc > 0 && SidechainRead(sc, ctx.block, keyNow);
        scState_.store(sc == 0 ? 0 : keyed ? 1 : 2, std::memory_order_relaxed);
        const float key0 = key_;
        if (keyed) key_ = keyNow;
        const float t = Get(kThreshold), r = Get(kRatio), w = Get(kKnee), mix = Get(kMix) / 100.f;
        const float makeup = Get(kMakeup);
        const float att = 1.f - smoothCoef(Get(kAttack) / 1000.f, rate_);
        const float rel = 1.f - smoothCoef(Get(kRelease) / 1000.f, rate_);
        float most = 0;
        for (int i = 0; i < frames; ++i) {
            const float l = lr[2 * i], rr = lr[2 * i + 1];
            const float level = keyed ? key0 + (key_ - key0) * float(i + 1) / float(frames) : std::max(std::fabs(l), std::fabs(rr));
            const float x = 20.f * std::log10(level + 1e-9f);
            float y = x; // static curve
            const float over = x - t;
            if (2 * over > w) y = t + over / r;
            else if (w > 0 && 2 * std::fabs(over) <= w) y = x + (1.f / r - 1.f) * (over + w / 2) * (over + w / 2) / (2 * w);
            const float gr = y - x; // <= 0
            env_ = gr < env_ ? att * env_ + (1 - att) * gr : rel * env_ + (1 - rel) * gr;
            most = std::min(most, env_);
            const float g = dbToGain(env_ + makeup);
            lr[2 * i] = l * (1 - mix) + l * g * mix;
            lr[2 * i + 1] = rr * (1 - mix) + rr * g * mix;
        }
        // the meter holds the deepest reduction and falls back like a VU
        const float shown = gr_.load(std::memory_order_relaxed);
        gr_.store(std::min(most, shown * .9f), std::memory_order_relaxed);
    }
    std::string Status() const override
    {
        char b[64];
        const int st = scState_.load(std::memory_order_relaxed);
        std::snprintf(b, sizeof b, "GR %5.1f dB%s", gr_.load(std::memory_order_relaxed),
                      st == 1 ? "  keyed" : st == 2 ? "  (sidechain not found)" : "");
        return b;
    }

private:
    int rate_ = 48000;
    float env_ = 0, key_ = 0;
    std::atomic<float> gr_{0};
    std::atomic<int> scState_{0}; // 0 off, 1 keyed, 2 selected but not found
};

/* ------------------------------------------------------------ distortion */

// Waveshaper: drive -> curve -> tone (low-pass) -> output, with dry/wet mix.
class Distortion : public Effect {
public:
    enum { kMode, kDrive, kTone, kOutput, kMix };

    const char* TypeId() const override { return "distortion"; }
    const char* Name() const override { return "Distortion"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Mode", K::Choice, 0, 3, 0, "", {"Soft", "Hard", "Fuzz", "Fold"}},
            {"Drive", K::Linear, 0, 40, 12, "dB"},
            {"Tone", K::Log, 500, 20000, 8000, "Hz"},
            {"Output", K::Linear, -24, 6, -6, "dB"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        drive_ = out_ = mix_ = -1;
        for (int c = 0; c < 2; ++c) lp_[c] = dcX_[c] = dcY_[c] = 0;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const int mode = int(Get(kMode));
        const float driveT = dbToGain(Get(kDrive)), outT = dbToGain(Get(kOutput)), mixT = Get(kMix) / 100.f;
        if (drive_ < 0) { drive_ = driveT; out_ = outT; mix_ = mixT; }
        const float glide = smoothCoef(.02f, rate_);
        const float tone = 1.f - std::exp(-2.f * kPi * Get(kTone) / rate_);
        const float dcR = 1.f - 2.f * kPi * 10.f / rate_; // 10 Hz DC blocker (fuzz is asymmetric)
        for (int i = 0; i < frames; ++i) {
            drive_ += (driveT - drive_) * glide;
            out_ += (outT - out_) * glide;
            mix_ += (mixT - mix_) * glide;
            for (int c = 0; c < 2; ++c) {
                const float dry = lr[2 * i + c];
                const float x = dry * drive_;
                float y;
                switch (mode) {
                case 1: y = std::clamp(x, -1.f, 1.f); break;
                case 2: y = std::tanh(x + .4f) - std::tanh(.4f); break;
                case 3: y = std::sin(x * kPi / 2); break;
                default: y = std::tanh(x); break;
                }
                const float dc = y - dcX_[c] + dcR * dcY_[c];
                dcX_[c] = y;
                dcY_[c] = dc;
                lp_[c] += (dc - lp_[c]) * tone;
                lr[2 * i + c] = dry * (1 - mix_) + lp_[c] * out_ * mix_;
            }
        }
    }

private:
    int rate_ = 48000;
    float drive_ = -1, out_ = -1, mix_ = -1;
    float lp_[2] = {}, dcX_[2] = {}, dcY_[2] = {};
};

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

// Several delayed copies whose delay times wobble on sine LFOs (spread across the voices and
// between left and right), mixed with the dry signal: thickens and widens.
class Chorus : public Effect {
public:
    enum { kRate, kDepth, kDelay, kVoices, kWidth, kMix };

    const char* TypeId() const override { return "chorus"; }
    const char* Name() const override { return "Chorus"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Rate", K::Log, .05f, 5, .8f, "Hz"},
            {"Depth", K::Linear, 0, 100, 50, "%"},
            {"Delay", K::Linear, 5, 30, 12, "ms"},
            {"Voices", K::Choice, 0, 2, 1, "", {"1", "2", "3"}},
            {"Width", K::Linear, 0, 100, 100, "%"},
            {"Mix", K::Linear, 0, 100, 50, "%"},
        };
        return ps;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        for (auto& l : line_) l.init(size_t(rate * .05) + 4); // 30 ms base + 4 ms swing fits in 50 ms
        phase_ = 0;
        delay_ = depth_ = mix_ = -1;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const int voices = std::clamp(int(Get(kVoices)), 0, 2) + 1;
        const float inc = 2 * kPi * Get(kRate) / rate_;
        const float spread = Get(kWidth) / 100.f * kPi / 2; // up to 90 degrees between left and right
        const float delayT = Get(kDelay) / 1000.f * rate_, depthT = Get(kDepth) / 100.f * .004f * rate_, mixT = Get(kMix) / 100.f;
        if (delay_ < 0) { delay_ = delayT; depth_ = depthT; mix_ = mixT; }
        const float glide = smoothCoef(.05f, rate_);
        for (int i = 0; i < frames; ++i) {
            delay_ += (delayT - delay_) * glide;
            depth_ += (depthT - depth_) * glide;
            mix_ += (mixT - mix_) * glide;
            for (int c = 0; c < 2; ++c) {
                const float x = lr[2 * i + c];
                float wet = 0;
                for (int v = 0; v < voices; ++v) {
                    const float ph = phase_ + 2 * kPi * v / voices + (c ? spread : 0);
                    wet += line_[c].read(delay_ + depth_ * std::sin(ph));
                }
                line_[c].push(x);
                // equal-power crossfade: the delayed copies partly cancel the dry signal, a linear mix would dip
                lr[2 * i + c] = x * std::cos(mix_ * kPi / 2) + wet / voices * std::sin(mix_ * kPi / 2);
            }
            phase_ += inc;
            if (phase_ > 2 * kPi) phase_ -= 2 * kPi;
        }
    }

private:
    int rate_ = 48000;
    ModLine line_[2];
    float phase_ = 0, delay_ = -1, depth_ = -1, mix_ = -1;
};

// A very short delay swept by a triangle LFO, fed back into itself: the moving comb-filter
// "jet" sweep. Negative feedback gives the hollow variant. The sweep can follow the tempo.
class Flanger : public Effect {
public:
    enum { kRate, kSync, kDepth, kDelay, kFeedback, kStereo, kMix };

    const char* TypeId() const override { return "flanger"; }
    const char* Name() const override { return "Flanger"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Rate", K::Log, .02f, 5, .25f, "Hz", {}, kSync},
            {"Sync", K::Choice, 0, 5, 0, "", {"Off", "1/4", "1/2", "1 bar", "2 bars", "4 bars"}},
            {"Depth", K::Linear, 0, 100, 70, "%"},
            {"Delay", K::Linear, .1f, 10, 1, "ms"},
            {"Feedback", K::Linear, -95, 95, 50, "%"},
            {"Stereo", K::Linear, 0, 100, 50, "%"},
            {"Mix", K::Linear, 0, 100, 50, "%"},
        };
        return ps;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        for (auto& l : line_) l.init(size_t(rate * .02) + 4); // 10 ms base + 5 ms sweep
        phase_ = 0;
        delay_ = depth_ = mix_ = -1;
    }
    void Process(float* lr, int frames, const FxContext& ctx) override
    {
        static const double kBeats[] = {0, 1, 2, 4, 8, 16};
        const int sync = std::clamp(int(Get(kSync)), 0, 5);
        const double hz = sync ? std::max(ctx.bpm, 1.0) / 60.0 / kBeats[sync] : Get(kRate);
        const float inc = float(hz / rate_); // phase in cycles 0..1
        const float offset = Get(kStereo) / 100.f * .5f; // up to half a cycle between left and right
        const float delayT = Get(kDelay) / 1000.f * rate_, depthT = Get(kDepth) / 100.f * .005f * rate_;
        const float mixT = Get(kMix) / 100.f, fb = Get(kFeedback) / 100.f;
        if (delay_ < 0) { delay_ = delayT; depth_ = depthT; mix_ = mixT; }
        const float glide = smoothCoef(.05f, rate_);
        for (int i = 0; i < frames; ++i) {
            delay_ += (delayT - delay_) * glide;
            depth_ += (depthT - depth_) * glide;
            mix_ += (mixT - mix_) * glide;
            for (int c = 0; c < 2; ++c) {
                float ph = phase_ + (c ? offset : 0);
                ph -= std::floor(ph);
                const float tri = ph < .5f ? ph * 2 : 2 - ph * 2; // 0..1..0
                const float x = lr[2 * i + c];
                const float d = line_[c].read(1.0 + delay_ + depth_ * tri);
                // the feedback saturates (tanh): linear for normal levels, but high feedback can not run away
                line_[c].push(x + std::tanh(d * fb));
                lr[2 * i + c] = x * (1 - mix_) + d * mix_;
            }
            phase_ += inc;
            if (phase_ >= 1) phase_ -= 1;
        }
    }

private:
    int rate_ = 48000;
    ModLine line_[2];
    float phase_ = 0, delay_ = -1, depth_ = -1, mix_ = -1;
};

// Pitch vibrato: the signal is read from a delay line whose length follows an LFO, so the
// pitch rises and falls with the LFO's slope. Depth is given in cents and turned into the delay
// swing from the rate and shape, so the pitch deviation stays the same at any speed. The shape
// is the delay curve: Sine = classic vibrato, Triangle = two alternating pitches (trill-like),
// Saw = steady detune with a jump, Square = pitch blips, Random = drifting tape-like wobble.
// Smooth rounds the hard edges. Channels picks stereo (L/R with an LFO offset), mid only or
// side only (the other part is delayed by the same average time so they stay aligned).
class Vibrato : public Effect {
public:
    enum { kRate, kSync, kDepth, kShape, kSmooth, kStereo, kChannels, kMix };
    enum Shape { Sine, Triangle, Square, SawUp, SawDown, Random };

    const char* TypeId() const override { return "vibrato"; }
    const char* Name() const override { return "Vibrato"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Rate", K::Log, .1f, 20, 5, "Hz", {}, kSync},
            {"Sync", K::Choice, 0, 5, 0, "", {"Off", "1/16", "1/8", "1/4", "1/2", "1 bar"}},
            {"Depth", K::Log, 1, 200, 25, "ct"},
            {"Shape", K::Choice, 0, 5, 0, "", {"Sine", "Triangle", "Square", "Saw up", "Saw down", "Random"}},
            {"Smooth", K::Linear, 0, 100, 0, "%"},
            {"Stereo", K::Linear, 0, 100, 0, "%"},
            {"Channels", K::Choice, 0, 2, 0, "", {"Stereo", "Mid", "Side"}},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        for (auto& l : line_) l.init(size_t(rate * .25) + 8); // up to 250 ms swing
        phase_ = 0;
        amp_ = mix_ = -1;
        for (int c = 0; c < 2; ++c) { smooth_[c] = 0; rndPrev_[c] = 0; rndNext_[c] = 0; lastPh_[c] = 0; }
        seed_ = 0x9E3779B9u;
    }
    void Process(float* lr, int frames, const FxContext& ctx) override
    {
        static const double kBeats[] = {0, .25, .5, 1, 2, 4};
        const int sync = std::clamp(int(Get(kSync)), 0, 5);
        const double hz = sync ? std::max(ctx.bpm, 1.0) / 60.0 / kBeats[sync] : Get(kRate);
        const Shape shape = Shape(std::clamp(int(Get(kShape)), 0, 5));
        // Square jumps: it always gets some smoothing, so a jump is a short pitch blip, not a click.
        // (Saw does not jump: at the wrap the old read position keeps going and crossfades out.)
        const bool saw = shape == SawUp || shape == SawDown;
        float sm = saw ? 0.f : Get(kSmooth) / 100.f;
        if (shape == Square) sm = std::max(sm, .1f);
        const double tau = sm * .25 / hz; // smoothing time constant, seconds
        const float smoothK = sm > 0 ? smoothCoef(float(tau), rate_) : 1.f;
        // delay swing A (seconds) so the steepest slope gives the requested pitch: the slope r of the
        // delay curve plays 1 + r going one way and 1 - r the other, so r splits the depth evenly
        const double c = Get(kDepth) / 1200.0;
        const double r = (std::pow(2.0, c) - std::pow(2.0, -c)) / 2;
        double swing; // seconds
        switch (shape) {
        case Triangle: swing = r / (4 * hz); break;              // slope 4 * hz * A
        case SawUp: case SawDown: swing = r / (2 * hz); break;   // slope 2 * hz * A on the ramp
        case Square: swing = r * tau / 2; break;                 // smoothed edge of a 2 * A step: 2 * A / tau
        default: swing = r / (2 * 3.14159265 * hz); break;       // sine (and random, roughly)
        }
        const float maxA = (float(line_[0].buf.size()) - 8) / 4; // saw needs up to 4 * A
        const float ampT = std::min(maxA, float(swing * rate_));
        const float mixT = Get(kMix) / 100.f;
        if (amp_ < 0) { amp_ = ampT; mix_ = mixT; }
        const float glide = smoothCoef(.05f, rate_);
        const float offset = Get(kStereo) / 100.f * .5f;
        const int mode = std::clamp(int(Get(kChannels)), 0, 2);
        const float inc = float(hz / rate_);

        for (int i = 0; i < frames; ++i) {
            amp_ += (ampT - amp_) * glide;
            mix_ += (mixT - mix_) * glide;
            const float dryL = lr[2 * i], dryR = lr[2 * i + 1];
            float a, b; // the two processed signals: L/R, or mid/side
            if (mode == 0) { a = dryL; b = dryR; }
            else { a = (dryL + dryR) * .5f; b = (dryL - dryR) * .5f; }
            line_[0].push(a);
            line_[1].push(b);
            float out[2];
            for (int c = 0; c < 2; ++c) {
                const bool modulated = mode == 0 || (mode == 1 ? c == 0 : c == 1);
                if (!modulated) { out[c] = line_[c].readCubic(2 + amp_ * (shape == SawDown ? 2 : 1)); continue; } // aligned
                float ph = phase_ + (mode == 0 && c ? offset : 0);
                ph -= std::floor(ph);
                float v = lfo(shape, ph, c);
                if (saw) {
                    // delay ramps by 2 * A per cycle; Saw down sits 2 * A higher so its continuation stays >= 0
                    const float base = shape == SawDown ? 2.f : 0.f, cont = shape == SawUp ? 2.f : -2.f;
                    const float now = line_[c].readCubic(2 + amp_ * (base + 1 + v));
                    constexpr float xf = .15f; // crossfade over the first 15 % of the cycle
                    if (ph < xf) {
                        const float old = line_[c].readCubic(2 + amp_ * (base + 1 + v + cont));
                        const float g = ph / xf * kPi / 2;
                        out[c] = old * std::cos(g) + now * std::sin(g);
                    } else out[c] = now;
                    continue;
                }
                smooth_[c] += (v - smooth_[c]) * smoothK;
                out[c] = line_[c].readCubic(2 + amp_ * (1 + smooth_[c]));
            }
            float wetL = out[0], wetR = out[1];
            if (mode != 0) { wetL = out[0] + out[1]; wetR = out[0] - out[1]; }
            const float gd = std::cos(mix_ * kPi / 2), gw = std::sin(mix_ * kPi / 2);
            lr[2 * i] = dryL * gd + wetL * gw;
            lr[2 * i + 1] = dryR * gd + wetR * gw;
            phase_ += inc;
            if (phase_ >= 1) phase_ -= 1;
        }
    }

private:
    float lfo(Shape s, float ph, int c) // -1..1
    {
        switch (s) {
        case Triangle: return ph < .5f ? ph * 4 - 1 : 3 - ph * 4;
        case Square: return ph < .5f ? 1.f : -1.f;
        case SawUp: return ph * 2 - 1;
        case SawDown: return 1 - ph * 2;
        case Random: {
            if (ph < lastPh_[c]) { // new cycle: next random target
                rndPrev_[c] = rndNext_[c];
                seed_ = seed_ * 1664525u + 1013904223u;
                rndNext_[c] = float(seed_ >> 8) / float(1u << 24) * 2 - 1;
            }
            lastPh_[c] = ph;
            const float t = (1 - std::cos(ph * kPi)) * .5f; // cosine ease between the targets
            return rndPrev_[c] + (rndNext_[c] - rndPrev_[c]) * t;
        }
        default: return std::sin(ph * 2 * kPi);
        }
    }

    int rate_ = 48000;
    ModLine line_[2];
    float phase_ = 0, amp_ = -1, mix_ = -1;
    float smooth_[2] = {}, rndPrev_[2] = {}, rndNext_[2] = {}, lastPh_[2] = {};
    uint32_t seed_ = 0x9E3779B9u;
};

/* ------------------------------------------------------------ stereo expander */

// Mid/side stereo widener. Only the side signal is changed, so the mono sum L + R stays the
// same at any setting (mono-compatible). Width scales the existing side; Expand adds a delayed
// copy of the mid into the side, which widens even mono sources; Bass mono high-passes the
// side so the low end stays centred; Auto gain keeps the loudness of the input. The header
// shows the stereo correlation: +1 mono, 0 wide, negative = out of phase (mono problems).
class StereoExpander : public Effect {
public:
    enum { kWidth, kExpand, kDelay, kBassMono, kAutoGain };

    const char* TypeId() const override { return "stereo"; }
    const char* Name() const override { return "Stereo Expander"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Width", K::Linear, 0, 200, 130, "%"},
            {"Expand", K::Linear, 0, 100, 0, "%"},
            {"Delay", K::Linear, 1, 30, 12, "ms"},
            {"Bass mono", K::Log, 20, 500, 120, "Hz"},
            {"Auto gain", K::Toggle, 0, 1, 1},
        };
        return ps;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        line_.init(size_t(rate * .035) + 4);
        width_ = expand_ = delay_ = -1;
        hp1_ = hp2_ = 0;
        eIn_ = eOut_ = 1e-6f;
        gain_ = 1;
        cLR_ = cLL_ = cRR_ = 0;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const float widthT = Get(kWidth) / 100.f, expandT = Get(kExpand) / 100.f, delayT = Get(kDelay) / 1000.f * rate_;
        if (width_ < 0) { width_ = widthT; expand_ = expandT; delay_ = delayT; }
        const float glide = smoothCoef(.05f, rate_);
        // high-pass on the side (state-variable, Q 0.707); 20 Hz = off
        const float fc = Get(kBassMono);
        const bool bassMono = fc > 20.5f;
        const float g = std::tan(kPi * fc / rate_), k = 1.41421356f;
        const float a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
        const bool agc = Get(kAutoGain) >= .5f;
        const float eCoef = smoothCoef(.3f, rate_), gCoef = smoothCoef(.2f, rate_);
        for (int i = 0; i < frames; ++i) {
            width_ += (widthT - width_) * glide;
            expand_ += (expandT - expand_) * glide;
            delay_ += (delayT - delay_) * glide;
            const float l = lr[2 * i], r = lr[2 * i + 1];
            const float m = (l + r) * .5f, sd = (l - r) * .5f;
            line_.push(m);
            float s2 = sd * width_ + line_.read(1 + delay_) * expand_;
            if (bassMono) {
                const float v3 = s2 - hp2_;
                const float v1 = a1 * hp1_ + a2 * v3;
                const float v2 = hp2_ + a2 * hp1_ + a3 * v3;
                hp1_ = 2 * v1 - hp1_;
                hp2_ = 2 * v2 - hp2_;
                s2 = s2 - k * v1 - v2; // high-pass output
            }
            float ol = m + s2, orr = m - s2;
            if (agc) { // match the output's power to the input's (slow, so it does not pump)
                eIn_ += (l * l + r * r - eIn_) * eCoef;
                eOut_ += (ol * ol + orr * orr - eOut_) * eCoef;
                const float target = std::clamp(std::sqrt((eIn_ + 1e-9f) / (eOut_ + 1e-9f)), .25f, 2.f);
                gain_ += (target - gain_) * gCoef;
            } else gain_ += (1 - gain_) * gCoef;
            ol *= gain_;
            orr *= gain_;
            lr[2 * i] = ol;
            lr[2 * i + 1] = orr;
            cLR_ += (ol * orr - cLR_) * eCoef;
            cLL_ += (ol * ol - cLL_) * eCoef;
            cRR_ += (orr * orr - cRR_) * eCoef;
        }
        const float den = std::sqrt(cLL_ * cRR_);
        corr_.store(den > 1e-9f ? std::clamp(cLR_ / den, -1.f, 1.f) : 1.f, std::memory_order_relaxed);
    }
    std::string Status() const override
    {
        char b[32];
        std::snprintf(b, sizeof b, "corr %+.2f", corr_.load(std::memory_order_relaxed));
        return b;
    }

private:
    int rate_ = 48000;
    ModLine line_;
    float width_ = -1, expand_ = -1, delay_ = -1;
    float hp1_ = 0, hp2_ = 0;
    float eIn_ = 1e-6f, eOut_ = 1e-6f, gain_ = 1;
    float cLR_ = 0, cLL_ = 0, cRR_ = 0;
    std::atomic<float> corr_{1};
};

/* ------------------------------------------------------------ note effects */

// Arpeggiator: plays the held notes one after another (or as a chord) at a tempo-synced rate.
// While the song plays the steps sit on the beat grid; when stopped it runs from the first key.
// Gate 100 % ties the notes (the next one starts before the previous ends), so a Note Glide
// after it slides between them.
class Arpeggiator : public Effect {
public:
    enum { kRate, kPattern, kOctaves, kGate, kSwing, kVelMode, kVelocity, kLatch };
    enum Pattern { Up, Down, UpDown, DownUp, Random, AsPlayed, Chord };

    const char* TypeId() const override { return "arp"; }
    const char* Name() const override { return "Arpeggiator"; }
    bool IsNoteFx() const override { return true; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Rate", K::Choice, 0, 5, 3, "", {"1/4", "1/8", "1/8 T", "1/16", "1/16 T", "1/32"}},
            {"Pattern", K::Choice, 0, 6, 0, "", {"Up", "Down", "Up-Down", "Down-Up", "Random", "As played", "Chord"}},
            {"Octaves", K::Choice, 0, 3, 0, "", {"1", "2", "3", "4"}},
            {"Gate", K::Linear, 10, 100, 60, "%"},
            {"Swing", K::Linear, 0, 75, 0, "%"},
            {"Velocity", K::Choice, 0, 1, 0, "", {"As played", "Fixed"}},
            {"Fixed vel.", K::Linear, 1, 127, 100, ""},
            {"Latch", K::Toggle, 0, 1, 0},
        };
        return ps;
    }
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override { nHeld_ = down_ = nSound_ = 0; step_ = 0; running_ = false; clock_ = 0; offIn_ = -1; }

    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override
    {
        const bool latch = Get(kLatch) >= .5f;
        for (int i = 0; i < in.size(); ++i) {
            const NoteEv& e = in[i];
            if (e.on) {
                if (latch && down_ == 0) nHeld_ = 0; // latched: a new chord replaces the old one
                ++down_;
                if (find(e.key) < 0 && nHeld_ < kMaxHeld) held_[nHeld_++] = {e.key, e.vel, ++order_};
            } else {
                down_ = std::max(0, down_ - 1);
                if (!latch) remove(e.key);
            }
        }
        if (!latch && down_ == 0) nHeld_ = 0;
        if (nHeld_ == 0) { // nothing to play
            releaseAll(out);
            running_ = false;
            step_ = 0;
            return;
        }
        static const double kStep[6] = {1, .5, 1.0 / 3, .25, 1.0 / 6, .125}; // beats
        const double step = kStep[std::clamp(int(Get(kRate)), 0, 5)];
        const double spb = rate_ * 60.0 / std::max(ctx.bpm, 1.0); // samples per beat
        const double swing = Get(kSwing) / 100.0 * .5;           // odd steps come later by this share of a step
        // a running note ends at its gate time (unless tied: gate 100 %)
        if (offIn_ >= 0) {
            offIn_ -= frames;
            if (offIn_ < 0) releaseAll(out);
        }
        bool fire = false;
        if (!running_) { running_ = true; fire = true; clock_ = 0; } // start at once
        else if (ctx.playing) { // step boundaries on the song grid
            const double a = ctx.beat, b = a + frames / spb;
            const long k0 = long(std::floor(a / step)) - 1;
            for (long k = k0; k <= k0 + 3; ++k) {
                const double t = k * step + ((k & 1) ? swing * step : 0);
                if (t >= a && t < b) fire = true;
            }
        } else { // free clock
            clock_ += frames;
            const double len = step * spb * ((step_ & 1) ? 1 + 2 * swing : 1 - 2 * swing) ; // long-short pairs
            if (clock_ >= std::max(len, 1.0)) { clock_ -= len; fire = true; }
        }
        if (!fire) return;
        playStep(out, step * spb);
    }

private:
    static constexpr int kMaxHeld = 32;
    struct Held { int key, vel; unsigned order; };

    int find(int key) const
    {
        for (int i = 0; i < nHeld_; ++i)
            if (held_[i].key == key) return i;
        return -1;
    }
    void remove(int key)
    {
        const int i = find(key);
        if (i < 0) return;
        for (int k = i; k + 1 < nHeld_; ++k) held_[k] = held_[k + 1];
        --nHeld_;
    }
    void releaseAll(NoteBuf& out)
    {
        for (int i = 0; i < nSound_; ++i) out.push({false, sound_[i], 0});
        nSound_ = 0;
        offIn_ = -1;
    }
    void playStep(NoteBuf& out, double stepSamples)
    {
        const int pattern = std::clamp(int(Get(kPattern)), 0, 6), octaves = std::clamp(int(Get(kOctaves)), 0, 3) + 1;
        const bool fixedVel = Get(kVelMode) >= .5f;
        const int fixed = int(Get(kVelocity));
        // the notes of one cycle: by pitch (or in the order played), repeated per octave
        Held sorted[kMaxHeld];
        std::copy(held_, held_ + nHeld_, sorted);
        if (pattern == AsPlayed) std::sort(sorted, sorted + nHeld_, [](const Held& a, const Held& b) { return a.order < b.order; });
        else std::sort(sorted, sorted + nHeld_, [](const Held& a, const Held& b) { return a.key < b.key; });
        Held seq[kMaxHeld * 4];
        int n = 0;
        for (int o = 0; o < octaves; ++o)
            for (int i = 0; i < nHeld_; ++i)
                if (sorted[i].key + 12 * o <= 127) seq[n++] = {sorted[i].key + 12 * o, sorted[i].vel, 0};
        if (n == 0) return;
        int next[kMaxHeld];
        int count = 0;
        if (pattern == Chord) { // the whole chord, moving up an octave each step
            const int o = int(step_ % unsigned(octaves));
            for (int i = 0; i < nHeld_ && count < kMaxHeld; ++i)
                if (sorted[i].key + 12 * o <= 127) next[count++] = i;
            for (int i = 0; i < count; ++i) next[i] = next[i] + o * nHeld_; // index into seq
        } else {
            int idx;
            const unsigned s = step_;
            const int period = std::max(1, 2 * n - 2);
            switch (pattern) {
            case Down: idx = n - 1 - int(s % unsigned(n)); break;
            case UpDown: { const int p = int(s % unsigned(period)); idx = n == 1 ? 0 : p < n ? p : period - p; break; }
            case DownUp: { const int p = int(s % unsigned(period)); idx = n == 1 ? 0 : n - 1 - (p < n ? p : period - p); break; }
            case Random: rng_ = rng_ * 1664525u + 1013904223u; idx = int((rng_ >> 8) % unsigned(n)); break;
            default: idx = int(s % unsigned(n)); break; // Up, As played
            }
            next[count++] = idx;
        }
        ++step_;
        const bool tie = Get(kGate) >= 99.5f;
        if (!tie) releaseAll(out); // gate < 100 %: the previous note is over (normally already)
        int old[kMaxHeld], nOld = 0;
        if (tie) { std::copy(sound_, sound_ + nSound_, old); nOld = nSound_; }
        nSound_ = 0;
        for (int i = 0; i < count; ++i) {
            const Held& h = seq[std::min(next[i], n - 1)];
            out.push({true, h.key, fixedVel ? fixed : h.vel});
            sound_[nSound_++] = h.key;
        }
        for (int i = 0; i < nOld; ++i) { // tied: the old note ends after the new one started
            bool still = false;
            for (int k = 0; k < nSound_; ++k) still |= sound_[k] == old[i];
            if (!still) out.push({false, old[i], 0});
        }
        offIn_ = tie ? -1 : Get(kGate) / 100.0 * stepSamples;
    }

    int rate_ = 48000;
    Held held_[kMaxHeld];
    int nHeld_ = 0, down_ = 0;
    unsigned order_ = 0, step_ = 0, rng_ = 12345;
    int sound_[kMaxHeld];
    int nSound_ = 0;
    bool running_ = false;
    double clock_ = 0, offIn_ = -1;
};

// Note Glide: makes the channel monophonic and slides the pitch from note to note. Legato: only
// when the new note starts while the previous is still held; Always: from the last note played.
// Releasing the newest key slides back to the one still held (mono-synth style).
class NoteGlide : public Effect {
public:
    enum { kTime, kSync, kMode };

    const char* TypeId() const override { return "glide"; }
    const char* Name() const override { return "Note Glide"; }
    bool IsNoteFx() const override { return true; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Time", K::Log, 5, 2000, 120, "ms", {}, kSync},
            {"Sync", K::Choice, 0, 4, 0, "", {"Off", "1/32", "1/16", "1/8", "1/4"}},
            {"Mode", K::Choice, 0, 1, 0, "", {"Legato", "Always"}},
        };
        return ps;
    }
    void Prepare(int) override { NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override { n_ = 0; sounding_ = -1; last_ = -1; }

    void Notes(const NoteBuf& in, NoteBuf& out, int, const FxContext& ctx) override
    {
        static const double kBeats[5] = {0, .125, .25, .5, 1};
        const int sync = std::clamp(int(Get(kSync)), 0, 4);
        const float ms = sync ? float(kBeats[sync] * 60000.0 / std::max(ctx.bpm, 1.0)) : Get(kTime);
        const bool always = Get(kMode) >= .5f;
        for (int i = 0; i < in.size(); ++i) {
            const NoteEv& e = in[i];
            if (e.on) {
                remove(e.key);
                if (n_ < kMax) stack_[n_++] = {e.key, e.vel};
                NoteEv o = e;
                if (sounding_ >= 0) { o.from = sounding_; o.glideMs = ms; }        // legato slide
                else if (always && last_ >= 0) { o.from = last_; o.glideMs = ms; } // slide from the last note
                out.push(o);
                sounding_ = last_ = e.key;
            } else {
                remove(e.key);
                if (e.key != sounding_) continue; // a key that was glided away from: nothing sounds there
                if (n_ > 0) { // back to the newest key still held
                    const Key k = stack_[n_ - 1];
                    out.push({true, k.key, k.vel, sounding_, ms});
                    sounding_ = last_ = k.key;
                } else {
                    out.push({false, e.key, 0});
                    sounding_ = -1;
                }
            }
        }
    }

private:
    static constexpr int kMax = 32;
    struct Key { int key, vel; };
    void remove(int key)
    {
        for (int i = 0; i < n_; ++i)
            if (stack_[i].key == key) { for (int k = i; k + 1 < n_; ++k) stack_[k] = stack_[k + 1]; --n_; return; }
    }
    Key stack_[kMax];
    int n_ = 0, sounding_ = -1, last_ = -1;
};

/* ------------------------------------------------------------ note random */

// Note Random: each note has a Chance of moving by a random step (1..Choices) times Interval
// semitones; Mode Random picks the step at random, Alt goes through the steps in order. Sign:
// up (Add), down (Sub) or either (Bi; in Alt mode it alternates). A note-off ends the note its
// key started, wherever it went. The header shows the last move.
class NoteRandom : public Effect {
public:
    enum { kChance, kChoices, kInterval, kMode, kSign };

    NoteRandom() { NotesReset(); }
    const char* TypeId() const override { return "noterandom"; }
    const char* Name() const override { return "Note Random"; }
    bool IsNoteFx() const override { return true; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<const char*> counts = [] {
            static std::vector<std::string> n;
            std::vector<const char*> out;
            for (int i = 1; i <= 24; ++i) n.push_back(std::to_string(i));
            for (const auto& s : n) out.push_back(s.c_str());
            return out;
        }();
        static const std::vector<const char*> steps = [] {
            static std::vector<std::string> n;
            std::vector<const char*> out;
            for (int i = 1; i <= 24; ++i) n.push_back(std::to_string(i) + (i == 12 ? " st (octave)" : i == 7 ? " st (fifth)" : " st"));
            for (const auto& s : n) out.push_back(s.c_str());
            return out;
        }();
        static const std::vector<ParamInfo> ps = {
            {"Chance", K::Linear, 0, 100, 50, "%"},
            {"Choices", K::Choice, 0, 23, 0, "", counts},
            {"Interval", K::Choice, 0, 23, 11, "", steps},
            {"Mode", K::Choice, 0, 1, 0, "", {"Random", "Alt"}},
            {"Sign", K::Choice, 0, 2, 0, "", {"Add", "Sub", "Bi"}},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Octave up sometimes", {{kChance, 30}, {kChoices, 0}, {kInterval, 11}, {kSign, 0}}},
            {"Octave jumps both ways", {{kChance, 40}, {kChoices, 0}, {kInterval, 11}, {kSign, 2}}},
            {"Fifths and octaves", {{kChance, 50}, {kChoices, 1}, {kInterval, 6}, {kSign, 0}}},
            {"Wide random (2 octaves)", {{kChance, 70}, {kChoices, 23}, {kInterval, 0}, {kSign, 2}}},
            {"Alternating octave", {{kChance, 100}, {kChoices, 0}, {kInterval, 11}, {kMode, 1}, {kSign, 2}}},
            {"Climbing steps", {{kChance, 100}, {kChoices, 3}, {kInterval, 1}, {kMode, 1}, {kSign, 0}}},
            {"Subtle humanize (semitones)", {{kChance, 15}, {kChoices, 1}, {kInterval, 0}, {kSign, 2}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        const int m = last_.load(std::memory_order_relaxed);
        return m > 0 ? "+" + std::to_string(m) : m < 0 ? "\xe2\x88\x92" + std::to_string(-m) : std::string("0");
    }
    void Prepare(int) override { NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override
    {
        for (int& k : map_) k = -1;
        step_ = 0;
        flip_ = false;
        last_ = 0;
    }

    void Notes(const NoteBuf& in, NoteBuf& out, int, const FxContext&) override
    {
        const float chance = Get(kChance) / 100.f;
        const int choices = int(Get(kChoices)) + 1, interval = int(Get(kInterval)) + 1;
        const bool alt = Get(kMode) >= .5f;
        const int sign = int(Get(kSign));
        for (int i = 0; i < in.size(); ++i) {
            const NoteEv& e = in[i];
            if (e.key < 0 || e.key > 127) { out.push(e); continue; }
            if (!e.on) { // the note this key started
                NoteEv o = e;
                if (map_[e.key] >= 0) o.key = map_[e.key];
                map_[e.key] = -1;
                out.push(o);
                continue;
            }
            if (map_[e.key] >= 0) out.push({false, map_[e.key], 0}); // the key again: its last note ends first
            int move = 0;
            if (random() < chance) {
                int k;
                if (alt) { k = step_ % choices + 1; ++step_; }
                else k = 1 + int(random() * float(choices)) % choices;
                int s = sign == 0 ? 1 : sign == 1 ? -1 : 0;
                if (s == 0) {
                    if (alt) { s = flip_ ? -1 : 1; flip_ = !flip_; }
                    else s = random() < .5f ? 1 : -1;
                }
                move = s * k * interval;
                if (e.key + move < 0 || e.key + move > 127) move = 0; // off the keyboard: stays
            }
            NoteEv o = e;
            o.key = e.key + move;
            o.from = o.from >= 0 ? o.from + move : -1; // a glide comes with it
            map_[e.key] = o.key;
            last_.store(move, std::memory_order_relaxed);
            out.push(o);
        }
    }

private:
    float random()
    {
        seed_ = seed_ * 1664525u + 1013904223u;
        return float(seed_ >> 8) / 16777216.f; // 0..1
    }
    int map_[128];
    int step_ = 0;
    bool flip_ = false;
    uint32_t seed_ = 0x9e3779b9u;
    std::atomic<int> last_{0};
};

/* ------------------------------------------------------------ graphic eq */

// 10-band graphic EQ: one peaking filter (RBJ, about an octave wide) per ISO octave band, +-12 dB.
// The bands are set in the view (fxgeq); Output is a normal row.
class GraphicEq : public Effect {
public:
    static constexpr int kBands = 10;
    static constexpr int kOutput = kBands;

    const char* TypeId() const override { return "geq"; }
    const char* Name() const override { return "Graphic EQ"; }
    const char* ViewTag() const override { return "fxgeq"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"31", K::Linear, -12, 12, 0, "dB", {}, -1, true},   {"63", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"125", K::Linear, -12, 12, 0, "dB", {}, -1, true},  {"250", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"500", K::Linear, -12, 12, 0, "dB", {}, -1, true},  {"1k", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"2k", K::Linear, -12, 12, 0, "dB", {}, -1, true},   {"4k", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"8k", K::Linear, -12, 12, 0, "dB", {}, -1, true},   {"16k", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"Output", K::Linear, -12, 12, 0, "dB"},
        };
        return ps;
    }
    static float BandHz(int b)
    {
        static const float f[kBands] = {31.25f, 62.5f, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
        return f[b];
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        for (auto& bq : bq_) bq = Bq{};
        for (float& g : shown_) g = 1e9f; // force coefficients on the first block
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        for (int b = 0; b < kBands; ++b) {
            const float g = Get(b);
            if (g == shown_[b]) continue;
            shown_[b] = g;
            // RBJ cookbook peaking EQ, Q 1.41 (about one octave)
            const float A = std::pow(10.f, g / 40), w0 = 2 * kPi * std::min(BandHz(b), rate_ * .45f) / rate_;
            const float alpha = std::sin(w0) / (2 * 1.41f), cw = std::cos(w0), a0 = 1 + alpha / A;
            Bq& q = bq_[b];
            q.b0 = (1 + alpha * A) / a0;
            q.b1 = -2 * cw / a0;
            q.b2 = (1 - alpha * A) / a0;
            q.a1 = -2 * cw / a0;
            q.a2 = (1 - alpha / A) / a0;
            const bool active = std::fabs(g) > .01f;
            if (active && !q.active) q.z1[0] = q.z1[1] = q.z2[0] = q.z2[1] = 0; // no stale state when it comes back
            q.active = active;
        }
        const float out = dbToGain(Get(kOutput));
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) {
                float x = lr[2 * i + c];
                for (Bq& q : bq_) {
                    if (!q.active) continue;
                    const float y = q.b0 * x + q.z1[c];
                    q.z1[c] = q.b1 * x - q.a1 * y + q.z2[c];
                    q.z2[c] = q.b2 * x - q.a2 * y;
                    x = y;
                }
                lr[2 * i + c] = x * out;
            }
    }

private:
    struct Bq {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1[2] = {}, z2[2] = {};
        bool active = false;
    };
    int rate_ = 48000;
    Bq bq_[kBands];
    float shown_[kBands] = {};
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

/* ------------------------------------------------------------ preamp warmth */

// The Guitar Chorus's preamp as an effect of its own: a soft tanh saturation whose output is
// scaled back by the square root of the drive, so loud input keeps its level while quiet input
// gets a little lift and loud peaks round off. Bias shifts the curve off centre for even
// harmonics (the "tube" side), a DC blocker removes the offset that adds; Tone is a gentle high
// cut after the saturation.
class PreampWarmth : public Effect {
public:
    enum { kDrive, kBias, kTone, kMix, kOutput, kCount };

    const char* TypeId() const override { return "preamp"; }
    const char* Name() const override { return "Preamp Warmth"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Drive", K::Linear, 0, 100, 30, "%"},
            {"Bias", K::Linear, 0, 100, 20, "%"},
            {"Tone", K::Log, 2000, 20000, 12000, "Hz"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Output", K::Linear, -12, 12, 0, "dB"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Warm", {}},
            {"Clean glow", {{kDrive, 12}, {kBias, 10}, {kTone, 16000}}},
            {"Tube push", {{kDrive, 55}, {kBias, 45}, {kTone, 9000}}},
            {"Tape soft", {{kDrive, 40}, {kBias, 5}, {kTone, 7000}}},
            {"Crunch", {{kDrive, 90}, {kBias, 35}, {kTone, 6000}, {kOutput, -2}}},
            {"Parallel thick", {{kDrive, 80}, {kBias, 30}, {kMix, 40}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (Chan& c : ch_) c = Chan{};
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        const float fs = float(rate_);
        const float g = 1 + 3 * Get(kDrive) / 100.f; // as the Guitar Chorus's Drive
        // bias: up to a quarter of full scale; the offset flattens the curve's slope, which the
        // output makes up (so Bias changes the colour, not the level)
        const float b = Get(kBias) / 100.f * .25f, offset = std::tanh(g * b);
        const float slope = 1 - offset * offset; // sech^2 at the bias point
        const float outG = 1 / std::sqrt(g * slope); // half of the slope made up: at real levels the curve already bends
        const float tone = 1 - std::exp(-2 * kPi * Get(kTone) / fs); // one-pole low-pass
        const float dc = 1 - 2 * kPi * 10 / fs;                      // DC blocker at ~10 Hz
        const float mix = Get(kMix) / 100.f, out = std::pow(10.f, Get(kOutput) / 20);
        float peak = 0;
        auto shape = [&](float v) { return (std::tanh(g * (v + b)) - offset) * outG; };
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) {
                Chan& s = ch_[c];
                const float x = lr[2 * i + c];
                float y = s.os.Run(x, shape); // 2x oversampled (no aliasing)
                const float dry = s.os.DelayDry(x);
                const float hp = y - s.dcX + dc * s.dcY; // remove the bias offset
                s.dcX = y;
                s.dcY = hp;
                s.lp += (hp - s.lp) * tone;
                y = s.lp;
                peak = std::max(peak, std::fabs(g * (x + b)));
                lr[2 * i + c] = (dry * (1 - mix) + y * mix) * out;
            }
        drive_.store(std::tanh(peak), std::memory_order_relaxed);
    }

    std::string Status() const override
    {
        char b[48];
        std::snprintf(b, sizeof b, "saturation %3.0f %%", drive_.load(std::memory_order_relaxed) * 100);
        return b;
    }

private:
    struct Chan {
        float dcX = 0, dcY = 0, lp = 0;
        Oversample2x os;
    };
    int rate_ = 48000;
    Chan ch_[2];
    std::atomic<float> drive_{0};
};

/* ------------------------------------------------------------ green overdrive */

// The classic green overdrive pedal (1979), from its published circuit. The clipping stage is a
// non-inverting op-amp: gain 1 + (51 k + Drive pot) / 4.7 k, but the 4.7 k sits in series with
// 0.047 uF, so only frequencies above ~720 Hz get that gain (bass passes at unity: tight lows,
// the mid hump), and 51 pF across the drive pot rolls the top off more the higher the drive. Two
// diodes in the feedback loop clip the boosted part softly; the op-amp puts out the clean input
// plus that clipped part, which keeps the attack. Then the tone stage (a fixed 723 Hz low-pass,
// the Tone pot brings the highs back) and the output's own high-frequency roll-off. The 808 and
// the 9 differ in the output stage: the 9 is a little brighter and louder.
class GreenOverdrive : public Effect {
public:
    enum { kDrive, kTone, kLevel, kModel, kMix, kCount };

    const char* TypeId() const override { return "overdrive"; }
    const char* Name() const override { return "Green Overdrive"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Drive", K::Linear, 0, 100, 50, "%"},
            {"Tone", K::Linear, 0, 100, 50, "%"},
            {"Level", K::Linear, -24, 12, 0, "dB"},
            {"Model", K::Choice, 0, 1, 0, "", {"808", "9"}},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Classic", {}},
            {"Edge of breakup", {{kDrive, 15}, {kTone, 55}}},
            {"Lead boost", {{kDrive, 8}, {kTone, 65}, {kLevel, 6}}},
            {"Thick lead", {{kDrive, 75}, {kTone, 45}}},
            {"Max drive", {{kDrive, 100}, {kTone, 50}, {kLevel, -2}}},
            {"Dark blues", {{kDrive, 40}, {kTone, 25}}},
            {"Bright 9", {{kModel, 1}, {kDrive, 55}, {kTone, 65}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (Chan& c : ch_) c = Chan{};
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        const float fs = float(rate_), fs4 = 4 * fs; // the clipping stage runs 4x oversampled (its gain reaches 41 dB)
        const float drive = Get(kDrive) / 100.f, tone = Get(kTone) / 100.f;
        const bool nine = Get(kModel) >= .5f;
        const float rDrive = 500e3f * drive * drive; // 500 k audio-taper pot
        const float gain = (51e3f + rDrive) / 4.7e3f; // of the part above the mid-hump corner
        auto onePole = [](float hz, float rate) { return 1 - std::exp(-2 * kPi * std::min(hz, rate * .45f) / rate); };
        const float hpC = onePole(1 / (2 * kPi * 4.7e3f * .047e-6f), fs4);  // ~720 Hz
        const float lpC = onePole(1 / (2 * kPi * (51e3f + rDrive) * 51e-12f), fs4); // 61 kHz .. 5.6 kHz
        const float toneLp = onePole(1 / (2 * kPi * 1e3f * .22e-6f), fs);     // ~723 Hz, then the Tone pot
        const float outLp = onePole(nine ? 9500.f : 8000.f, fs);
        const float dcC = 1 - 2 * kPi * 15 / fs;
        const float level = std::pow(10.f, (Get(kLevel) + (nine ? 1.f : 0.f)) / 20) * kTrim;
        const float mix = Get(kMix) / 100.f;
        float peak = 0;
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) {
                Chan& s = ch_[c];
                const float x = lr[2 * i + c];
                auto stage = [&](float v) { // the clipping stage at 4x the rate, in volts
                    v *= kVolts;
                    s.hp += (v - s.hp) * hpC;               // what the 4.7 k + 0.047 uF leg passes
                    float b = (v - s.hp) * gain;
                    s.lp += (b - s.lp) * lpC;               // 51 pF across the drive pot
                    b = s.lp;
                    peak = std::max(peak, std::fabs(b));
                    return (v + diode(b)) / kVolts;         // clean input + the clipped boost
                };
                float y = s.os.Run(x, [&](float v) { return s.os2.Run(v, stage); }); // 2x, and 2x again inside
                // the dry path waits as long: 15 samples + 15 at the doubled rate = 22.5 samples
                s.dry[s.dp] = x;
                const float dry = .5f * (s.dry[(s.dp + 1) % kDry] + s.dry[(s.dp + 2) % kDry]);
                s.dp = (s.dp + 1) % kDry;
                s.tl += (y - s.tl) * toneLp;                // tone: dark low-pass, the pot brings the highs back
                y = s.tl + tone * (y - s.tl) * .9f;
                s.ol += (y - s.ol) * outLp;                 // output stage roll-off
                const float hp = s.ol - s.dcX + dcC * s.dcY; // output coupling (no DC)
                s.dcX = s.ol;
                s.dcY = hp;
                lr[2 * i + c] = (dry * (1 - mix) + hp * level * mix);
            }
        clip_.store(std::min(peak / kDiode, 9.99f), std::memory_order_relaxed);
    }

    std::string Status() const override
    {
        const float c = clip_.load(std::memory_order_relaxed);
        char b[48];
        std::snprintf(b, sizeof b, c > 1 ? "clipping x%.1f" : "clean", c);
        return b;
    }

private:
    static constexpr float kVolts = .8f;  // full scale = 0.8 V (a guitar at -18 dBFS is ~100 mV)
    static constexpr float kDiode = .55f; // silicon diode knee
    static constexpr float kTrim = .22f;  // Level 0 dB: about as loud as bypass at Drive 50
    static float diode(float v) // two diodes, anti-parallel: soft, limits near the knee
    {
        const float a = std::fabs(v) / kDiode;
        return v / std::pow(1 + std::pow(a, 2.5f), 1 / 2.5f);
    }
    static constexpr int kDry = 24;
    struct Chan {
        float hp = 0, lp = 0, tl = 0, ol = 0, dcX = 0, dcY = 0;
        Oversample2x os, os2;
        float dry[kDry] = {};
        int dp = 0;
    };
    int rate_ = 48000;
    Chan ch_[2];
    std::atomic<float> clip_{0};
};

/* ------------------------------------------------------------ guitar phaser */

// The 1970s six-stage phase shifter (Oberheim's design, sold by Maestro as the PS-1 / PS-1A):
// six first-order all-pass stages whose resistors are matched JFETs driven by a triangle LFO,
// mixed 50 / 50 with the dry signal (three moving notches), no depth or feedback control, and
// three speed buttons whose changes ramp (a 220 uF capacitor) rather than jump. The JFET's
// resistance is not linear in its gate voltage, so the sweep lingers at the low end; the six
// stages differ very slightly, as a hand-matched set does. Speeds and sweep range are estimates
// (about 0.25 / 1.2 / 5.5 Hz; stage corners ~150 Hz .. 2.2 kHz). Depth, Feedback, Mix and Stereo
// phase are extras; their defaults are the original.
class GuitarPhaser : public Effect {
public:
    enum { kSpeed, kRamp, kDepth, kFeedback, kMix, kStereo, kSlow, kMedium, kFast, kCount };

    const char* TypeId() const override { return "guitarphaser"; }
    const char* Name() const override { return "Guitar Phaser"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Speed", K::Choice, 0, 2, 1, "", {"Slow", "Medium", "Fast"}},
            {"Ramp", K::Log, .05f, 6, 1.5f, "s"},
            {"Depth", K::Linear, 0, 100, 100, "%"},
            {"Feedback", K::Linear, -90, 90, 0, "%"},
            {"Mix", K::Linear, 0, 100, 50, "%"},
            {"Stereo phase", K::Linear, 0, 180, 0, "deg"},
            {"Slow rate", K::Log, .05f, 2, .25f, "Hz"},
            {"Medium rate", K::Log, .2f, 5, 1.2f, "Hz"},
            {"Fast rate", K::Log, 1, 12, 5.5f, "Hz"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Medium (original)", {}},
            {"Slow (original)", {{kSpeed, 0}}},
            {"Fast (original)", {{kSpeed, 2}}},
            {"Vibrato", {{kMix, 100}, {kSpeed, 2}}},
            {"Jet", {{kSpeed, 0}, {kFeedback, 65}}},
            {"Hollow", {{kFeedback, -60}, {kSpeed, 1}}},
            {"Subtle", {{kDepth, 50}, {kMix, 35}}},
            {"Wide stereo", {{kStereo, 90}, {kSpeed, 0}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (Chan& c : ch_) c = Chan{};
        rate0_ = -1;
        phase_ = 0;
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        const float fs = float(rate_);
        const int speed = std::clamp(int(Get(kSpeed)), 0, 2);
        const float target = Get(kSlow + speed);
        if (rate0_ < 0) rate0_ = target; // start at the chosen speed
        const float glide = 1 - std::exp(-1 / (Get(kRamp) / 3 * fs)); // ~95 % of a change in Ramp seconds
        const float depth = Get(kDepth) / 100.f, fb = Get(kFeedback) / 100.f;
        const float mix = Get(kMix) / 100.f, offset = Get(kStereo) / 360.f;
        // a 50/50 notch mix loses a little level; feedback's resonant peaks add some: about bypass level either way
        const float makeUp = std::pow(1 - 2 * mix * (1 - mix), -.15f) * (1 - .45f * std::fabs(fb));
        static constexpr float kMatch[6] = {1.f, 1.03f, .98f, 1.02f, .97f, 1.01f}; // a hand-matched JFET set
        const float logLo = std::log(150.f), logHi = std::log(2200.f), logMid = .5f * (logLo + logHi);
        for (int i = 0; i < frames; ++i) {
            rate0_ += (target - rate0_) * glide;
            phase_ += rate0_ / fs;
            if (phase_ >= 1) phase_ -= 1;
            for (int c = 0; c < 2; ++c) {
                Chan& s = ch_[c];
                float ph = phase_ + (c ? offset : 0.f);
                if (ph >= 1) ph -= 1;
                const float tri = ph < .5f ? 2 * ph : 2 - 2 * ph; // 0..1..0
                // JFET as a resistor: conductance ~ (1 - Vgs/Vp), so the corner frequency follows
                // the gate voltage on a curve that lingers at the low end
                const float jfet = tri * tri * (3 - 2 * tri) * .5f + tri * tri * .5f;
                const float logF = logMid + depth * (jfet - .5f) * (logHi - logLo);
                const float x = lr[2 * i + c];
                float y = x + s.fb * fb;
                for (int k = 0; k < 6; ++k) {
                    const float f = std::min(std::exp(logF) * kMatch[k], fs * .45f);
                    const float t = std::tan(kPi * f / fs), a = (t - 1) / (t + 1);
                    const float o = a * y + s.x1[k] - a * s.y1[k];
                    s.x1[k] = y;
                    s.y1[k] = o;
                    y = o;
                }
                s.fb = std::clamp(y, -2.f, 2.f);
                lr[2 * i + c] = (x * (1 - mix) + y * mix) * makeUp;
            }
        }
        shown_.store(rate0_, std::memory_order_relaxed);
    }

    std::string Status() const override
    {
        char b[48];
        std::snprintf(b, sizeof b, "%.2f Hz", shown_.load(std::memory_order_relaxed));
        return b;
    }

private:
    struct Chan {
        float x1[6] = {}, y1[6] = {}, fb = 0;
    };
    int rate_ = 48000;
    float rate0_ = -1, phase_ = 0;
    Chan ch_[2];
    std::atomic<float> shown_{0};
};

/* ------------------------------------------------------------ guitar reverb */

// The spring reverb of a late-60s American twin-speaker amp (1969 silverface Twin Reverb): a
// tube drives a long-decay two-spring tank (type 4AB3C1B, ~2.75-4 s) through a transformer,
// another tube recovers it, and one Reverb knob (0-10) adds it to the dry signal. A spring
// delays different frequencies differently (it is dispersive), so every echo smears into a
// chirp: the "drip". Model (after Valimaki, Parker and Abel's spring reverb research): per
// spring a feedback loop of a delay, a cascade of stretched all-pass filters (the chirps) and
// the tank's band limits (~100 Hz .. 5 kHz); two springs of different length. Dwell drives the
// tank (the amp's was fixed: the default), higher drive saturates it. Decay, Tone and Stereo are
// extras (Stereo 0 = mono, as the amp).
class GuitarReverb : public Effect {
public:
    enum { kReverb, kDwell, kDecay, kTone, kStereo, kCount };

    const char* TypeId() const override { return "guitarreverb"; }
    const char* Name() const override { return "Guitar Reverb"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Reverb", K::Linear, 0, 10, 3, ""},
            {"Dwell", K::Linear, 0, 100, 50, "%"},
            {"Decay", K::Linear, 1, 6, 2.9f, "s"},
            {"Tone", K::Linear, 0, 100, 50, "%"},
            {"Stereo", K::Linear, 0, 100, 0, "%"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Amp at 3", {}},
            {"Amp at 5", {{kReverb, 5}}},
            {"Surf (amp at 8, hot dwell)", {{kReverb, 8}, {kDwell, 85}, {kTone, 65}}},
            {"Subtle space", {{kReverb, 2}, {kDecay, 2}, {kTone, 40}}},
            {"Dark tank", {{kReverb, 4}, {kTone, 15}}},
            {"Wide springs", {{kReverb, 4}, {kStereo, 70}}},
            {"Drippy", {{kReverb, 6}, {kDwell, 70}, {kDecay, 3.8f}, {kTone, 70}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (int s = 0; s < kSprings; ++s) {
            Spring& sp = spring_[s];
            sp = Spring{};
            sp.len = int(kLength[s] * rate);
            sp.line.assign(size_t(sp.len) + 1, 0.f);
            sp.ap.assign(size_t(kStages * kStretch), 0.f);
        }
        lpIn_ = hpIn_ = 0;
        rec_[0] = rec_[1] = 0;
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        const float fs = float(rate_);
        // the knob: at 3 the reverb sits ~14 dB under the guitar, at 10 about level with it
        const float knob = Get(kReverb) / 10.f, wet = std::pow(knob, 1.25f) * .41f;
        const float dwell = Get(kDwell) / 100.f, drive = .6f + 2.4f * dwell * dwell;
        const float decay = Get(kDecay), tone = Get(kTone) / 100.f, width = Get(kStereo) / 100.f;
        auto onePole = [fs](float hz) { return 1 - std::exp(-2 * kPi * hz / fs); };
        const float inLp = onePole(5000), inHp = onePole(110);
        const float loopLp = onePole(2500 + 4000 * tone), outLp = onePole(3000 + 5000 * tone);
        // feedback for RT60 = Decay at ~500 Hz (where most of a spring's energy is): one trip = the
        // delay + the chirp all-passes' group delay there, and the loop's high-cut takes its share
        const float w = 2 * kPi * 500 / fs;
        const float gd = kStages * kStretch * (1 - kAp * kAp) / (1 + 2 * kAp * std::cos(kStretch * w) + kAp * kAp);
        const float lpLoss = std::abs(std::complex<float>(loopLp) / (std::complex<float>(1) - (1 - loopLp) * std::polar(1.f, -w)));
        float g[kSprings];
        for (int s = 0; s < kSprings; ++s)
            g[s] = std::pow(10.f, -3 * (float(spring_[s].len) + gd) / fs / decay) / lpLoss;
        for (int i = 0; i < frames; ++i) {
            const float in = .5f * (lr[2 * i] + lr[2 * i + 1]);
            // driver: band-limited, the tank's input transformer, a little tube saturation
            lpIn_ += (in - lpIn_) * inLp;
            hpIn_ += (lpIn_ - hpIn_) * inHp;
            const float u = std::tanh((lpIn_ - hpIn_) * drive) / drive * 1.2f;
            float out[kSprings];
            for (int s = 0; s < kSprings; ++s) {
                Spring& sp = spring_[s];
                float v = u + g[s] * sp.fb;
                // the chirps: stretched first-order all-passes (a + z^-K) / (1 + a z^-K)
                for (int k = 0; k < kStages; ++k) {
                    float* z = &sp.ap[size_t(k * kStretch)];
                    const float delayed = z[sp.apPos];
                    const float y = kAp * v + delayed;
                    z[sp.apPos] = v - kAp * y;
                    v = y;
                }
                sp.apPos = (sp.apPos + 1) % kStretch;
                const float d = sp.line[size_t(sp.pos)];
                sp.line[size_t(sp.pos)] = v;
                sp.pos = (sp.pos + 1) % sp.len;
                sp.lp += (d - sp.lp) * loopLp; // the spring loses its highs on every trip
                sp.fb = sp.lp;
                out[s] = d;
            }
            // recovery stage and the amp's mix: dry + reverb (two springs, mono unless Stereo)
            const float a = out[0] + out[1], b = out[0] - out[1];
            for (int c = 0; c < 2; ++c) {
                const float r = (a + (c ? -1.f : 1.f) * width * b) * .5f;
                rec_[c] += (r - rec_[c]) * outLp;
                lr[2 * i + c] += rec_[c] * wet;
            }
        }
    }

private:
    // 60 stretched all-passes with a negative coefficient: the lows arrive ~28 ms after the highs
    // (the falling "drip" chirp); their group delay rises again above 6 kHz, which the tank cuts
    static constexpr int kSprings = 2, kStages = 60, kStretch = 4;
    static constexpr float kAp = -.7f;
    static constexpr float kLength[kSprings] = {.0337f, .0411f}; // seconds per trip, the two springs
    struct Spring {
        std::vector<float> line, ap;
        int len = 1, pos = 0, apPos = 0;
        float fb = 0, lp = 0;
    };
    int rate_ = 48000;
    Spring spring_[kSprings];
    float lpIn_ = 0, hpIn_ = 0, rec_[2] = {};
};

/* ------------------------------------------------------------ yellow overdrive */

// The classic yellow overdrive pedal (1981): the green overdrive's circuit family, from published
// comparisons. The same op-amp stage with gain only above ~720 Hz (4.7 k + 0.047 uF: the mid hump,
// tight bass), but a 1 M Drive pot (+18 to +47 dB) and a 100 pF feedback capacitor that rolls
// the top off down to ~1.56 kHz at full drive (smoother as it rises), and asymmetric clipping:
// two diodes one way, one the other (~1.2 V / ~0.6 V), which adds even harmonics. Tone: this
// family's 720 Hz low-pass with an adjustable treble lift (the SD-1's exact network is not
// reproduced: an approximation). Input high-pass ~7 Hz.
class YellowOverdrive : public Effect {
public:
    enum { kLevel, kTone, kDrive, kMix, kCount };

    const char* TypeId() const override { return "overdrive2"; }
    const char* Name() const override { return "Yellow Overdrive"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Level", K::Linear, -24, 12, 0, "dB"},
            {"Tone", K::Linear, 0, 100, 50, "%"},
            {"Drive", K::Linear, 0, 100, 50, "%"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Classic", {}},
            {"Clean boost", {{kDrive, 0}, {kTone, 55}, {kLevel, 12}}}, // nearly clean at Drive 0: +3 dB over bypass
            {"Blues", {{kDrive, 30}, {kTone, 45}}},
            {"Rock rhythm", {{kDrive, 65}, {kTone, 55}}},
            {"Smooth lead", {{kDrive, 90}, {kTone, 60}}},
            {"Into a hot amp", {{kDrive, 20}, {kTone, 60}, {kLevel, 8}}},
            {"Warm & dark", {{kDrive, 55}, {kTone, 20}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (Chan& c : ch_) c = Chan{};
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        const float fs = float(rate_), fs4 = 4 * fs;
        const float drive = Get(kDrive) / 100.f, tone = Get(kTone) / 100.f;
        const float rDrive = 33e3f + 1e6f * drive * drive; // 1 M audio-taper pot + the minimum
        const float gain = rDrive / 4.7e3f;
        auto onePole = [](float hz, float rate) { return 1 - std::exp(-2 * kPi * std::min(hz, rate * .45f) / rate); };
        const float hpIn = onePole(7, fs4);
        const float hpC = onePole(1 / (2 * kPi * 4.7e3f * .047e-6f), fs4);   // ~720 Hz
        const float lpC = onePole(1 / (2 * kPi * rDrive * 100e-12f), fs4);    // 100 pF: 48 kHz .. 1.56 kHz
        const float toneLp = onePole(720, fs);
        const float dcC = 1 - 2 * kPi * 15 / fs;
        const float level = std::pow(10.f, Get(kLevel) / 20) * kTrim;
        const float mix = Get(kMix) / 100.f;
        float peak = 0;
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) {
                Chan& s = ch_[c];
                const float x = lr[2 * i + c];
                auto stage = [&](float v) { // volts, 4x the rate
                    v *= kVolts;
                    s.in += (v - s.in) * hpIn;
                    v -= s.in;
                    s.hp += (v - s.hp) * hpC;
                    float b = (v - s.hp) * gain;
                    s.lp += (b - s.lp) * lpC;
                    b = s.lp;
                    peak = std::max(peak, std::fabs(b));
                    return (v + diodes(b)) / kVolts; // clean input + the asymmetrically clipped boost
                };
                float y = s.os.Run(x, [&](float v) { return s.os2.Run(v, stage); });
                s.dry[s.dp] = x;
                const float dry = .5f * (s.dry[(s.dp + 1) % kDry] + s.dry[(s.dp + 2) % kDry]);
                s.dp = (s.dp + 1) % kDry;
                s.tl += (y - s.tl) * toneLp; // 720 Hz low-pass, the Tone brings the treble back (even spread)
                y = s.tl + (tone * tone * 1.4f) * (y - s.tl);
                const float hp = y - s.dcX + dcC * s.dcY; // the asymmetry's DC offset removed
                s.dcX = y;
                s.dcY = hp;
                lr[2 * i + c] = dry * (1 - mix) + hp * level * mix;
            }
        clip_.store(std::min(peak / .6f, 99.f), std::memory_order_relaxed);
    }

    std::string Status() const override
    {
        const float c = clip_.load(std::memory_order_relaxed);
        char b[48];
        std::snprintf(b, sizeof b, c > 1 ? "clipping x%.1f" : "clean", c);
        return b;
    }

private:
    static constexpr float kVolts = .8f;
    static constexpr float kTrim = .133f; // Level 0 dB: about as loud as bypass at Drive 50
    static float diodes(float v) // two diodes in series one way (~1.2 V), one the other (~0.6 V)
    {
        const float lim = v > 0 ? 1.2f : .6f, a = std::fabs(v) / lim;
        return v / std::pow(1 + std::pow(a, 2.5f), 1 / 2.5f);
    }
    static constexpr int kDry = 24;
    struct Chan {
        float in = 0, hp = 0, lp = 0, tl = 0, dcX = 0, dcY = 0;
        Oversample2x os, os2;
        float dry[kDry] = {};
        int dp = 0;
    };
    int rate_ = 48000;
    Chan ch_[2];
    std::atomic<float> clip_{0};
};

/* ------------------------------------------------------------ orange distortion */

// The classic orange distortion pedal (1978), from its published circuit: a transistor booster
// (two ~33 Hz high-passes, ~+35 dB, limited by the 9 V supply), an op-amp stage with gain
// 1 + Dist (100 k) / 4.7 k above ~72 Hz (4.7 k + 0.47 uF; the bass stays at unity) and a top
// roll-off that drops as the gain rises, then a 2.2 k / 0.01 uF low-pass (7.2 kHz) into two
// silicon diodes to ground: hard clipping (a much sharper knee than a feedback-loop clipper).
// Tone blends a 234 Hz low-pass and a ~1.06 kHz high-pass: the mid scoop around 500 Hz at noon.
class OrangeDistortion : public Effect {
public:
    enum { kTone, kLevel, kDist, kMix, kCount };

    const char* TypeId() const override { return "distortion1"; }
    const char* Name() const override { return "Orange Distortion"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Tone", K::Linear, 0, 100, 50, "%"},
            {"Level", K::Linear, -24, 12, 0, "dB"},
            {"Dist", K::Linear, 0, 100, 50, "%"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Classic", {}},
            {"Crunch", {{kDist, 20}, {kTone, 55}}},
            {"Hard rock", {{kDist, 70}, {kTone, 60}}},
            {"Full distortion", {{kDist, 100}, {kTone, 50}, {kLevel, -1}}},
            {"Scooped metal", {{kDist, 90}, {kTone, 45}}},
            {"Bright lead", {{kDist, 65}, {kTone, 80}}},
            {"Dark fuzz", {{kDist, 85}, {kTone, 15}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (Chan& c : ch_) c = Chan{};
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        const float fs = float(rate_), fs4 = 4 * fs; // the clipping runs 4x oversampled
        const float dist = Get(kDist) / 100.f, tone = Get(kTone) / 100.f;
        const float rDist = 100e3f * dist * dist; // 100 k audio-taper pot
        const float opGain = rDist / 4.7e3f;     // of the part above the 72 Hz corner
        auto onePole = [](float hz, float rate) { return 1 - std::exp(-2 * kPi * std::min(hz, rate * .45f) / rate); };
        const float hpIn = onePole(33, fs4);
        const float hpOp = onePole(1 / (2 * kPi * 4.7e3f * .47e-6f), fs4);            // ~72 Hz
        const float lpOp = onePole(1 / (2 * kPi * std::max(rDist, 1e3f) * 100e-12f), fs4); // feedback capacitor
        const float lpClip = onePole(1 / (2 * kPi * 2.2e3f * .01e-6f), fs4);          // ~7.2 kHz
        const float lpTone = onePole(1 / (2 * kPi * 6.8e3f * .1e-6f), fs);            // 234 Hz
        const float hpTone = onePole(1 / (2 * kPi * 6.8e3f * .022e-6f), fs);          // ~1.06 kHz
        const float dcC = 1 - 2 * kPi * 15 / fs;
        const float level = std::pow(10.f, Get(kLevel) / 20) * kTrim;
        const float mix = Get(kMix) / 100.f;
        float peak = 0;
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) {
                Chan& s = ch_[c];
                const float x = lr[2 * i + c];
                auto stage = [&](float v) { // volts, at 4x the rate
                    v *= kVolts;
                    s.h1 += (v - s.h1) * hpIn;  // the booster's two high-passes
                    const float a = v - s.h1;
                    s.h2 += (a - s.h2) * hpIn;
                    const float boost = 4.f * std::tanh((a - s.h2) * kBooster / 4.f); // 9 V supply
                    s.hp += (boost - s.hp) * hpOp;       // op-amp gain leg (4.7 k + 0.47 uF)
                    float o = boost + (boost - s.hp) * opGain;
                    s.lp += (o - s.lp) * lpOp;           // feedback capacitor
                    o = rail(s.lp);                      // op-amp output swing
                    s.rc += (o - s.rc) * lpClip;         // 2.2 k / 0.01 uF into the diodes
                    peak = std::max(peak, std::fabs(s.rc));
                    return diodes(s.rc) / kVolts;
                };
                float y = s.os.Run(x, [&](float v) { return s.os2.Run(v, stage); });
                s.dry[s.dp] = x; // the dry path waits as long as the oversampling (22.5 samples)
                const float dry = .5f * (s.dry[(s.dp + 1) % kDry] + s.dry[(s.dp + 2) % kDry]);
                s.dp = (s.dp + 1) % kDry;
                s.tl += (y - s.tl) * lpTone;            // tone: low-pass ...
                s.th += (y - s.th) * hpTone;            // ... and high-pass, blended by the pot
                y = (1 - tone) * s.tl + tone * (y - s.th);
                const float hp = y - s.dcX + dcC * s.dcY;
                s.dcX = y;
                s.dcY = hp;
                lr[2 * i + c] = dry * (1 - mix) + hp * level * mix;
            }
        clip_.store(std::min(peak / kDiode, 99.f), std::memory_order_relaxed);
    }

    std::string Status() const override
    {
        const float c = clip_.load(std::memory_order_relaxed);
        char b[48];
        std::snprintf(b, sizeof b, c > 1 ? "clipping x%.0f" : "clean", c);
        return b;
    }

private:
    static constexpr float kVolts = .8f, kDiode = .6f, kBooster = 56.f; // ~+35 dB
    static constexpr float kTrim = .35f; // Level 0 dB: about as loud as bypass at Dist 50
    // knee^4 soft limits (square roots: cheap enough at 4x the rate)
    static float knee(float v, float limit) { const float a = v / limit, a2 = a * a; return v / std::sqrt(std::sqrt(1 + a2 * a2)); }
    static float rail(float v) { return knee(v, 4.3f); }   // op-amp output swing
    static float diodes(float v) { return knee(v, kDiode); } // silicon diodes to ground: a hard knee
    static constexpr int kDry = 24;
    struct Chan {
        float h1 = 0, h2 = 0, hp = 0, lp = 0, rc = 0, tl = 0, th = 0, dcX = 0, dcY = 0;
        Oversample2x os, os2;
        float dry[kDry] = {};
        int dp = 0;
    };
    int rate_ = 48000;
    Chan ch_[2];
    std::atomic<float> clip_{0};
};

/* ------------------------------------------------------------ wah wah */

// A dynamic wah in the spirit of the classic digital touch-wah pedals: a resonant wah filter
// (state-variable band-pass with some low-pass, as an inductor wah) swept by
//   Up / Down / Sharp: an envelope follower (picking strength: Sens; fall-back speed: Decay) from
//                      the Manual position up or down (Sharp: much more resonance),
//   Humanizer:         two formant filters morphing from Vowel 1 to Vowel 2 with the picking,
//   Tempo:             an automatic sweep around Manual at a note Rate of the song tempo,
//   Pedal:             Manual is the treadle (automate it for a classic pedal wah).
// Guitar range ~300 Hz .. 2.5 kHz; Bass: ~100 Hz .. 1.2 kHz.
class WahWah : public Effect {
public:
    enum { kMode, kSens, kDecay, kManual, kVowel1, kVowel2, kRate, kBass, kMix, kLevel, kCount };
    enum { Up, Down, Sharp, Humanizer, Tempo, Pedal };

    const char* TypeId() const override { return "wah"; }
    const char* Name() const override { return "Wah Wah"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Mode", K::Choice, 0, 5, 0, "", {"Up", "Down", "Sharp", "Humanizer", "Tempo", "Pedal"}},
            {"Sens", K::Linear, 0, 100, 60, "%"},
            {"Decay", K::Linear, 0, 100, 50, "%"},
            {"Manual", K::Linear, 0, 100, 15, "%"},
            {"Vowel 1", K::Choice, 0, 4, 0, "", {"a", "e", "i", "o", "u"}},
            {"Vowel 2", K::Choice, 0, 4, 2, "", {"a", "e", "i", "o", "u"}},
            {"Rate", K::Choice, 0, 5, 3, "", {"1/1", "1/2", "1/4", "1/8", "1/8 T", "1/16"}},
            {"Bass", K::Toggle, 0, 1, 0},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Level", K::Linear, -12, 12, 0, "dB"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Touch wah up", {}},
            {"Touch wah down", {{kMode, Down}, {kManual, 85}}},
            {"Funk quack", {{kMode, Sharp}, {kSens, 70}, {kDecay, 30}, {kManual, 5}}},
            {"Talking ya-ya", {{kMode, Humanizer}, {kVowel1, 3}, {kVowel2, 0}, {kSens, 65}}},
            {"Talking wow", {{kMode, Humanizer}, {kVowel1, 4}, {kVowel2, 0}, {kDecay, 65}}},
            {"Tempo 1/8", {{kMode, Tempo}, {kManual, 45}, {kSens, 80}}},
            {"Tempo 1/16 sharp", {{kMode, Tempo}, {kRate, 5}, {kManual, 50}, {kSens, 70}}},
            {"Half-cocked pedal", {{kMode, Pedal}, {kManual, 55}}},
            {"Bass envelope", {{kBass, 1}, {kSens, 70}, {kManual, 10}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (Chan& c : ch_) c = Chan{};
        env_ = 0;
        lfo_ = 0;
    }

    void Process(float* lr, int frames, const FxContext& ctx) override
    {
        const float fs = float(rate_);
        const int mode = std::clamp(int(Get(kMode)), 0, 5);
        const bool bass = Get(kBass) >= .5f;
        const float lo = bass ? 100.f : 300.f, hi = bass ? 1200.f : 2500.f;
        const float sens = Get(kSens) / 100.f, manual = Get(kManual) / 100.f;
        const float sensGain = std::pow(10.f, (sens * 36 - 12) / 20); // Sens 60: a guitar pluck opens it ~60 %
        const float release = .03f + 1.5f * std::pow(Get(kDecay) / 100.f, 2.f);
        const float atk = 1 - std::exp(-1 / (.003f * fs)), rel = 1 - std::exp(-1 / (release * fs));
        static constexpr float kBeats[6] = {4, 2, 1, .5f, 1.f / 3, .25f};
        const float beats = kBeats[std::clamp(int(Get(kRate)), 0, 5)];
        const float lfoInc = float(ctx.bpm) / 60.f / beats / fs;
        const float q = mode == Sharp ? 14.f : 5.f;
        // per-mode make-up: a wah high up cuts a guitar's strong lows (about bypass loudness at the defaults)
        static constexpr float kMakeUpDb[6] = {7, 2, 8, 6, 2, -1};
        const float mix = Get(kMix) / 100.f, level = std::pow(10.f, (Get(kLevel) + kMakeUpDb[mode]) / 20);
        // formants (F1, F2) of a e i o u
        static constexpr float kF1[5] = {800, 400, 280, 450, 325}, kF2[5] = {1250, 2000, 2300, 800, 700};
        const int v1 = std::clamp(int(Get(kVowel1)), 0, 4), v2 = std::clamp(int(Get(kVowel2)), 0, 4);
        float pos = 0;
        for (int i = 0; i < frames; ++i) {
            // envelope of the input (mono sum): fast attack, Decay release
            const float x = std::fabs(lr[2 * i] + lr[2 * i + 1]) * .5f;
            env_ += (x - env_) * (x > env_ ? atk : rel);
            const float e = std::min(1.f, std::pow(env_ * sensGain, .7f));
            switch (mode) {
            case Up: case Sharp: case Humanizer: pos = manual + (1 - manual) * e; break;
            case Down: pos = manual * (1 - e); break;
            case Tempo: { // triangle around Manual, Sens = depth; on the beat while the song plays
                if (ctx.playing) lfo_ = float(std::fmod((ctx.beat + double(i) * ctx.bpm / 60.0 / fs) / beats, 1.0));
                else { lfo_ += lfoInc; if (lfo_ >= 1) lfo_ -= 1; }
                const float tri = lfo_ < .5f ? 4 * lfo_ - 1 : 3 - 4 * lfo_;
                pos = std::clamp(manual + tri * sens * .5f, 0.f, 1.f);
                break;
            }
            default: pos = manual; break; // Pedal
            }
            for (int c = 0; c < 2; ++c) {
                Chan& s = ch_[c];
                const float in = lr[2 * i + c];
                float y;
                if (mode == Humanizer) { // two formants, morphing in log frequency
                    const float f1 = kF1[v1] * std::pow(kF1[v2] / kF1[v1], pos), f2 = kF2[v1] * std::pow(kF2[v2] / kF2[v1], pos);
                    y = 1.6f * s.f[0].band(in, f1, 6, fs) + 1.0f * s.f[1].band(in, f2, 8, fs);
                } else {
                    const float f = lo * std::pow(hi / lo, pos);
                    float lpOut;
                    const float bp = s.f[0].band(in, f, q, fs, &lpOut);
                    y = bp * (mode == Sharp ? 2.2f : 2.6f) + lpOut * .25f; // resonant peak + a little of the lows
                }
                lr[2 * i + c] = in * (1 - mix) + y * mix * level;
            }
        }
        shown_.store(mode == Humanizer ? -pos : lo * std::pow(hi / lo, pos), std::memory_order_relaxed);
    }

    std::string Status() const override
    {
        const float v = shown_.load(std::memory_order_relaxed);
        char b[48];
        if (v <= 0) std::snprintf(b, sizeof b, "vowel %3.0f %%", -v * 100);
        else std::snprintf(b, sizeof b, "%4.0f Hz", v);
        return b;
    }

private:
    struct Svf { // state-variable filter (trapezoidal): normalised band-pass, low-pass
        float ic1 = 0, ic2 = 0;
        float band(float x, float f, float q, float fs, float* lpOut = nullptr)
        {
            const float g = std::tan(kPi * std::min(f, fs * .45f) / fs), k = 1 / q;
            const float a1 = 1 / (1 + g * (g + k)), a2 = g * a1, a3 = g * a2;
            const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2 * v1 - ic1;
            ic2 = 2 * v2 - ic2;
            if (lpOut) *lpOut = v2;
            return k * v1; // unity at the centre
        }
    };
    struct Chan {
        Svf f[2];
    };
    int rate_ = 48000;
    Chan ch_[2];
    float env_ = 0, lfo_ = 0;
    std::atomic<float> shown_{0};
};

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

/* ------------------------------------------------------------ guitar chorus */

// A photocell "vibe" pedal (1960s style): a lamp, driven by a slow oscillator, lights four
// photocells that set four first-order phase-shift stages. Each stage has its own capacitor
// (15 nF, 220 nF, 470 pF, 4.7 nF), so their sweeps sit in very different ranges and the notches
// fall unevenly; the lamp's warm-up lag and the cells' fast-attack / slow-release response make
// the sweep throb instead of following a sine. Chorus mixes the dry sound with the phased one
// (moving notches), Vibrato is the phased sound only (a pitch wobble).
class GuitarChorus : public Effect {
public:
    enum { kSpeed, kIntensity, kMode, kLamp, kDrive, kStereo, kMix, kVolume, kCount };

    const char* TypeId() const override { return "guitarchorus"; }
    const char* Name() const override { return "Guitar Chorus"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Speed", K::Log, .3f, 12, 2, "Hz"},
            {"Intensity", K::Linear, 0, 100, 70, "%"},
            {"Mode", K::Choice, 0, 1, 0, "", {"Chorus", "Vibrato"}},
            {"Lamp", K::Linear, 0, 100, 50, "%"},
            {"Drive", K::Linear, 0, 100, 15, "%"},
            {"Stereo phase", K::Linear, 0, 180, 0, "deg"},
            {"Mix", K::Linear, 0, 100, 50, "%", {}, kMode}, // chorus only
            {"Volume", K::Linear, -12, 12, 0, "dB"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Classic", {}},
            {"Slow swirl", {{kSpeed, .6f}, {kIntensity, 85}, {kLamp, 70}}},
            {"Fast throb", {{kSpeed, 7}, {kIntensity, 60}, {kLamp, 30}}},
            {"Vibrato", {{kMode, 1}, {kSpeed, 5}, {kIntensity, 55}}},
            {"Wide stereo", {{kStereo, 90}, {kSpeed, 1.5f}, {kIntensity, 75}}},
            {"Driven", {{kDrive, 70}, {kSpeed, 3}, {kVolume, -3}}},
            {"Subtle shimmer", {{kSpeed, 1}, {kIntensity, 35}, {kMix, 40}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        phase_ = 0;
        for (Chan& c : ch_) c = Chan{};
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        const float fs = float(rate_);
        const float inc = Get(kSpeed) / fs, intensity = Get(kIntensity) / 100.f, lamp = Get(kLamp) / 100.f;
        const bool vibrato = Get(kMode) >= .5f;
        const float g = 1 + 3 * Get(kDrive) / 100.f;
        const float offset = Get(kStereo) / 360.f, mix = Get(kMix) / 100.f;
        const float vol = std::pow(10.f, Get(kVolume) / 20), outG = 1 / std::sqrt(g);
        // chorus: dry + phased in equal parts loses ~6 dB on average: make most of it up (the
        // in-phase frequencies already add up to +6 dB, so not all of it)
        const float makeUp = std::pow(1 - 2 * mix * (1 - mix), -.75f);
        // lamp filament: 5..65 ms thermal lag; photocell: ~3 ms brighter, 20..170 ms darker
        auto coef = [fs](float sec) { return 1 - std::exp(-1 / (sec * fs)); };
        const float kLampC = coef(.005f + .06f * lamp), kUp = coef(.003f), kDown = coef(.02f + .15f * lamp);
        // photocell resistance: 4 k (lit) .. 200 k (dark), the sweep around the middle by intensity
        static constexpr float kCaps[4] = {15e-9f, 220e-9f, 470e-12f, 4.7e-9f};
        static constexpr float kCell[4] = {1.f, 1.06f, .94f, 1.1f}; // no two photocells are alike
        const float logMid = std::log(std::sqrt(4e3f * 200e3f)), logSpan = std::log(200e3f / 4e3f);
        for (int i = 0; i < frames; ++i) {
            phase_ += inc;
            if (phase_ >= 1) phase_ -= 1;
            for (int c = 0; c < 2; ++c) {
                Chan& s = ch_[c];
                float ph = phase_ + (c ? offset : 0.f);
                if (ph >= 1) ph -= 1;
                const float drive = .5f + .5f * std::sin(2 * kPi * ph);
                s.lamp += (drive - s.lamp) * kLampC;
                const float light = std::pow(std::max(s.lamp, 0.f), 1.6f); // light rises faster than the lamp's drive
                s.cell += (light - s.cell) * (light > s.cell ? kUp : kDown);
                const float logR = logMid + intensity * (.5f - s.cell) * logSpan;
                const float dry = std::tanh(g * lr[2 * i + c]) * outG; // preamp: warm when driven, level kept for loud input
                float x = dry;
                for (int k = 0; k < 4; ++k) { // first-order all-pass per stage
                    const float R = std::exp(logR) * kCell[k];
                    const float f = std::clamp(1 / (2 * kPi * R * kCaps[k]), 5.f, fs * .45f);
                    const float t = std::tan(kPi * f / fs), a = (t - 1) / (t + 1);
                    const float y = a * x + s.x1[k] - a * s.y1[k];
                    s.x1[k] = x;
                    s.y1[k] = y;
                    x = y;
                }
                lr[2 * i + c] = (vibrato ? x : (dry * (1 - mix) + x * mix) * makeUp) * vol;
            }
        }
        lampShown_.store(ch_[0].cell, std::memory_order_relaxed);
    }

    std::string Status() const override
    {
        char b[48];
        std::snprintf(b, sizeof b, "lamp %3.0f %%", lampShown_.load(std::memory_order_relaxed) * 100);
        return b;
    }

private:
    struct Chan {
        float lamp = .5f, cell = .5f;
        float x1[4] = {}, y1[4] = {};
    };
    int rate_ = 48000;
    float phase_ = 0;
    Chan ch_[2];
    std::atomic<float> lampShown_{0};
};

/* ------------------------------------------------------------ binaural room */

// Two virtual loudspeakers in a room, heard over headphones. Every path from a speaker to an
// ear (direct sound and six first reflections from walls, floor and ceiling, as image sources
// of a rectangular room) gets the interaural delay and head shadow of the Brown-Duda spherical
// head model for its direction; a feedback delay network adds the late reverb. Wall
// reflectivity follows the room size and reverb time (Sabine). Ear cues: an outer-ear notch
// whose frequency rises with the direction's elevation and falls with the ear size, and less
// highs from behind. Cue strength scales the level cues (head shadow, ear), the time
// differences have their own switch.
class BinauralRoom : public Effect {
public:
    enum { kAngle, kDistance, kSize, kReverb, kRoom, kHead, kSpeaker, kMode, kMix, kCue, kEar, kEarOn, kItd, kCount };
    enum { ModeBoth, ModeLeft, ModeRight, ModeMono, ModeNextDoor, ModeSwap, ModeSide };

    const char* TypeId() const override { return "binaural"; }
    const char* Name() const override { return "Binaural Room"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Speaker angle", K::Linear, 10, 90, 30, "deg"},
            {"Distance", K::Linear, .5f, 5, 1.5f, "m"},
            {"Room size", K::Linear, 0, 100, 40, "%"},
            {"Reverb time", K::Log, .1f, 3, .5f, "s"},
            {"Room level", K::Linear, 0, 100, 50, "%"},
            {"Head size", K::Linear, 13, 20, 17.5f, "cm"},
            {"Speaker", K::Choice, 0, 9, 0, "",
             {"Flat", "Monitor", "Small", "Laptop", "TV", "Near-field small", "Near-field large", "Mid-range cube", "Bookshelf", "HiFi"}},
            {"Mode", K::Choice, 0, 6, 0, "", {"Both", "Left only", "Right only", "Mono", "Next door", "Swap L/R", "L-R (side)"}},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Cue strength", K::Linear, 0, 100, 100, "%"},
            {"Ear size", K::Linear, 5, 8, 6.5f, "cm"},
            {"Ear cues", K::Toggle, 0, 1, 1},
            {"Time cues", K::Toggle, 0, 1, 1},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Default", {}},
            {"Anechoic (head only)", {{kRoom, 0}}},
            {"Crosstalk only", {{kRoom, 0}, {kCue, 0}, {kItd, 0}}},
            {"Crosstalk + time differences", {{kRoom, 0}, {kCue, 0}}},
            {"Small room, near", {{kSize, 12}, {kReverb, .25f}, {kDistance, 1}, {kRoom, 45}}},
            {"Small room, far", {{kSize, 12}, {kReverb, .25f}, {kDistance, 2.2f}, {kRoom, 60}}},
            {"Studio, near field", {{kSize, 35}, {kReverb, .35f}, {kDistance, 1.1f}, {kRoom, 40}, {kSpeaker, 5}}},
            {"Studio, far field", {{kSize, 45}, {kReverb, .4f}, {kDistance, 3}, {kRoom, 55}, {kSpeaker, 6}}},
            {"Large room, near", {{kSize, 75}, {kReverb, .7f}, {kDistance, 1.5f}, {kRoom, 50}}},
            {"Large room, far", {{kSize, 80}, {kReverb, .8f}, {kDistance, 4.5f}, {kRoom, 75}}},
            {"Next door", {{kMode, ModeNextDoor}, {kRoom, 80}, {kSize, 40}, {kReverb, .5f}}},
            {"Mono check", {{kMode, ModeMono}}},
            {"Side check (L-R)", {{kMode, ModeSide}}},
            {"Mid-range cube", {{kSpeaker, 7}, {kMode, ModeMono}, {kDistance, 1}, {kSize, 25}, {kReverb, .3f}}},
            {"Laptop", {{kSpeaker, 3}, {kAngle, 12}, {kDistance, .6f}, {kSize, 25}, {kReverb, .35f}, {kRoom, 35}}},
            {"Flatscreen TV", {{kSpeaker, 4}, {kAngle, 15}, {kDistance, 2.5f}, {kSize, 50}, {kReverb, .5f}, {kRoom, 60}}},
            {"HiFi living room", {{kSpeaker, 9}, {kAngle, 30}, {kDistance, 2.6f}, {kSize, 55}, {kReverb, .55f}, {kRoom, 60}}},
        };
        return pr;
    }

    void Upgrade(int savedCount) override
    {
        if (savedCount <= kMix + 1) Set(kEarOn, 0); // saved before the ear cues: as it sounded then
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (auto& l : spk_) l.init(size_t(rate * .2) + 8); // longest reflection path ~ 70 ms
        pre_.init(size_t(rate * .1) + 8);
        static const int base[4] = {1031, 1327, 1523, 1871};
        for (int i = 0; i < 4; ++i) {
            fdn_[i].assign(size_t(base[i] * 1.6 * rate / 48000) + 8, 0.f);
            fdnW_[i] = 0;
            fdnLp_[i] = 0;
        }
        for (auto& sv : voice_) sv = Squash::Svf{};
        for (Biquad& b : peak_) b.reset();
        for (auto& sv : wall_) sv = Squash::Svf{};
        for (Tap& t : taps_) { t.y1 = t.x1 = 0; t.notch.reset(); t.shelf.reset(); }
        sig_ = -1;
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        update();
        const int mode = int(Get(kMode)), speaker = int(Get(kSpeaker));
        const float mix = Get(kMix) / 100.f, late = Get(kRoom) / 100.f * (mode == ModeNextDoor ? .9f : .35f);
        const bool ears = Get(kEarOn) >= .5f, voicePeak = kSpeakers[speaker].peakDb != 0;
        for (int i = 0; i < frames; ++i) {
            const float inL = lr[2 * i], inR = lr[2 * i + 1];
            float sp[2] = {inL, inR};
            if (mode == ModeLeft) sp[1] = 0;
            else if (mode == ModeRight) sp[0] = 0;
            else if (mode == ModeMono) sp[0] = sp[1] = (inL + inR) * .5f;
            else if (mode == ModeSwap) { sp[0] = inR; sp[1] = inL; }
            else if (mode == ModeSide) sp[0] = sp[1] = (inL - inR) * .5f;
            for (int s = 0; s < 2; ++s) { // loudspeaker voicing: high-pass and low-pass (2nd order each), a peak / dip
                float lo, hi;
                if (speaker > 0) { voice_[s * 2].run(sp[s], lo, hi); sp[s] = hi; voice_[s * 2 + 1].run(sp[s], lo, hi); sp[s] = lo; }
                if (voicePeak) sp[s] = peak_[s].run(sp[s]);
                if (mode == ModeNextDoor) { wall_[s * 2].run(sp[s], lo, hi); wall_[s * 2 + 1].run(lo, sp[s], hi); } // through a wall
                spk_[s].push(sp[s]);
            }
            // direct sound + early reflections, each through the head model
            float ear[2] = {0, 0};
            for (int k = 0; k < nTaps_; ++k) {
                Tap& t = taps_[size_t(k)];
                const float x = spk_[t.speaker].read(t.delay) * t.gain;
                float y = t.b0 * x + t.b1 * t.x1 - t.a1 * t.y1; // head shadow (1st order)
                t.x1 = x;
                t.y1 = y;
                if (ears) y = t.shelf.run(t.notch.run(y)); // outer ear
                ear[t.ear] += y;
            }
            // late reverb: predelay -> 4-line FDN (Hadamard), left / right from different taps
            pre_.push((sp[0] + sp[1]) * .5f);
            const float in = pre_.read(predelay_);
            float o[4];
            for (int l = 0; l < 4; ++l) o[l] = fdn_[l][fdnW_[l]];
            const float h[4] = {(o[0] + o[1] + o[2] + o[3]) * .5f, (o[0] - o[1] + o[2] - o[3]) * .5f, (o[0] + o[1] - o[2] - o[3]) * .5f,
                                (o[0] - o[1] - o[2] + o[3]) * .5f};
            for (int l = 0; l < 4; ++l) {
                fdnLp_[l] += (h[l] - fdnLp_[l]) * damp_;
                fdn_[l][fdnW_[l]] = in * .35f + fdnLp_[l] * fdnG_[l];
                if (++fdnW_[l] >= fdnLen_[l]) fdnW_[l] = 0;
            }
            ear[0] += (o[0] + o[2]) * late;
            ear[1] += (o[1] + o[3]) * late;
            lr[2 * i] = inL * (1 - mix) + ear[0] * mix;
            lr[2 * i + 1] = inR * (1 - mix) + ear[1] * mix;
        }
    }

    std::string Status() const override
    {
        char b[80];
        std::snprintf(b, sizeof b, "room %.1f x %.1f x %.1f m  RT %.2f s", dimW_, dimL_, dimH_, Get(kReverb));
        return b;
    }

private:
    struct Biquad { // transposed direct form II; RBJ cookbook peaking / high shelf
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        float run(float x)
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void reset() { z1 = z2 = 0; }
        void peaking(float f, float q, float db, float rate)
        {
            const float A = std::pow(10.f, db / 40), w = 2 * kPi * f / rate, al = std::sin(w) / (2 * q), c = std::cos(w);
            const float a0 = 1 + al / A;
            b0 = (1 + al * A) / a0; b1 = -2 * c / a0; b2 = (1 - al * A) / a0; a1 = -2 * c / a0; a2 = (1 - al / A) / a0;
        }
        void highShelf(float f, float db, float rate) // slope 1
        {
            const float A = std::pow(10.f, db / 40), w = 2 * kPi * f / rate, c = std::cos(w), al = std::sin(w) / 2 * std::sqrt(2.f);
            const float sA = 2 * std::sqrt(A) * al, a0 = (A + 1) - (A - 1) * c + sA;
            b0 = A * ((A + 1) + (A - 1) * c + sA) / a0; b1 = -2 * A * ((A - 1) + (A + 1) * c) / a0; b2 = A * ((A + 1) + (A - 1) * c - sA) / a0;
            a1 = 2 * ((A - 1) - (A + 1) * c) / a0; a2 = ((A + 1) - (A - 1) * c - sA) / a0;
        }
    };
    struct Tap {
        int speaker = 0, ear = 0;
        double delay = 1;                // samples
        float gain = 0, b0 = 1, b1 = 0, a1 = 0, x1 = 0, y1 = 0;
        Biquad notch, shelf;             // outer ear
    };
    struct Speaker {
        float hp, lp;            // corners (Hz)
        float peakHz, peakDb, q; // a resonance / dip of the cabinet
    };
    static constexpr Speaker kSpeakers[10] = {
        {20, 20000, 1000, 0, 1},      // Flat
        {45, 20000, 1000, 0, 1},      // Monitor
        {120, 14000, 1000, 0, 1},     // Small
        {350, 9000, 1000, 0, 1},      // Laptop
        {180, 12000, 1000, 0, 1},     // TV
        {60, 20000, 1500, 2, .8f},    // Near-field small: forward mids
        {35, 20000, 2500, 1, 1},      // Near-field large
        {180, 7500, 1000, 4, .7f},    // Mid-range cube: boxy, no extremes
        {70, 16000, 110, 3, 1.2f},    // Bookshelf: port bump
        {30, 20000, 1500, -2.5f, .6f}, // HiFi: a gentle mid scoop
    };
    static constexpr float kC = 343; // speed of sound, m/s

    // Recompute the geometry when a parameter changes (cheap: 28 taps).
    void update()
    {
        float sig = 0;
        for (int i = 0; i < kCount; ++i) sig = sig * 1.37f + Get(i);
        if (sig == sig_) return;
        sig_ = sig;
        const float size = Get(kSize) / 100.f, rt = Get(kReverb), dist = Get(kDistance);
        const float angle = Get(kAngle) * kPi / 180, head = Get(kHead) / 200.f; // radius in m
        const int mode = int(Get(kMode)), speaker = int(Get(kSpeaker));
        const float cue = Get(kCue) / 100.f, earScale = 6.5f / Get(kEar);
        const bool itdOn = Get(kItd) >= .5f;
        dimW_ = 3 + 7 * size; dimL_ = 4 + 10 * size; dimH_ = 2.5f + 2 * size;
        dimW_ = std::max(dimW_, 2 * dist * std::sin(angle) + 1);
        dimL_ = std::max(dimL_, dist * std::cos(angle) + 2.5f);
        // Sabine: absorption from volume, surface and RT60 -> wall pressure reflectivity
        const float V = dimW_ * dimL_ * dimH_, S = 2 * (dimW_ * dimL_ + dimW_ * dimH_ + dimL_ * dimH_);
        const float alpha = std::clamp(.161f * V / (S * rt), .05f, .95f), refl = std::sqrt(1 - alpha);
        // listener a bit behind the room centre, ears and speakers 1.2 m high
        const float lx = 0, ly = -dimL_ * .15f, z = 1.2f;
        nTaps_ = 0;
        const float early = Get(kRoom) / 100.f * (mode == ModeNextDoor ? 0.f : 1.f);
        for (int s = 0; s < 2; ++s) {
            const float sx = lx + (s ? 1 : -1) * dist * std::sin(angle), sy = ly + dist * std::cos(angle);
            struct Img { float x, y, dz, g; } imgs[7] = {
                {sx, sy, 0, 1},                                  // direct
                {dimW_ - sx, sy, 0, refl}, {-dimW_ - sx, sy, 0, refl}, // side walls
                {sx, dimL_ - sy, 0, refl}, {sx, -dimL_ - sy, 0, refl}, // front / back
                {sx, sy, 2 * z, refl}, {sx, sy, 2 * (dimH_ - z), refl}, // floor / ceiling
            };
            for (int k = 0; k < 7; ++k) {
                const Img& im = imgs[k];
                if (k > 0 && early <= 0) continue;
                const float dx = im.x - lx, dy = im.y - ly, r = std::sqrt(dx * dx + dy * dy + im.dz * im.dz);
                const float az = std::atan2(dx, dy); // 0 = front, + = right
                // elevation: the floor reflection comes from below, the ceiling's from above
                const float el = k == 5 ? -std::atan2(im.dz, std::sqrt(dx * dx + dy * dy)) : k == 6 ? std::atan2(im.dz, std::sqrt(dx * dx + dy * dy)) : 0.f;
                const float g = im.g * dist / std::max(r, .3f) * (k ? early : 1.f);
                for (int e = 0; e < 2; ++e) {
                    // incidence angle on this ear (left ear at -90 deg, right at +90 deg)
                    float th = std::fabs(az - (e ? kPi / 2 : -kPi / 2));
                    if (th > kPi) th = 2 * kPi - th;
                    // Brown-Duda: interaural delay and head shadow for this incidence
                    const float itd = !itdOn ? 0.f : th < kPi / 2 ? head / kC * (1 - std::cos(th)) : head / kC * (1 + th - kPi / 2);
                    const float a = 1 + cue * (.05f + (1 - .05f) * std::cos(th / (150 * kPi / 180) * kPi)); // cue 0: no shadow
                    const float w0 = kC / head, K = 2.f * rate_;
                    const float A0 = K / (2 * w0) + 1, A1 = 1 - K / (2 * w0);
                    Tap& t = taps_[size_t(nTaps_++)];
                    t.speaker = s;
                    t.ear = e;
                    t.delay = 1.0 + double(r / kC + itd) * rate_;
                    t.gain = g;
                    t.b0 = (a * K / (2 * w0) + 1) / A0;
                    t.b1 = (1 - a * K / (2 * w0)) / A0;
                    t.a1 = A1 / A0;
                    // outer ear: notch ~6 kHz from below, ~8 kHz level, ~10.5 kHz from above (bigger ears: lower),
                    // deepest in front; from behind the highs are shadowed
                    const float front = std::cos(az);
                    const float notchHz = std::min(8000.f * std::exp2(el * 180 / kPi / 40 * .4f) * earScale, rate_ * .45f);
                    t.notch.peaking(notchHz, 2.5f, -10 * (.5f + .5f * front) * cue, float(rate_));
                    t.shelf.highShelf(std::min(4000 * earScale, rate_ * .4f), -7 * std::max(0.f, -front) * cue, float(rate_));
                }
            }
        }
        // loudspeaker voicing: high-pass, low-pass corners and the cabinet's peak / dip
        const Speaker& v = kSpeakers[std::clamp(speaker, 0, 9)];
        for (int s = 0; s < 2; ++s) {
            voice_[s * 2].set(v.hp, rate_);
            voice_[s * 2 + 1].set(v.lp, rate_);
            peak_[s].peaking(v.peakHz, v.q, v.peakDb, float(rate_));
        }
        for (auto& w : wall_) w.set(250, rate_); // next door: the wall lets the lows through
        // late reverb: delays scale with the room, feedback from RT60, damping from absorption
        static const int base[4] = {1031, 1327, 1523, 1871};
        for (int l = 0; l < 4; ++l) {
            fdnLen_[l] = std::min(fdn_[l].size() - 1, size_t(base[l] * (.6 + size) * rate_ / 48000));
            if (fdnW_[l] >= fdnLen_[l]) fdnW_[l] = 0;
            fdnG_[l] = std::pow(10.f, -3.f * float(fdnLen_[l]) / (rt * rate_));
        }
        damp_ = .25f + .7f * (1 - alpha);
        predelay_ = std::clamp((dimL_ * .5f + dimW_ * .3f) / kC * rate_, 2.f, float(rate_) * .09f);
    }

    int rate_ = 48000;
    ModLine spk_[2], pre_;
    Squash::Svf voice_[4], wall_[4];
    Biquad peak_[2];
    std::array<Tap, 28> taps_{};
    int nTaps_ = 0;
    std::vector<float> fdn_[4];
    size_t fdnW_[4] = {}, fdnLen_[4] = {1, 1, 1, 1};
    float fdnG_[4] = {}, fdnLp_[4] = {}, damp_ = .5f, predelay_ = 100;
    float sig_ = -1, dimW_ = 0, dimL_ = 0, dimH_ = 0;
};

} // namespace

/* ------------------------------------------------------------ sidechain */

namespace {
struct BusSlot {
    std::atomic<float> value{0};
    std::atomic<uint64_t> block{0}; // block + 1 of the last write (0 = never)
};
BusSlot g_bus[kMaxSidechainId + 1];
} // namespace

void SidechainPublish(int id, float value, uint64_t block)
{
    if (id < 1 || id > kMaxSidechainId) return;
    g_bus[id].value.store(value, std::memory_order_relaxed);
    g_bus[id].block.store(block + 1, std::memory_order_release);
}

bool SidechainRead(int id, uint64_t block, float& value)
{
    if (id < 1 || id > kMaxSidechainId) return false;
    const uint64_t b = g_bus[id].block.load(std::memory_order_acquire);
    if (b == 0 || b + 2 < block + 1) return false; // never written, or older than two blocks
    value = g_bus[id].value.load(std::memory_order_relaxed);
    return true;
}

Sidechain::~Sidechain()
{
    const int id = Id();
    if (id >= 1 && id <= kMaxSidechainId) g_bus[id].block.store(0, std::memory_order_release); // gone: readers switch off at once
}

const std::vector<ParamInfo>& Sidechain::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Base", K::Linear, 0, 100, 0, "%"},
        {"Volume", K::Linear, 0, 200, 100, "%"},
        {"Tension", K::Linear, -100, 100, 0, "%"},
        {"Decay", K::Log, 1, 2000, 200, "ms"},
        {"Invert", K::Toggle, 0, 1, 0},
        {"Mute", K::Toggle, 0, 1, 0},
        {"ID", K::Hidden, 1, float(kMaxSidechainId), 1},
    };
    return ps;
}

void Sidechain::Process(float* lr, int frames, const FxContext& ctx)
{
    const float step = 1.f / std::max(1.f, Get(kDecay) / 1000.f * rate_);
    const float shape = std::pow(2.f, Get(kTension) / 50.f); // -100 -> 0.25 (fast fall, long tail), +100 -> 4 (hold, then drop)
    float blockMax = 0;
    for (int i = 0; i < frames; ++i) {
        const float x = std::max(std::fabs(lr[2 * i]), std::fabs(lr[2 * i + 1]));
        if (x >= env_) { peak_ = x; phase_ = 1; } // instant attack: restart the fall from the new peak
        else phase_ = std::max(0.f, phase_ - step);
        env_ = peak_ * std::pow(phase_, 1.f / shape);
        blockMax = std::max(blockMax, env_);
    }
    if (Get(kMute) >= .5f) std::fill(lr, lr + 2 * frames, 0.f);
    const float base = Get(kBase) / 100.f, vol = Get(kVolume) / 100.f;
    const float v = std::clamp(Get(kInvert) >= .5f ? base - vol * blockMax : base + vol * blockMax, 0.f, 1.f);
    value_.store(v, std::memory_order_relaxed);
    SidechainPublish(Id(), v, ctx.block);
}

std::string Sidechain::Status() const
{
    char b[48];
    std::snprintf(b, sizeof b, "#%d  out %.2f", Id(), Value());
    return b;
}

/* ------------------------------------------------------------ analyzer */

SampleRing::SampleRing() : l_(new std::atomic<float>[kSize]), r_(new std::atomic<float>[kSize])
{
    for (int i = 0; i < kSize; ++i) { l_[i].store(0.f, std::memory_order_relaxed); r_[i].store(0.f, std::memory_order_relaxed); }
}

void SampleRing::Push(float l, float r)
{
    l_[w_ % kSize].store(l, std::memory_order_relaxed);
    r_[w_ % kSize].store(r, std::memory_order_relaxed);
    ++w_;
}

int SampleRing::Capture(float* l, float* r, int n) const
{
    const uint64_t w = written_.load(std::memory_order_acquire);
    n = int(std::min<uint64_t>(uint64_t(std::min(n, kSize)), w));
    for (int i = 0; i < n; ++i) {
        const uint64_t k = (w - uint64_t(n) + uint64_t(i)) % kSize;
        l[i] = l_[k].load(std::memory_order_relaxed);
        r[i] = r_[k].load(std::memory_order_relaxed);
    }
    return n;
}

Analyzer::Analyzer() : mom_(-INFINITY), short_(-INFINITY) {}

const std::vector<ParamInfo>& Analyzer::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"View", K::Choice, 0, 1, 0, "", {"Spectrum", "Sonogram"}},
        {"Source", K::Choice, 0, 4, 0, "", {"Mid (L+R)", "Side (L-R)", "Left", "Right", "Left + Right"}},
        {"FFT size", K::Choice, 0, 3, 2, "", {"1024", "2048", "4096", "8192"}},
        {"Smoothing", K::Choice, 0, 3, 2, "", {"Off", "1/12 oct", "1/6 oct", "1/3 oct"}},
        {"Slope", K::Choice, 0, 3, 2, "", {"0 dB/oct", "3 dB/oct", "4.5 dB/oct", "6 dB/oct"}},
        {"Speed", K::Choice, 0, 2, 1, "", {"Fast", "Medium", "Slow"}},
        {"Range", K::Choice, 0, 2, 1, "", {"60 dB", "90 dB", "120 dB"}},
        {"Peak hold", K::Toggle, 0, 1, 1},
    };
    return ps;
}

void Analyzer::Prepare(int rate)
{
    rate_ = rate;
    // ITU-R BS.1770 K-weighting, designed for this sample rate (same constants as libebur128)
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = .7071752369554196;
        const double K = std::tan(3.14159265358979 * f0 / rate), Vh = std::pow(10.0, G / 20), Vb = std::pow(Vh, .4996667741545416);
        const double a0 = 1 + K / Q + K * K;
        shelf_.b0 = float((Vh + Vb * K / Q + K * K) / a0);
        shelf_.b1 = float(2 * (K * K - Vh) / a0);
        shelf_.b2 = float((Vh - Vb * K / Q + K * K) / a0);
        shelf_.a1 = float(2 * (K * K - 1) / a0);
        shelf_.a2 = float((1 - K / Q + K * K) / a0);
    }
    {
        const double f0 = 38.13547087602444, Q = .5003270373238773;
        const double K = std::tan(3.14159265358979 * f0 / rate), a0 = 1 + K / Q + K * K;
        highpass_.b0 = 1;
        highpass_.b1 = -2;
        highpass_.b2 = 1;
        highpass_.a1 = float(2 * (K * K - 1) / a0);
        highpass_.a2 = float((1 - K / Q + K * K) / a0);
    }
    blockLen_ = std::max(1, rate / 10);
    blockSum_ = 0;
    blockN_ = blockIdx_ = blocksFilled_ = 0;
}

void Analyzer::Process(float* lr, int frames, const FxContext&)
{
    float peak = peak_.load(std::memory_order_relaxed) * std::exp(-frames / (1.5f * rate_)); // meter falls back
    for (int i = 0; i < frames; ++i) {
        const float l = lr[2 * i], r = lr[2 * i + 1];
        ring_.Push(l, r);
        peak = std::max(peak, std::max(std::fabs(l), std::fabs(r)));
        const float kl = highpass_.run(shelf_.run(l, 0), 0), kr = highpass_.run(shelf_.run(r, 1), 1);
        blockSum_ += double(kl) * kl + double(kr) * kr;
        if (++blockN_ == blockLen_) { // a 100 ms block is complete: update momentary and short-term
            blocks_[blockIdx_] = blockSum_ / blockLen_;
            blockIdx_ = (blockIdx_ + 1) % 30;
            blocksFilled_ = std::min(blocksFilled_ + 1, 30);
            blockSum_ = 0;
            blockN_ = 0;
            auto lufs = [&](int n) {
                double sum = 0;
                for (int k = 1; k <= n; ++k) sum += blocks_[(blockIdx_ - k + 30) % 30];
                const double ms = sum / n;
                return ms > 1e-12 ? float(-0.691 + 10 * std::log10(ms)) : -INFINITY;
            };
            mom_.store(lufs(std::min(4, blocksFilled_)), std::memory_order_relaxed);
            short_.store(lufs(blocksFilled_), std::memory_order_relaxed);
        }
    }
    ring_.Publish();
    peak_.store(peak, std::memory_order_relaxed);
}

float Analyzer::PeakDb() const
{
    const float p = peak_.load(std::memory_order_relaxed);
    return p > 1e-6f ? 20 * std::log10(p) : -INFINITY;
}

/* ------------------------------------------------------------ squash (multiband up / down) */

void Squash::Svf::set(float fc, int rate)
{
    const float g = std::tan(3.14159265f * std::min(fc, rate * .45f) / rate);
    a1 = 1.f / (1.f + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
}

void Squash::Svf::run(float x, float& lp, float& hp)
{
    const float v3 = x - ic2;
    const float v1 = a1 * ic1 + a2 * v3;
    const float v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1;
    ic2 = 2 * v2 - ic2;
    lp = v2;
    hp = x - k * v1 - v2;
}

const std::vector<ParamInfo>& Squash::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Depth", K::Linear, 0, 100, 100, "%"},
        {"Time", K::Linear, 0, 400, 100, "%"},
        {"In Gain", K::Linear, -24, 24, 0, "dB"},
        {"Out Gain", K::Linear, -24, 24, 0, "dB"},
        {"Upward", K::Linear, 0, 100, 100, "%"},
        {"Downward", K::Linear, 0, 100, 100, "%"},
        {"Low gain", K::Linear, -24, 24, 0, "dB"},
        {"Mid gain", K::Linear, -24, 24, 0, "dB"},
        {"High gain", K::Linear, -24, 24, 0, "dB"},
        {"Low / mid", K::Log, 40, 1000, 120, "Hz"},
        {"Mid / high", K::Log, 1000, 12000, 2500, "Hz"},
    };
    return ps;
}

void Squash::Prepare(int rate)
{
    rate_ = rate;
    for (int c = 0; c < 2; ++c) { xLow_[c] = Lr4{}; xHigh_[c] = Lr4{}; allpass_[c] = Lr4{}; }
    fLow_ = fHigh_ = -1;
    for (int b = 0; b < 3; ++b) {
        env_[b] = 0;
        gain_[b] = 0;
        level_[b].store(-120.f, std::memory_order_relaxed);
        gainOut_[b].store(0.f, std::memory_order_relaxed);
    }
}

void Squash::Process(float* lr, int frames, const FxContext&)
{
    const float fl = Get(kLowXover), fh = std::max(Get(kHighXover), fl * 1.5f);
    if (fl != fLow_ || fh != fHigh_) { // coefficients only (states kept: no click when turning the knobs)
        fLow_ = fl;
        fHigh_ = fh;
        for (int c = 0; c < 2; ++c) {
            for (Svf* s : {&xLow_[c].lp1, &xLow_[c].lp2, &xLow_[c].hp1, &xLow_[c].hp2}) s->set(fl, rate_);
            for (Svf* s : {&xHigh_[c].lp1, &xHigh_[c].lp2, &xHigh_[c].hp1, &xHigh_[c].hp2, &allpass_[c].lp1, &allpass_[c].lp2,
                           &allpass_[c].hp1, &allpass_[c].hp2})
                s->set(fh, rate_);
        }
    }
    // per-band attack / release (low bands slower), scaled by Time
    static const float kAttack[3] = {.040f, .020f, .010f}, kRelease[3] = {.280f, .200f, .130f};
    const float time = std::max(Get(kTime) / 100.f, .01f);
    float att[3], rel[3];
    for (int b = 0; b < 3; ++b) {
        att[b] = 1.f - smoothCoef(kAttack[b] * time, rate_);
        rel[b] = 1.f - smoothCoef(kRelease[b] * time, rate_);
    }
    const float up = Get(kUpward) / 100.f, down = Get(kDownward) / 100.f, depth = Get(kDepth) / 100.f;
    const float inG = dbToGain(Get(kInGain)), outG = dbToGain(Get(kOutGain));
    const float bandG[3] = {Get(kLowGain), Get(kMidGain), Get(kHighGain)};
    constexpr float kDownRatio = 6, kUpRatio = 3, kMaxLift = 24, kFloor = -80;
    float peakLevel[3] = {-120, -120, -120};
    for (int i = 0; i < frames; ++i) {
        float band[3][2];
        for (int c = 0; c < 2; ++c) {
            const float x = lr[2 * i + c] * inG;
            float lo, rest, mid, hi, a, b2;
            xLow_[c].split(x, lo, rest);
            xHigh_[c].split(rest, mid, hi);
            allpass_[c].split(lo, a, b2); // low band through the high crossover's allpass: bands sum flat
            band[0][c] = a + b2;
            band[1][c] = mid;
            band[2][c] = hi;
        }
        float outL = 0, outR = 0;
        for (int b = 0; b < 3; ++b) {
            // peak follower on the amplitude (in dB it would sag at every zero crossing)
            const float x = std::max(std::fabs(band[b][0]), std::fabs(band[b][1]));
            env_[b] = x > env_[b] ? att[b] * env_[b] + (1 - att[b]) * x : rel[b] * env_[b] + (1 - rel[b]) * x;
            const float lev = 20.f * std::log10(env_[b] + 1e-9f);
            peakLevel[b] = std::max(peakLevel[b], lev);
            float target = 0; // dB
            if (lev > kDownThresh) target = -(lev - kDownThresh) * (1 - 1 / kDownRatio) * down;
            else if (lev < kUpThresh && lev > kFloor) target = std::min(kMaxLift, (kUpThresh - lev) * (1 - 1 / kUpRatio)) * up;
            gain_[b] += (target - gain_[b]) * (1 - att[b]); // smooth the gain itself too
            const float g = dbToGain(gain_[b] + bandG[b]);
            outL += band[b][0] * g;
            outR += band[b][1] * g;
        }
        const float dl = lr[2 * i] * inG, dr = lr[2 * i + 1] * inG;
        lr[2 * i] = (dl * (1 - depth) + outL * depth) * outG;
        lr[2 * i + 1] = (dr * (1 - depth) + outR * depth) * outG;
    }
    for (int b = 0; b < 3; ++b) {
        level_[b].store(peakLevel[b], std::memory_order_relaxed);
        gainOut_[b].store(gain_[b], std::memory_order_relaxed);
    }
}

std::string Squash::Status() const
{
    char b[64];
    std::snprintf(b, sizeof b, "L %+.1f  M %+.1f  H %+.1f dB", GainDb(0), GainDb(1), GainDb(2));
    return b;
}

/* ------------------------------------------------------------ stereoscope */

const std::vector<ParamInfo>& Stereoscope::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Mode", K::Choice, 0, 2, 0, "", {"Goniometer", "Polar", "Panorama"}},
        {"Solo", K::Choice, 0, 4, 0, "", {"Off", "Mid", "Side", "Left", "Right"}},
        {"Auto gain", K::Toggle, 0, 1, 1},
        {"Zoom", K::Log, .25f, 16, 1, "x", {}, kAutoGain},
        {"Persistence", K::Linear, 0, 100, 50, "%"},
    };
    return ps;
}

void Stereoscope::Process(float* lr, int frames, const FxContext&)
{
    const double a = 1.0 - std::exp(-double(frames) / (.3 * rate_)); // ~300 ms smoothing, once per block
    double lr2 = 0, ll = 0, rr = 0, mm = 0, ss = 0;
    for (int i = 0; i < frames; ++i) {
        const float l = lr[2 * i], r = lr[2 * i + 1];
        ring_.Push(l, r);
        lr2 += double(l) * r; ll += double(l) * l; rr += double(r) * r;
        const double m = (l + r) * .5, s = (l - r) * .5;
        mm += m * m; ss += s * s;
    }
    ring_.Publish();
    cLR_ += (lr2 / frames - cLR_) * a; cLL_ += (ll / frames - cLL_) * a; cRR_ += (rr / frames - cRR_) * a;
    cM_ += (mm / frames - cM_) * a; cS_ += (ss / frames - cS_) * a;
    const double den = std::sqrt(cLL_ * cRR_);
    corr_.store(den > 1e-12 ? float(std::clamp(cLR_ / den, -1.0, 1.0)) : 1.f, std::memory_order_relaxed);
    width_.store(cM_ + cS_ > 1e-12 ? float(cS_ / (cM_ + cS_)) : 0.f, std::memory_order_relaxed);
    // balance: right vs left power; one silent side reads as fully left / right (+-60 dB)
    bal_.store(cLL_ + cRR_ > 1e-12 ? float(std::clamp(10 * std::log10((cRR_ + 1e-12) / (cLL_ + 1e-12)), -60.0, 60.0)) : 0.f,
               std::memory_order_relaxed);

    const int solo = int(Get(kSolo));
    if (solo == 0) return;
    for (int i = 0; i < frames; ++i) { // listen to one part, as mono
        const float l = lr[2 * i], r = lr[2 * i + 1];
        const float v = solo == 1 ? (l + r) * .5f : solo == 2 ? (l - r) * .5f : solo == 3 ? l : r;
        lr[2 * i] = lr[2 * i + 1] = v;
    }
}

std::string Stereoscope::Status() const
{
    char b[80];
    std::snprintf(b, sizeof b, "corr %+.2f  width %.0f%%  bal %+.1f dB%s", Correlation(), Width() * 100, BalanceDb(),
                  int(Get(kSolo)) ? "  SOLO" : "");
    return b;
}

/* ------------------------------------------------------------ oscilloscope */

const std::vector<ParamInfo>& Oscilloscope::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Sync", K::Choice, 0, 2, 0, "", {"Pitch", "Trigger", "Free"}},
        {"Cycles", K::Choice, 0, 5, 1, "", {"1", "2", "3", "4", "6", "8"}, kSync},
        {"Time", K::Log, 1, 500, 20, "ms"},
        {"Source", K::Choice, 0, 4, 0, "", {"Mid (L+R)", "Side (L-R)", "Left", "Right", "Left + Right"}},
        {"Auto gain", K::Toggle, 0, 1, 1},
        {"Zoom", K::Log, .25f, 16, 1, "x", {}, kAutoGain},
        {"Freeze", K::Toggle, 0, 1, 0},
    };
    return ps;
}

void Oscilloscope::Process(float* lr, int frames, const FxContext&)
{
    for (int i = 0; i < frames; ++i) ring_.Push(lr[2 * i], lr[2 * i + 1]);
    ring_.Publish();
}

std::string Oscilloscope::Status() const
{
    const float hz = detectedHz.load(std::memory_order_relaxed);
    if (hz <= 0) return "no pitch";
    static const char* names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const float midi = 69 + 12 * std::log2(hz / 440.f);
    const int key = int(std::lround(midi));
    char b[48];
    std::snprintf(b, sizeof b, "%.1f Hz  %s%d %+d ct", hz, names[((key % 12) + 12) % 12], key / 12 - 1, int(std::lround((midi - key) * 100)));
    return b;
}

std::string Analyzer::Status() const
{
    auto f = [](float v) {
        char b[16];
        if (std::isfinite(v) && v > -70) std::snprintf(b, sizeof b, "%.1f", v);
        else std::snprintf(b, sizeof b, "-inf");
        return std::string(b);
    };
    return "M " + f(Momentary()) + "  S " + f(ShortTerm()) + " LUFS   pk " + f(PeakDb()) + " dB";
}

namespace {

template <class T> std::unique_ptr<Effect> make() { return std::make_unique<T>(); }

} // namespace

std::unique_ptr<Effect> MakeGuitarDelay(); // GuitarDelay.cpp (QDelay port)
std::unique_ptr<Effect> MakeWowFlutter();
std::unique_ptr<Effect> MakeCurveGate(); // CurveGate.cpp
std::unique_ptr<Effect> MakeLimiter();   // Limiter.cpp
std::unique_ptr<Effect> MakeHighPass();  // HighPass.cpp
std::unique_ptr<Effect> MakeLowPass();   // LowPass.cpp
std::unique_ptr<Effect> MakeNoiseFx();   // NoiseFx.cpp
std::unique_ptr<Effect> MakePitchShifter(); // PitchShifter.cpp
std::unique_ptr<Effect> MakeSpectralFreeze(); // SpectralFx.cpp
std::unique_ptr<Effect> MakeSpectralSmear();
std::unique_ptr<Effect> MakeSpectralRobot();
std::unique_ptr<Effect> MakeSpectralWhisper();
std::unique_ptr<Effect> MakeSpectralGate();
std::unique_ptr<Effect> MakeFreqShifter(); // FreqShifter.cpp
std::unique_ptr<Effect> MakeRingMod(); // RingMod.cpp
std::unique_ptr<Effect> MakeTransientShaper(); // TransientShaper.cpp
std::unique_ptr<Effect> MakeWaveShaper(); // WaveShaper.cpp
std::unique_ptr<Effect> MakeConvolution(); // Convolution.cpp
std::unique_ptr<Effect> MakeMultibandComp(); // MultibandComp.cpp
std::unique_ptr<Effect> MakeNoteCircle(); // NoteCircle.cpp
std::unique_ptr<Effect> MakeDrumCircle(); // DrumCircle.cpp
std::unique_ptr<Effect> MakeRouteFx(); // RouteFx.cpp
std::unique_ptr<Effect> MakeNoteDelay(); // NoteDelay.cpp
std::unique_ptr<Effect> MakeRecorderFx(); // RecorderFx.cpp
std::unique_ptr<Effect> MakeShimmer(); // Shimmer.cpp
std::unique_ptr<Effect> MakeGlitchFx();  // GlitchFx.cpp
std::unique_ptr<Effect> MakeChordFx();   // ChordFx.cpp
std::unique_ptr<Effect> MakeLfoMod();    // ModFx.cpp
std::unique_ptr<Effect> MakeRandomMod();
std::unique_ptr<Effect> MakeFollowerMod();
std::unique_ptr<Effect> MakeStepsMod();
std::unique_ptr<Effect> MakeScaleFx();   // ScaleFx.cpp
std::unique_ptr<Effect> MakePitchFx();   // PitchFx.cpp
std::unique_ptr<Effect> MakeVelocityFx(); // VelocityFx.cpp
std::unique_ptr<Effect> MakePatternFx();  // PatternFx.cpp
std::unique_ptr<Effect> MakeTrackerFx();  // TrackerFx.cpp
std::unique_ptr<Effect> MakeTempoDelay(); // TempoDelay.cpp
std::unique_ptr<Effect> MakeVocoder();    // Vocoder.cpp
std::unique_ptr<Effect> MakeVoiceChanger(); // VoiceChanger.cpp

namespace {

} // namespace

const std::vector<EffectType>& EffectTypes()
{
    static const std::vector<EffectType> types = {
        {"echo", "Echo", "Delay with feedback, tempo sync, ping-pong", &make<Echo>},
        {"voicechanger", "Voice Changer", "Pitch and formant of a voice, separately (PSOLA): male <-> female, deeper, chipmunk; Robotic; mix", &MakeVoiceChanger},
        {"vocoder", "Vocoder", "On the voice channel: Carrier = an instrument channel (mute it); 8-32 bands, formant, sibilance, mixer", &MakeVocoder},
        {"tempodelay", "Tempo Delay", "Stereo delay in note steps: offsets, filters and cuts in the loop, cross feed, ducker, gate, mixer", &MakeTempoDelay},
        {"filter", "Filter", "Low/high/band-pass and notch with resonance", &make<Filter>},
        {"highpass", "High Pass", "Low cut, 6-48 dB/oct, resonance; sides only = mono bass", &MakeHighPass},
        {"lowpass", "Low Pass", "High cut, 6-48 dB/oct, resonance; sides or mid only", &MakeLowPass},
        {"pitchshift", "Pitch Shifter", "The audio up / down +-24 semitones, the tempo kept: Spectral (clean, chords) or Delay-line (quick, warbly); Mix", &MakePitchShifter},
        {"noise", "Noise", "The Noise Generator's 13 noises added to the audio: Follow (with the input's loudness) or Always (a steady bed)", &MakeNoiseFx},
        {"glitch", "Glitch", "Step-sequenced stutter, reverse, tape stop, gate, crush, pitch and filter, with chance per lane", &MakeGlitchFx},
        {"reverb", "Reverb", "Room reverb (Freeverb) with pre-delay", &make<Reverb>},
        {"convolution", "Convolution", "Reverb (or cabinet, telephone...) from a sample: any sound's echo on the channel; built-in rooms, halls, plate", &MakeConvolution},
        {"shimmer", "Shimmer", "Lush reverb with a pitch shifter in its feedback: the tail rises an octave (fifth ...) each pass, angelic", &MakeShimmer},
        {"compressor", "Compressor", "Peak compressor, soft knee, parallel mix", &make<Compressor>},
        {"transient", "Transient Shaper", "Attack and sustain of every hit louder or quieter, at any level: punchy or soft drums, tight or roomy", &MakeTransientShaper},
        {"distortion", "Distortion", "Soft/hard clip, fuzz, wavefold with tone", &make<Distortion>},
        {"waveshaper", "Waveshaper", "Distortion by a drawn curve: soft saturation, clipping, tube, foldback, bit steps; oversampled", &MakeWaveShaper},
        {"chorus", "Chorus", "1-3 modulated voices: thicker, wider sound", &make<Chorus>},
        {"flanger", "Flanger", "Swept comb filter (jet), feedback, tempo sync", &make<Flanger>},
        {"vibrato", "Vibrato", "Pitch vibrato in cents: shapes, sync, stereo, mid/side", &make<Vibrato>},
        {"stereo", "Stereo Expander", "Mid/side widener, mono-compatible, bass mono", &make<StereoExpander>},
        {"analyzer", "Analyzer", "Spectrum / sonogram with loudness (LUFS) and peak meter", &make<Analyzer>},
        {"oscilloscope", "Oscilloscope", "Waveform display, pitch-synced so notes stand still", &make<Oscilloscope>},
        {"sidechain", "Sidechain", "Peak controller: drives a Compressor's sidechain by ID", &make<Sidechain>},
        {"stereoscope", "Stereoscope", "Goniometer, polar and per-frequency panorama; correlation", &make<Stereoscope>},
        {"multiband", "Multiband Compressor", "Four bands, each its own compressor (threshold, ratio, attack, release, gain, solo, bypass): mastering, de-essing, taming lows", &MakeMultibandComp},
        {"squash", "Squash", "3-band upward + downward compressor (OTT-style)", &make<Squash>},
        {"lfo", "LFO", "Modulation: moves a slider with a wave (sine, triangle, saw, square), Hz or tempo-synced", &MakeLfoMod},
        {"random", "Random", "Modulation: moves a slider to random values, in steps or gliding", &MakeRandomMod},
        {"follower", "Env Follower", "Modulation (envelope follower): moves a slider with the loudness of this or another channel", &MakeFollowerMod},
        {"steps", "Steps", "Modulation: moves a slider through 8 / 16 drawn values, tempo-synced", &MakeStepsMod},
        {"chord", "Chord", "Note effect: every note plays up to six more (shifts), strummed, by velocity or chance", &MakeChordFx},
        {"arp", "Arpeggiator", "Note effect: plays held notes in a pattern, tempo-synced", &make<Arpeggiator>},
        {"glide", "Note Glide", "Note effect: mono, pitch slides between notes", &make<NoteGlide>},
        {"notecircle", "Note Circle", "Note effect: keyboards in rings under a turning disc you draw on; a key plays while a shape covers it", &MakeNoteCircle},
        {"drumcircle", "Drum Circle", "Note effect: a step sequencer in a circle, one note (drum) per ring; marked cells play as the playhead sweeps round", &MakeDrumCircle},
        {"route", "Route", "Note effect: brings in another channel's notes (at the end of its note chain, its input or after one of its note effects), so one sequencer plays several instruments", &MakeRouteFx},
        {"notedelay", "Note Delay", "Note effect: a latency; every note comes out later by a set time (ms or a note value)", &MakeNoteDelay},
        {"recorder", "Recorder", "Note effect: records the notes that reach it; drag the recording onto the piano roll", &MakeRecorderFx},
        {"pattern", "Pattern", "Note effect: a 16 / 32-step bass line (note, octave, accent, slide, tie / rest) started by a key", &MakePatternFx},
        {"tracker", "Tracker", "Note effect: one tracker column (note, volume, FX: arpeggio, slides, vibrato, retrigger, delay...) started by a key", &MakeTrackerFx},
        {"velocity", "Velocity", "Note effect: velocities onto a curve and range (drive, compand, random); clip, gate or fixed", &MakeVelocityFx},
        {"pitch", "Pitch", "Note effect: transpose by semitones or scale degrees; a range: block, fold or limit", &MakePitchFx},
        {"scale", "Scale", "Note effect: notes onto a scale (root, scale or a custom grid), transpose, fold, range", &MakeScaleFx},
        {"noterandom", "Note Random", "Note effect: a chance to move notes by random steps (add / sub / both)", &make<NoteRandom>},
        {"geq", "Graphic EQ", "10-band graphic equalizer, 31 Hz - 16 kHz, +-12 dB", &make<GraphicEq>},
        {"binaural", "Binaural Room", "Loudspeakers in a room over headphones (head model, reflections)", &make<BinauralRoom>},
        {"samplereducer", "Sample Reducer", "Lo-fi sample rate reducer (remake of TbT Sample Reducer): 7 modes", &make<SampleReducer>},
        {"preamp", "Preamp Warmth", "Soft tube-style saturation: drive, bias (even harmonics), tone", &make<PreampWarmth>},
        {"overdrive", "Green Overdrive", "Mid-hump overdrive (classic green pedal): drive, tone, level", &make<GreenOverdrive>},
        {"guitarphaser", "Guitar Phaser", "1970s 6-stage JFET phase shifter: 3 ramping speeds, 3 notches", &make<GuitarPhaser>},
        {"guitarreverb", "Guitar Reverb", "Late-60s amp spring reverb: 2-spring long tank, dwell, drip", &make<GuitarReverb>},
        {"overdrive2", "Yellow Overdrive", "Classic yellow overdrive: mid hump, asymmetric clipping, more drive", &make<YellowOverdrive>},
        {"distortion1", "Orange Distortion", "Classic orange hard-clipping distortion pedal: tone, level, dist", &make<OrangeDistortion>},
        {"wah", "Wah Wah", "Touch / auto / talking wah: up, down, sharp, humanizer, tempo, pedal", &make<WahWah>},
        {"spectral", "Spectral Bender", "Bends sound between pure tones and noise (spectral convolution)", &make<SpectralBender>},
        {"sfreeze", "Spectral Freeze", "Freeze: the sound of that moment held for ever (a drone / pad from anything); Fade, Blur, Mix", &MakeSpectralFreeze},
        {"ssmear", "Spectral Smear", "Every frequency's level drags out over Time: a ghostly wash, half reverb, half dream", &MakeSpectralSmear},
        {"srobot", "Spectral Robot", "Robot voice: anything at one buzzing pitch, words and timbre kept", &MakeSpectralRobot},
        {"swhisper", "Spectral Whisper", "Phases scrambled: breathy noise in the sound's own shape (whispered voice, ghost synth)", &MakeSpectralWhisper},
        {"sgate", "Spectral Gate", "Keeps the loudest frequencies (thin, whistly, underwater; or de-hiss), Invert: only the noise", &MakeSpectralGate},
        {"freqshift", "Frequency Shifter", "Every frequency moved by Hz: phasing, metallic bells, detuned radio; feedback spirals", &MakeFreqShifter},
        {"ringmod", "Ring Modulator", "The sound times a carrier wave (sine, triangle, square, saw): robot voices, bells; can follow the played note", &MakeRingMod},
        {"curvegate", "Curve Gate", "Volume follows a drawn curve in time with the song: gates, stutters, pumping", &MakeCurveGate},
        {"wowflutter", "Wow & Flutter", "Tape pitch wobble: slow drifting wow, fast flutter (ChowDSP model)", &MakeWowFlutter},
        {"guitardelay", "Guitar Delay", "Pedal delay (QDelay DSP): ping-pong, reverse, tape wow & flutter, saturation, ducking", &MakeGuitarDelay},
        {"guitarchorus", "Guitar Chorus", "Photocell vibe pedal: 4 phase stages, lamp throb, chorus / vibrato", &make<GuitarChorus>},
        {"limiter", "Limiter", "Lookahead brickwall limiter: maximize, true peak, soft clip, M/S, auto release", &MakeLimiter},
    };
    return types;
}

void SpectralKernel(float widthBands, std::vector<float>& out) { SpectralBender::Kernel(widthBands, out); }

std::unique_ptr<Effect> MakeEffect(const std::string& id)
{
    for (const EffectType& t : EffectTypes())
        if (id == t.id) {
            auto fx = t.make();
            fx->ResetParams();
            return fx;
        }
    return nullptr;
}

} // namespace daw
