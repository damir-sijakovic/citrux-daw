// Tempo Delay: a stereo delay timed in steps of a note value (6 x 1/16 ...), synced to the song
// tempo or to its own. Per side: time, an offset (both in steps), feedback, a filter (high / band /
// low pass with resonance) inside the feedback loop, so every repeat is filtered again; a cross
// feedback (ping-pong); a low cut and a high cut (1 or 2 poles) in the loop too. Ducker: the echoes
// duck while the input plays (Range, Speed = how fast they come back). Gate: echoes quieter than
// Threshold are cut (Speed = how fast). Mixer: Delay L / Delay R / Dry levels, each on / off.
// Link switches: the right side follows the left (filter, feedback, delay levels).
#include "audio/Effects.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr double kMaxSeconds = 8;

// a state-variable filter (TPT): low / band / high pass out of one state
struct Svf {
    float s1 = 0, s2 = 0;
    float g = 0, k = 1.414f, a1 = 0, a2 = 0, a3 = 0;
    void set(float fc, float q, float rate)
    {
        g = std::tan(kPi * std::clamp(fc, 10.f, rate * .45f) / rate);
        k = 1.f / std::max(q, .1f);
        a1 = 1.f / (1.f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    // 0 high pass, 1 band pass, 2 low pass
    float run(float x, int type)
    {
        const float v3 = x - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
        s1 = 2 * v1 - s1;
        s2 = 2 * v2 - s2;
        return type == 2 ? v2 : type == 1 ? v1 : x - k * v1 - v2;
    }
    void reset() { s1 = s2 = 0; }
};

// a one-pole low / high pass
struct OnePole {
    float z = 0, a = 0;
    void set(float fc, float rate) { a = 1.f - std::exp(-2.f * kPi * std::clamp(fc, 10.f, rate * .45f) / rate); }
    float low(float x) { z += (x - z) * a; return z; }
    float high(float x) { return x - low(x); }
};

class TempoDelay : public Effect {
public:
    enum {
        kSync, kTempo, kUnit, kTimeL, kTimeR, kOffsetOn, kOffsetL, kOffsetR,
        kFeedL, kFeedR, kFeedLink, kCross,
        kFiltL, kTypeL, kFreqL, kResoL, kFiltR, kTypeR, kFreqR, kResoR, kFiltLink,
        kHighCut, kHighCutFreq, kHighCutSlope, kLowCut, kLowCutFreq, kLowCutSlope,
        kDucker, kDuckRange, kDuckSpeed, kGate, kGateThresh, kGateSpeed,
        kDelayLOn, kDelayL, kDelayROn, kDelayR, kMixLink, kDryOn, kDry, kCount
    };

    const char* TypeId() const override { return "tempodelay"; }
    const char* Name() const override { return "Tempo Delay"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<const char*> types = {"HP", "BP", "LP"};
        static const std::vector<ParamInfo> ps = {
            {"Sync", K::Choice, 0, 1, 0, "", {"Song tempo", "Own tempo"}},
            {"Tempo", K::Linear, 40, 240, 120, "BPM"},
            {"Step", K::Choice, 0, 3, 2, "", {"1/4", "1/8", "1/16", "1/32"}},
            {"Time L (steps)", K::Linear, .25f, 32, 6, ""},
            {"Time R (steps)", K::Linear, .25f, 32, 6, ""},
            {"Offset", K::Toggle, 0, 1, 0},
            {"Offset L", K::Linear, -8, 8, 0, ""},
            {"Offset R", K::Linear, -8, 8, 0, ""},
            {"Feedback L", K::Linear, 0, 100, 40, "%"},
            {"Feedback R", K::Linear, 0, 100, 40, "%", {}, kFeedLink},
            {"Feedback link", K::Toggle, 0, 1, 1},
            {"Cross feed", K::Linear, 0, 100, 0, "%"},
            {"Filter L", K::Toggle, 0, 1, 0},
            {"Filter L type", K::Choice, 0, 2, 2, "", types},
            {"Filter L freq", K::Log, 20, 20000, 20000, "Hz"},
            {"Filter L reso", K::Linear, 0, 100, 0, "%"},
            {"Filter R", K::Toggle, 0, 1, 0, "", {}, kFiltLink},
            {"Filter R type", K::Choice, 0, 2, 2, "", types, kFiltLink},
            {"Filter R freq", K::Log, 20, 20000, 20000, "Hz", {}, kFiltLink},
            {"Filter R reso", K::Linear, 0, 100, 0, "%", {}, kFiltLink},
            {"Filter link", K::Toggle, 0, 1, 1},
            {"High cut", K::Toggle, 0, 1, 0},
            {"High cut freq", K::Log, 500, 20000, 20000, "Hz"},
            {"High cut slope", K::Choice, 0, 1, 1, "", {"1P", "2P"}},
            {"Low cut", K::Toggle, 0, 1, 0},
            {"Low cut freq", K::Log, 20, 2000, 20, "Hz"},
            {"Low cut slope", K::Choice, 0, 1, 1, "", {"1P", "2P"}},
            {"Ducker", K::Toggle, 0, 1, 0},
            {"Duck range", K::Linear, 0, 100, 30, "%"},
            {"Duck speed", K::Linear, 0, 100, 50, "%"},
            {"Gate", K::Toggle, 0, 1, 0},
            {"Gate threshold", K::Linear, -80, 0, -60, "dB"},
            {"Gate speed", K::Linear, 0, 100, 30, "%"},
            {"Delay L on", K::Toggle, 0, 1, 1},
            {"Delay L", K::Linear, -40, 6, 0, "dB"},
            {"Delay R on", K::Toggle, 0, 1, 1},
            {"Delay R", K::Linear, -40, 6, 0, "dB", {}, kMixLink},
            {"Mix link", K::Toggle, 0, 1, 1},
            {"Dry on", K::Toggle, 0, 1, 1},
            {"Dry", K::Linear, -40, 6, 0, "dB"},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Dotted 1/8 (3 x 1/16)", {{kTimeL, 3}, {kTimeR, 3}, {kFeedL, 45}}},
            {"Ping-pong 1/8", {{kTimeL, 2}, {kTimeR, 4}, {kFeedL, 0}, {kFeedLink, 0}, {kFeedR, 0}, {kCross, 55}}},
            {"Wide 6 / 6 offset", {{kTimeL, 6}, {kTimeR, 6}, {kOffsetOn, 1}, {kOffsetL, -3}, {kFeedL, 40}}},
            {"Dub: dark repeats", {{kUnit, 1}, {kTimeL, 3}, {kTimeR, 3}, {kFeedL, 70}, {kFiltL, 1}, {kFreqL, 1800}, {kResoL, 20},
                                   {kLowCut, 1}, {kLowCutFreq, 150}}},
            {"Telephone echoes", {{kTimeL, 3}, {kTimeR, 4}, {kFeedL, 55}, {kFiltL, 1}, {kTypeL, 1}, {kFreqL, 1400}, {kResoL, 45}}},
            {"Ducked vocal echo", {{kUnit, 1}, {kTimeL, 1}, {kTimeR, 1.5f}, {kFeedL, 35}, {kDucker, 1}, {kDuckRange, 80}, {kDuckSpeed, 40}}},
            {"Gated slapback", {{kUnit, 3}, {kTimeL, 3}, {kTimeR, 4}, {kFeedL, 20}, {kGate, 1}, {kGateThresh, -30}}},
            {"Echoes only (no dry)", {{kDryOn, 0}, {kTimeL, 3}, {kTimeR, 3}, {kFeedL, 50}}},
        };
        return pr;
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        size_ = size_t(kMaxSeconds * rate) + 4;
        buf_[0].assign(size_, 0.f);
        buf_[1].assign(size_, 0.f);
        write_ = 0;
        delay_[0] = delay_[1] = -1;
        for (auto& f : filt_) f.reset();
        for (auto& f : hc_) f.reset();
        for (auto& f : lc_) f.reset();
        for (auto& f : hc1_) f.z = 0;
        for (auto& f : lc1_) f.z = 0;
        inEnv_ = wetEnv_ = 0;
        duck_ = gate_ = 1;
    }

    std::string Status() const override
    {
        char b[64];
        std::snprintf(b, sizeof b, "L %.0f ms  R %.0f ms", msShown_[0].load(), msShown_[1].load());
        return b;
    }

    void Process(float* lr, int frames, const FxContext& ctx) override
    {
        if (size_ == 0) return;
        const float sr = float(rate_);
        // timing: steps of a note value at the song's or our own tempo, plus the offsets
        static const double kUnitBeats[4] = {1, .5, .25, .125};
        const double bpm = int(Get(kSync)) ? double(Get(kTempo)) : std::max(ctx.bpm, 1.0);
        const double stepSec = kUnitBeats[std::clamp(int(Get(kUnit)), 0, 3)] * 60.0 / bpm;
        const bool offs = Get(kOffsetOn) >= .5f;
        double target[2];
        for (int c = 0; c < 2; ++c) {
            const double steps = Get(c ? kTimeR : kTimeL) + (offs ? Get(c ? kOffsetR : kOffsetL) : 0.f);
            const double sec = std::clamp(steps * stepSec, .001, kMaxSeconds - .01);
            msShown_[c].store(float(sec * 1000), std::memory_order_relaxed);
            target[c] = std::clamp(sec * rate_, 1.0, double(size_ - 3));
            if (delay_[c] < 0) delay_[c] = target[c];
        }
        const double glide = 1.0 - std::exp(-1.0 / (0.05 * rate_)); // time changes glide (no clicks)
        // feedback, filters (the right side follows the left while linked)
        const bool fbLink = Get(kFeedLink) >= .5f, fLink = Get(kFiltLink) >= .5f, mLink = Get(kMixLink) >= .5f;
        const float fb[2] = {Get(kFeedL) / 100.f, (fbLink ? Get(kFeedL) : Get(kFeedR)) / 100.f};
        const float cross = Get(kCross) / 100.f;
        bool fOn[2];
        int fType[2];
        float loopComp[2] = {1, 1}; // the filter's resonance peak taken out of the feedback (repeats always fade)
        for (int c = 0; c < 2; ++c) {
            const int s = c && !fLink ? 1 : 0; // the side whose settings this channel uses
            fOn[c] = Get(s ? kFiltR : kFiltL) >= .5f;
            fType[c] = std::clamp(int(Get(s ? kTypeR : kTypeL)), 0, 2);
            const float q = .707f + Get(s ? kResoR : kResoL) / 100.f * 9.f;
            filt_[c].set(Get(s ? kFreqR : kFreqL), q, sr);
            if (fOn[c]) loopComp[c] = fType[c] == 1 ? 1.f : 1.f / q * .7071f; // band pass: normalised below
        }
        const bool hcOn = Get(kHighCut) >= .5f, lcOn = Get(kLowCut) >= .5f;
        const bool hc2 = int(Get(kHighCutSlope)) == 1, lc2 = int(Get(kLowCutSlope)) == 1;
        for (int c = 0; c < 2; ++c) {
            hc_[c].set(Get(kHighCutFreq), .707f, sr);
            lc_[c].set(Get(kLowCutFreq), .707f, sr);
            hc1_[c].set(Get(kHighCutFreq), sr);
            lc1_[c].set(Get(kLowCutFreq), sr);
        }
        // dynamics
        const bool ducker = Get(kDucker) >= .5f, gate = Get(kGate) >= .5f;
        const float range = Get(kDuckRange) / 100.f;
        auto speedCoef = [&](float speed) { // speed 0..100 %: 2 s .. 10 ms
            const float sec = 2.f * std::pow(.005f, speed / 100.f);
            return 1.f - std::exp(-1.f / (sec * sr));
        };
        const float duckRel = speedCoef(Get(kDuckSpeed)), duckAtt = 1.f - std::exp(-1.f / (.005f * sr));
        const float gateCoef = speedCoef(Get(kGateSpeed));
        const float gateThr = std::pow(10.f, Get(kGateThresh) / 20.f);
        const float envRel = 1.f - std::exp(-1.f / (.1f * sr));
        // mixer
        auto db = [](float d) { return std::pow(10.f, d / 20.f); };
        const float gL = Get(kDelayLOn) >= .5f ? db(Get(kDelayL)) : 0.f;
        const float gR = (mLink ? Get(kDelayLOn) : Get(kDelayROn)) >= .5f ? db(mLink ? Get(kDelayL) : Get(kDelayR)) : 0.f;
        const float gDry = Get(kDryOn) >= .5f ? db(Get(kDry)) : 0.f;

        for (int i = 0; i < frames; ++i) {
            const float in[2] = {lr[2 * i], lr[2 * i + 1]};
            float d[2];
            for (int c = 0; c < 2; ++c) { // read, filter (in the loop)
                delay_[c] += (target[c] - delay_[c]) * glide;
                double rp = double(write_) - delay_[c];
                if (rp < 0) rp += double(size_);
                const size_t r0 = size_t(rp), r1 = (r0 + 1) % size_;
                const float t = float(rp - double(r0));
                float x = buf_[c][r0] + (buf_[c][r1] - buf_[c][r0]) * t;
                if (fOn[c]) x = filt_[c].run(x, fType[c]) * (fType[c] == 1 ? filt_[c].k : 1.f); // band pass: peak 1
                if (hcOn) x = hc2 ? hc_[c].run(x, 2) : hc1_[c].low(x);
                if (lcOn) x = lc2 ? lc_[c].run(x, 0) : lc1_[c].high(x);
                d[c] = x;
            }
            for (int c = 0; c < 2; ++c) { // write: input + feedback + cross feedback, softly limited (100 %: no blow-up)
                const float w = in[c] + d[c] * fb[c] * loopComp[c] + d[1 - c] * cross * loopComp[1 - c];
                const float a = std::abs(w); // transparent up to 1, then a soft ceiling at 2
                buf_[c][write_] = a <= 1.f ? w : std::copysign(1.f + std::tanh(a - 1.f), w);
            }
            write_ = (write_ + 1) % size_;
            // ducker: the input's level pushes the echoes down
            const float lvl = std::max(std::abs(in[0]), std::abs(in[1]));
            inEnv_ = lvl > inEnv_ ? lvl : inEnv_ + (lvl - inEnv_) * envRel; // peaks at once, falls over 100 ms
            if (ducker) {
                const float want = 1.f - range * std::min(1.f, inEnv_ * 4.f);
                duck_ += (want - duck_) * (want < duck_ ? duckAtt : duckRel);
            } else duck_ = 1;
            // gate: echoes under the threshold close
            const float wl = std::max(std::abs(d[0]), std::abs(d[1]));
            wetEnv_ = wl > wetEnv_ ? wl : wetEnv_ + (wl - wetEnv_) * envRel;
            if (gate) gate_ = wetEnv_ >= gateThr ? 1.f : gate_ - gate_ * gateCoef; // opens at once, closes at Speed
            else gate_ = 1;
            const float wg = duck_ * gate_;
            lr[2 * i] = in[0] * gDry + d[0] * gL * wg;
            lr[2 * i + 1] = in[1] * gDry + d[1] * gR * wg;
        }
    }

private:
    int rate_ = 48000;
    size_t size_ = 0, write_ = 0;
    std::vector<float> buf_[2];
    double delay_[2] = {-1, -1};
    Svf filt_[2], hc_[2], lc_[2];
    OnePole hc1_[2], lc1_[2];
    float inEnv_ = 0, wetEnv_ = 0, duck_ = 1, gate_ = 1;
    std::atomic<float> msShown_[2] = {0.f, 0.f}; // for Status (UI thread)
};

} // namespace

std::unique_ptr<Effect> MakeTempoDelay() { return std::make_unique<TempoDelay>(); }

} // namespace daw
