// Guitar Delay and Wow & Flutter. Guitar Delay: a pedal-style stereo delay built from the DSP of QDelay by tilr
// (https://github.com/tiagolr/qdelay, GPL 3): its cubic delay line, the normal / ping-pong /
// reverse modes, the time smoothing, modulation, the TapeHead saturation in the feedback path
// (after JClones TapeHead), input ducking and the mix law; the tape wow & flutter are ChowDSP's
// (Analog Tape Model, GPL 3) as QDelay uses them. JUCE-free port; one delay line per side
// (QDelay's swing / feel / accent / pitch / phaser / diffusion are left out).
#include "audio/Effects.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <random>
#include <vector>

namespace daw {

namespace {

constexpr float kTwoPi = 6.28318530718f;
constexpr float kMaxSeconds = 4.f; // longest delay ("1 bar" down to 60 BPM)

// QDelay DelayLine (fixed allocation here: Prepare sizes it once)
class DelayLine {
public:
    void allocate(int n) { buf_.assign(size_t(std::max(4, n)), 0.f); size_ = int(buf_.size()); pos_ = 0; }
    void clear() { std::fill(buf_.begin(), buf_.end(), 0.f); }
    // writes at an offset from the write position without advancing it (QDelay: reverse input)
    void writeOffset(float s, int offset, bool overdub)
    {
        int w = pos_ + offset;
        while (w < 0) w += size_;
        while (w >= size_) w -= size_;
        if (overdub) buf_[size_t(w)] += s;
        else buf_[size_t(w)] = s;
    }
    void write(float s, bool overdub = false)
    {
        if (overdub) buf_[size_t(pos_)] += s;
        else buf_[size_t(pos_)] = s;
        if (++pos_ == size_) pos_ = 0;
    }
    float read3(float delay) const // cubic (Catmull-Rom)
    {
        float p = float(pos_) - delay;
        while (p < 0) p += float(size_);
        while (p >= float(size_)) p -= float(size_);
        const int i1 = int(p), i0 = (i1 - 1 + size_) % size_, i2 = (i1 + 1) % size_, i3 = (i1 + 2) % size_;
        const float f = p - float(i1);
        const float y0 = buf_[size_t(i0)], y1 = buf_[size_t(i1)], y2 = buf_[size_t(i2)], y3 = buf_[size_t(i3)];
        const float a0 = -.5f * y0 + 1.5f * y1 - 1.5f * y2 + .5f * y3, a1 = y0 - 2.5f * y1 + 2.f * y2 - .5f * y3, a2 = -.5f * y0 + .5f * y2;
        return ((a0 * f + a1) * f + a2) * f + y1;
    }
    int size() const { return size_; }

private:
    std::vector<float> buf_;
    int size_ = 4, pos_ = 0;
};

// QDelay RCFilter: one-pole smoother that snaps when close
struct RcFilter {
    double r = 1, state = 0;
    float eps = 1e-6f;
    void setup(float resistance, float rate) { r = 1.0 / (resistance * rate + 1); }
    float process(float in)
    {
        const double d = double(in) - state;
        if (std::fabs(d) < eps) state = in;
        else state += r * d;
        return float(state);
    }
    void reset(float v) { state = v; }
};

// Topology-preserving SVF (low / high-pass) for the feedback tone and the wow noise filter
struct Svf {
    float g = 0, k = 1.414f, a1 = 0, a2 = 0, a3 = 0, ic1 = 0, ic2 = 0;
    bool high = false;
    void set(float rate, float hz, float q, bool hp)
    {
        high = hp;
        g = std::tan(3.14159265f * std::clamp(hz, 5.f, rate * .45f) / rate);
        k = 1.f / q;
        a1 = 1.f / (1.f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    float process(float v0)
    {
        const float v3 = v0 - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2 * v1 - ic1;
        ic2 = 2 * v2 - ic2;
        return high ? v0 - k * v1 - v2 : v2;
    }
    void clear() { ic1 = ic2 = 0; }
};

// QDelay NoiseGen (xorshift, gaussian by summing)
struct NoiseGen {
    uint32_t state = 12345;
    float next()
    {
        uint32_t x = state;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state = x;
        return float(x) / 4294967296.f * 2.f - 1.f;
    }
    float gaussian()
    {
        float g = 0;
        for (int i = 0; i < 8; ++i) g += next();
        return g * .612f;
    }
};

// ChowDSP wow: a drifting sine plus an Ornstein-Uhlenbeck random walk
class Wow {
public:
    float curDepth = 0;
    void prepare(float rate)
    {
        rate_ = rate;
        depthSmooth_.setup(.15f, rate);
        amp_ = 1000.f * 1000.f / rate;
        phase_ = 0;
        lpf_.set(rate, 10.f, .707f, false);
        sqrtdelta_ = 1.f / std::sqrt(rate);
        T_ = 1.f / rate;
    }
    // amount 0..1 scales the depth (QDelay "tape amount"); QDelay defaults: depth .5, rate .5 Hz, drift .25, variance .25
    void prepareBlock(float amount, float depth = .5f, float rate = .5f, float drift = .25f, float variance = .25f)
    {
        depth_ = depth * depth * amount;
        const float freq = rate * (1.f + std::pow(drift_(rng_), 1.25f) * drift);
        angleDelta_ = kTwoPi * freq / rate_;
        const float amt = std::pow(variance, 1.25f);
        ohAmt_ = amt;
        damping_ = amt * 20.f + 1.f;
        mean_ = amt;
    }
    float lfo()
    {
        phase_ += angleDelta_;
        curDepth = depthSmooth_.process(depth_) * amp_;
        y_ += sqrtdelta_ * noise_.gaussian() * (1.f / 2.33f) * ohAmt_;
        y_ += damping_ * (mean_ - y_) * T_;
        return curDepth * (std::cos(phase_) + lpf_.process(y_));
    }
    void boundPhase() { while (phase_ >= kTwoPi) phase_ -= kTwoPi; }

private:
    float rate_ = 48000, depth_ = 0, amp_ = 0, phase_ = 0, angleDelta_ = 0;
    RcFilter depthSmooth_;
    Svf lpf_;
    NoiseGen noise_;
    float y_ = 0, sqrtdelta_ = 0, T_ = 0, ohAmt_ = 0, damping_ = 1, mean_ = 0;
    std::mt19937 rng_{777};
    std::uniform_real_distribution<float> drift_{0.f, 1.f};
};

// ChowDSP flutter: three harmonics of a fast capstan wobble
class Flutter {
public:
    float dcOffset = 0;
    void prepare(float rate)
    {
        rate_ = rate;
        depthSmooth_.setup(.15f, rate);
        amp1_ = -230.f * 1000.f / rate;
        amp2_ = -80.f * 1000.f / rate;
        amp3_ = -99.f * 1000.f / rate;
        dcOffset = 350.f * 1000.f / rate;
        p1_ = p2_ = p3_ = 0;
    }
    void prepareBlock(float amount, float depth = .1f, float rate = 10.f) // QDelay defaults: depth .1, rate 10 Hz
    {
        depth_ = depth * depth * amount;
        d1_ = kTwoPi * rate / rate_;
    }
    float lfo()
    {
        p1_ += d1_;
        p2_ += 2 * d1_;
        p3_ += 3 * d1_;
        return depthSmooth_.process(depth_) *
               (amp1_ * std::cos(p1_) + amp2_ * std::cos(p2_ + 13.f * 3.14159265f / 4.f) + amp3_ * std::cos(p3_ - 3.14159265f / 10.f));
    }
    void boundPhase()
    {
        while (p1_ >= kTwoPi) p1_ -= kTwoPi;
        while (p2_ >= kTwoPi) p2_ -= kTwoPi;
        while (p3_ >= kTwoPi) p3_ -= kTwoPi;
    }

private:
    float rate_ = 48000, depth_ = 0, amp1_ = 0, amp2_ = 0, amp3_ = 0, p1_ = 0, p2_ = 0, p3_ = 0, d1_ = 0;
    RcFilter depthSmooth_;
};

// QDelay's TapeHead-style saturation (JClones TapeHead): a resonant filter whose two states are
// soft-clipped; QDelay defaults (tape mode, drive .5, trim -6 dB, color 0, no bias / dynamics)
class TapeHead {
public:
    void prepare(float rate)
    {
        driveGain_ = std::pow(10.f, .5f) * .8f;
        trimGain_ = std::pow(10.f, -6.f / 20.f) * .7f;
        k1_ = 5.f / 7.f;
        k2_ = 2.f * std::sin(2100.f * 3.14159265f / rate);
        k3_ = 1.4f * -k2_;
        const float gain = rate < 88200.f ? 1.4f : 2.f;
        g3_ = std::pow(10.f, gain * 3.f / 20.f) * -k1_;
        // QDelay's stage has a small-signal gain of up to ~2 (+ its resonance): inside a feedback
        // loop that makes the repeats self-sustain. Measure the quiet response once (20 Hz-20 kHz)
        // and scale it to a peak of 1: Saturation adds dirt, never loop gain.
        float peak = 0;
        for (float hz = 20; hz < std::min(20000.f, rate * .45f); hz *= 1.25f) {
            clear();
            const int n = int(rate * std::max(.05f, 8.f / hz)), skip = n / 2;
            float mx = 0;
            for (int i = 0; i < n; ++i) {
                const float y = process(0, 1e-4f * std::sin(6.2831853f * hz * float(i) / rate));
                if (i >= skip) mx = std::max(mx, std::fabs(y));
            }
            peak = std::max(peak, mx / 1e-4f);
        }
        trimGain_ /= std::max(peak, 1e-3f);
        clear();
    }
    void clear() { for (auto& c : ch_) c = {}; }
    float process(int c, float x)
    {
        St& s = ch_[c];
        s.y1 += s.y2 * k2_;
        s.y3 = s.y1 * k1_ + s.y2 - x;
        s.y2 += s.y3 * k3_;
        return (s.y3 * g3_ + sat(s.y1) + sat(s.y2)) * trimGain_;
    }

private:
    float sat(float x) const
    {
        x *= driveGain_;
        return x < -1 ? -1.f : x > 1 ? 1.f : x * 1.5f - x * x * x * .5f;
    }
    struct St { float y1 = 0, y2 = 0, y3 = 0; } ch_[2];
    float driveGain_ = 1, trimGain_ = 1, k1_ = 0, k2_ = 0, k3_ = 0, g3_ = 0;
};

// QDelay Follower (detector mode): 0..1 while the input plays, smooth attack / release
struct Follower {
    float env = 0, atk = .1f, rel = .1f, thresh = .001f;
    void prepare(float rate, float attackMs, float releaseMs)
    {
        atk = std::exp(std::log(.2f) / (attackMs / 1000.f * rate));
        rel = std::exp(std::log(.2f) / (releaseMs / 1000.f * rate));
    }
    float process(float l, float r)
    {
        const float in = std::max(std::fabs(l), std::fabs(r)) > thresh ? 1.f : 0.f;
        env = in > env ? atk * env + (1 - atk) * in : rel * env + (1 - rel) * in;
        return env;
    }
};

class GuitarDelay : public Effect {
public:
    enum { kMode, kTime, kSync, kFeedback, kMix, kLowCut, kHighCut, kModDepth, kModRate, kTape, kSaturation, kDuck, kLevel };
    enum Mode { Normal, PingPong, Reverse };

    const char* TypeId() const override { return "guitardelay"; }
    const char* Name() const override { return "Guitar Delay"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Mode", K::Choice, 0, 2, 0, "", {"Normal", "Ping-pong", "Reverse"}},
            {"Time", K::Log, 20, 2000, 380, "ms", {}, kSync},
            {"Sync", K::Choice, 0, 8, 0, "", {"Off", "1/16", "1/8 T", "1/8", "1/8 D", "1/4", "1/4 D", "1/2", "1 bar"}},
            {"Feedback", K::Linear, 0, 110, 40, "%"}, // over 100 %: the repeats grow into oscillation (held by the loop clamp)
            {"Mix", K::Linear, 0, 100, 30, "%"},
            {"Low cut", K::Log, 20, 1000, 100, "Hz"},
            {"High cut", K::Log, 1000, 20000, 5000, "Hz"},
            {"Mod depth", K::Linear, 0, 100, 15, "%"},
            {"Mod rate", K::Log, .05f, 10, .7f, "Hz"},
            {"Tape", K::Linear, 0, 100, 0, "%"},
            {"Saturation", K::Linear, 0, 100, 0, "%"},
            {"Duck", K::Linear, 0, 100, 0, "%"},
            {"Level", K::Linear, -12, 12, 0, "dB"},
        };
        return ps;
    }

    void Prepare(int rate) override
    {
        rate_ = float(rate);
        const int n = int(std::ceil(kMaxSeconds * rate_)) + 8;
        for (auto& d : line_) d.allocate(n);
        for (auto& r : rev_) r.assign(size_t(2 * n), 0.f); // reverse: twice the delay
        for (auto& w : wowLine_) w.allocate(int(std::ceil(rate_ / 10)));
        timeSmooth_.setup(.15f, rate_);
        timeSmooth_.eps = .1f;
        modDepthSmooth_.setup(.15f, rate_);
        wow_.prepare(rate_);
        flutter_.prepare(rate_);
        tape_.prepare(rate_);
        duck_.prepare(rate_, 5, 500);
        first_ = true;
        clear();
    }

    std::string Status() const override
    {
        char b[48];
        std::snprintf(b, sizeof b, "%.0f ms", shownMs_);
        return b;
    }

    // Sync: 0 Off, 1 1/16, 2 1/8 T, 3 1/8, 4 1/8 D, 5 1/4, 6 1/4 D, 7 1/2, 8 1 bar
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Default", {}},
            {"Slapback", {{kTime, 110}, {kFeedback, 5}, {kMix, 35}, {kHighCut, 3500}, {kModDepth, 0}}},
            {"Dotted eighth lead", {{kSync, 4}, {kFeedback, 45}, {kMix, 30}, {kModDepth, 10}}},
            {"Analog warm", {{kTime, 350}, {kFeedback, 45}, {kLowCut, 150}, {kHighCut, 2500}, {kSaturation, 40}, {kModDepth, 20}, {kModRate, .5f}}},
            {"Tape echo", {{kTime, 300}, {kFeedback, 50}, {kMix, 35}, {kHighCut, 3500}, {kTape, 35}, {kSaturation, 30}, {kModDepth, 0}}},
            {"Ping-pong quarters", {{kMode, PingPong}, {kSync, 5}, {kFeedback, 45}, {kMix, 35}}},
            {"Reverse swell", {{kMode, Reverse}, {kTime, 600}, {kFeedback, 30}, {kMix, 45}, {kHighCut, 6000}}},
            {"Ambient wash", {{kTime, 700}, {kFeedback, 75}, {kMix, 40}, {kHighCut, 3000}, {kModDepth, 40}, {kModRate, .3f}, {kTape, 15}, {kDuck, 50}}},
            {"Ducked lead", {{kSync, 5}, {kFeedback, 40}, {kMix, 40}, {kDuck, 80}}},
            {"Lo-fi dub", {{kMode, PingPong}, {kSync, 6}, {kFeedback, 65}, {kMix, 40}, {kLowCut, 300}, {kHighCut, 1800}, {kSaturation, 50}, {kTape, 40}}},
            {"Runaway oscillation", {{kTime, 260}, {kFeedback, 105}, {kMix, 40}, {kHighCut, 3000}, {kSaturation, 60}}},
        };
        return pr;
    }

    void Process(float* lr, int frames, const FxContext& ctx) override
    {
        if (line_[0].size() <= 8) return;
        static const double kBeats[] = {0, .25, 1.0 / 3, .5, .75, 1, 1.5, 2, 4};
        const int sync = std::clamp(int(Get(kSync)), 0, 8);
        const double seconds = sync ? kBeats[sync] * 60.0 / std::max(ctx.bpm, 1.0) : Get(kTime) / 1000.0;
        const float time = float(std::clamp(seconds * rate_, 2.0, double(line_[0].size() - 4)));
        shownMs_ = time / rate_ * 1000.f;
        if (first_) { timeSmooth_.reset(time); first_ = false; }

        const int mode = std::clamp(int(Get(kMode)), 0, 2);
        if (mode != lastMode_) { clear(); lastMode_ = mode; } // switching modes starts clean (as QDelay's reverse)
        const float fb = Get(kFeedback) / 100.f;
        const float mix = Get(kMix) / 100.f;
        const float dryMix = mix <= .5f ? 1.f : 1.f - (mix - .5f) * 2.f, wetMix = mix <= .5f ? mix * 2.f : 1.f; // QDelay's mix law
        const float level = std::pow(10.f, Get(kLevel) / 20.f);
        const float sat = Get(kSaturation) / 100.f;
        const float satDry = 1.f - sat, satWet = sat; // linear blend: the clean and saturated repeats never add above 1
        const float duck = Get(kDuck) / 100.f;
        const float tapeAmt = Get(kTape) / 100.f;
        for (int c = 0; c < 2; ++c) {
            lowCut_[c].set(rate_, Get(kLowCut), .707f, true);
            highCut_[c].set(rate_, Get(kHighCut), .707f, false);
        }
        // modulation: up to 2 ms (QDelay: srate / 500 samples), at most half the delay
        const float modDepth = Get(kModDepth) / 100.f * std::min(rate_ / 500.f, time * .5f);
        const float modRate = Get(kModRate);
        // reverse: a buffer twice the delay; a full delay of reversed input is ready at its middle
        const int revSize = std::min(int(rev_[0].size()), int(std::ceil(time * 2)));
        const int fade = std::max(1, int(std::ceil(revSize * .05f))), mid = revSize / 2;
        if (tapeAmt > 0) { wow_.prepareBlock(tapeAmt); flutter_.prepareBlock(tapeAmt); }

        for (int i = 0; i < frames; ++i) {
            const float dryL = lr[2 * i], dryR = lr[2 * i + 1];
            float inL = dryL, inR = dryR;

            float md = modDepthSmooth_.process(modDepth), mod = 0;
            if (md > 1e-6f) {
                modPhase_ += modRate / rate_;
                if (modPhase_ > 1) modPhase_ -= 1;
                mod = std::sin(modPhase_ * kTwoPi) * md;
            }
            const float t = timeSmooth_.process(time);
            int offset = 0;
            if (mode == Reverse) { // the input replaced by the reversed buffer, written just behind the read head
                reverse(inL, inR, revSize, mid, fade);
                if (revSize > 1) offset = -revSize / 2 + 1;
                mod = 0; // QDelay: modulation does not play well with reverse
            }
            float v[2];
            for (int c = 0; c < 2; ++c) {
                float x = line_[c].read3(std::max(2.f, t + mod));
                x = highCut_[c].process(lowCut_[c].process(x)); // tone of every repeat
                if (sat > 0) x = x * satDry + tape_.process(c, x) * satWet;
                v[c] = std::clamp(x, -1.f, 1.f); // QDelay clamps the loop
            }
            if (mode == PingPong) { // mono in on the right, the repeats bounce across
                const float mono = (inL + inR) * .70710678f;
                line_[0].write(v[1] * fb);
                line_[1].write(mono + v[0] * fb);
            } else {
                line_[0].writeOffset(inL, offset, offset < 0);
                line_[1].writeOffset(inR, offset, offset < 0);
                line_[0].write(v[0] * fb, offset >= 0);
                line_[1].write(v[1] * fb, offset >= 0);
            }
            float wl = v[0], wr = v[1];
            if (tapeAmt > 0) { // wow & flutter on the echoes
                const float off = (flutter_.lfo() + flutter_.dcOffset + wow_.lfo() + wow_.curDepth) * rate_ * .001f;
                wowLine_[0].write(wl);
                wowLine_[1].write(wr);
                wl = wowLine_[0].read3(std::clamp(off, 2.f, float(wowLine_[0].size() - 3)));
                wr = wowLine_[1].read3(std::clamp(off, 2.f, float(wowLine_[1].size() - 3)));
            }
            if (duck > 0) { // echoes duck while you play
                const float g = 1.f - duck_.process(dryL, dryR) * duck;
                wl *= g;
                wr *= g;
            }
            lr[2 * i] = (dryL * dryMix + wl * wetMix) * level;
            lr[2 * i + 1] = (dryR * dryMix + wr * wetMix) * level;
        }
        wow_.boundPhase();
        flutter_.boundPhase();
    }

private:
    void clear()
    {
        for (auto& d : line_) d.clear();
        for (auto& r : rev_) std::fill(r.begin(), r.end(), 0.f);
        for (auto& w : wowLine_) w.clear();
        for (int c = 0; c < 2; ++c) { lowCut_[c].clear(); highCut_[c].clear(); }
        tape_.clear();
        revPos_ = 0;
    }

    // QDelay processReverse: plays the reverse buffer backwards, fading at its ends and middle
    void reverse(float& l, float& r, int size, int mid, int fade)
    {
        if (size < 2) return;
        revPos_ %= size;
        const int play = std::clamp(size - revPos_, 0, size - 1);
        float g = 1;
        if (play < fade) g = play / float(fade);
        if (play > size - fade) g = (size - play) / float(fade);
        if (play >= mid - fade && play <= mid) g = 1.f - (play - (mid - fade)) / float(fade);
        if (play > mid && play <= mid + fade) g = (play - mid) / float(fade);
        const float il = l, ir = r;
        l = rev_[0][size_t(play)] * g;
        r = rev_[1][size_t(play)] * g;
        revPos_ = (revPos_ + 1) % size;
        rev_[0][size_t(revPos_)] = il;
        rev_[1][size_t(revPos_)] = ir;
    }

    float rate_ = 48000, shownMs_ = 0;
    DelayLine line_[2], wowLine_[2];
    std::vector<float> rev_[2];
    int revPos_ = 0, lastMode_ = -1;
    RcFilter timeSmooth_, modDepthSmooth_;
    Svf lowCut_[2], highCut_[2];
    Wow wow_;
    Flutter flutter_;
    TapeHead tape_;
    Follower duck_;
    float modPhase_ = 0;
    bool first_ = true;
};

// Tape wow & flutter on its own (the same ChowDSP model as the delay's Tape, every setting open):
// wow = slow drifting pitch sway with random wander, flutter = fast capstan wobble. A short delay
// line read at a moving point; Mix below 100 % blends the steady signal back (chorus-like).
class WowFlutter : public Effect {
public:
    enum { kAmount, kWowDepth, kWowRate, kDrift, kVariance, kFlutterDepth, kFlutterRate, kMix };

    const char* TypeId() const override { return "wowflutter"; }
    const char* Name() const override { return "Wow & Flutter"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Amount", K::Linear, 0, 100, 50, "%"},
            {"Wow depth", K::Linear, 0, 100, 50, "%"},
            {"Wow rate", K::Log, .05f, 6, .5f, "Hz"},
            {"Wow drift", K::Linear, 0, 100, 25, "%"},
            {"Wow variance", K::Linear, 0, 100, 25, "%"},
            {"Flutter depth", K::Linear, 0, 100, 10, "%"},
            {"Flutter rate", K::Log, .5f, 50, 10, "Hz"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Gentle tape", {{kAmount, 30}}},
            {"Worn cassette", {{kAmount, 70}, {kWowDepth, 60}, {kWowRate, .8f}, {kVariance, 50}, {kFlutterDepth, 30}, {kFlutterRate, 12}}},
            {"Warped record", {{kAmount, 80}, {kWowDepth, 80}, {kWowRate, .55f}, {kDrift, 5}, {kVariance, 5}, {kFlutterDepth, 0}}},
            {"Old reel-to-reel", {{kAmount, 50}, {kWowDepth, 35}, {kFlutterDepth, 45}, {kFlutterRate, 7}}},
            {"Fast flutter", {{kAmount, 85}, {kWowDepth, 10}, {kFlutterDepth, 100}, {kFlutterRate, 18}}},
            {"Seasick", {{kAmount, 85}, {kWowDepth, 85}, {kWowRate, .3f}, {kDrift, 60}, {kVariance, 60}}},
            {"Tape chorus", {{kAmount, 60}, {kWowDepth, 60}, {kWowRate, 1.2f}, {kMix, 50}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = float(rate);
        for (auto& l : line_) { l.allocate(int(std::ceil(rate_ / 2))); } // 500 ms: slow wow sways far
        wow_.prepare(rate_);
        flutter_.prepare(rate_);
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        if (line_[0].size() <= 8) return;
        const float amt = Get(kAmount) / 100.f, mix = Get(kMix) / 100.f;
        // the pitch swing of a moving delay grows with its rate: scale the sway so Depth sets the
        // swing in cents at any rate (wow 100 % ~ +-110 cents, flutter 100 % ~ +-30 cents)
        const float wowRate = Get(kWowRate), flutRate = Get(kFlutterRate);
        wow_.prepareBlock(amt, Get(kWowDepth) / 100.f * std::sqrt(std::min(5.f, .5f / wowRate)), wowRate, Get(kDrift) / 100.f, Get(kVariance) / 100.f);
        flutter_.prepareBlock(amt, Get(kFlutterDepth) / 100.f * std::sqrt(.33f / flutRate), flutRate);
        const float msToSamples = rate_ * .001f, maxOff = float(line_[0].size() - 3);
        for (int i = 0; i < frames; ++i) {
            const float off = std::clamp((flutter_.lfo() + flutter_.dcOffset + wow_.lfo() + wow_.curDepth) * msToSamples, 2.f, maxOff);
            for (int c = 0; c < 2; ++c) {
                const float x = lr[2 * i + c];
                line_[c].write(x);
                // the steady part (Mix < 100 %) comes from the centre of the sway: a chorus, no fixed comb
                const float w = line_[c].read3(off), d = line_[c].read3(std::clamp((flutter_.dcOffset + wow_.curDepth) * msToSamples, 2.f, maxOff));
                lr[2 * i + c] = d + (w - d) * mix;
            }
        }
        wow_.boundPhase();
        flutter_.boundPhase();
    }

private:
    float rate_ = 48000;
    DelayLine line_[2];
    Wow wow_;
    Flutter flutter_;
};

} // namespace

std::unique_ptr<Effect> MakeGuitarDelay() { return std::make_unique<GuitarDelay>(); }
std::unique_ptr<Effect> MakeWowFlutter() { return std::make_unique<WowFlutter>(); }

} // namespace daw
