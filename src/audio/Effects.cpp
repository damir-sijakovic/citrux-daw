#include "audio/Effects.h"
#include <algorithm>
#include <cmath>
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
    if (ps[i].kind == ParamInfo::Kind::Choice || ps[i].kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

void Effect::ResetParams()
{
    const auto& ps = Params();
    for (size_t i = 0; i < ps.size() && i < kMaxParams; ++i) p_[i].store(ps[i].def, std::memory_order_relaxed);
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

template <class T> std::unique_ptr<Effect> make() { return std::make_unique<T>(); }

} // namespace

const std::vector<EffectType>& EffectTypes()
{
    static const std::vector<EffectType> types = {
        {"echo", "Echo", "Delay with feedback, tempo sync, ping-pong", &make<Echo>},
    };
    return types;
}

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
