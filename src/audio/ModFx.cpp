#include "audio/ModFx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {
constexpr double kTwoPi = 6.283185307179586;
using K = ParamInfo::Kind;
const std::vector<const char*> kSyncNames = {"Off (Hz)", "4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/8", "1/16", "1/32"};
const double kSyncBeats[] = {0, 16, 8, 4, 2, 1, .5, .25, .125};

ParamInfo hidden(const char* name, float max, float def = 0) { return {name, K::Hidden, 0, max, def, ""}; }

// the clock of the tempo-synced modulators: the song position while it plays, else their own
struct Clock {
    double ownBeat = 0;
    double beat(int frames, const FxContext& ctx)
    {
        if (ctx.playing) { ownBeat = ctx.beat; return ctx.beat; }
        ownBeat += frames * ctx.bpm / 60.0 / std::max(ctx.rate, 1);
        return ownBeat;
    }
};
} // namespace

uint32_t FxTypeHash(const char* s)
{
    uint32_t h = 2166136261u;
    for (; *s; ++s) h = (h ^ uint8_t(*s)) * 16777619u;
    return h % 999983u; // under a million: whole, and exact in a song file's 6 digits
}

std::vector<ParamInfo> ModFx::Common(std::vector<ParamInfo> own)
{
    std::vector<ParamInfo> v = {
        hidden("Target kind", 64), hidden("Target effect", 64), hidden("Target type", 999999), hidden("Target slider", 1000), hidden("Target base", 999999),
        {"Min", K::Linear, 0, 100, 0, "%"},
        {"Max", K::Linear, 0, 100, 100, "%"},
    };
    for (auto& p : own) v.push_back(p);
    return v;
}

void ModFx::Notes(const NoteBuf& in, NoteBuf& out, int, const FxContext&)
{
    for (int i = 0; i < in.size(); ++i) {
        out.push(in[i]);
        if (in[i].on && !in[i].bend) noteOn_ = true;
    }
}

std::string ModFx::Status() const
{
    if (!HasTarget()) return "no target: pick a slider";
    char b[32];
    std::snprintf(b, sizeof b, "%.0f %%", (Get(kMin) + (Get(kMax) - Get(kMin)) * shown.load()));
    return b;
}

float ModFx::Value(int frames, const FxContext& ctx, int channel)
{
    const float w = std::clamp(wave(frames, ctx, channel), 0.f, 1.f);
    noteOn_ = false;
    shown.store(w, std::memory_order_relaxed);
    const float lo = Get(kMin) / 100.f, hi = Get(kMax) / 100.f;
    return std::clamp(lo + (hi - lo) * w, 0.f, 1.f);
}

/* ------------------------------------------------------------ LFO */

namespace {
class LfoMod : public ModFx {
public:
    enum { kShape = kFirstOwn, kRate, kSync, kRetrigger, kPhase };
    const char* TypeId() const override { return "lfo"; }
    const char* Name() const override { return "LFO"; }
    const std::vector<ParamInfo>& Params() const override
    {
        static const std::vector<ParamInfo> ps = Common({
            {"Shape", K::Choice, 0, 4, 0, "", {"Sine", "Triangle", "Saw up", "Saw down", "Square"}},
            {"Rate", K::Log, .01f, 20, 1, "Hz", {}, kFirstOwn + 2}, // greyed while synced
            {"Sync", K::Choice, 0, 8, 0, "", kSyncNames},
            {"Retrigger", K::Toggle, 0, 1, 0},
            {"Phase", K::Linear, 0, 360, 0, "deg"},
        });
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Slow sweep (4 bars)", {{kSync, 1}}},
            {"Wobble 1/8", {{kSync, 6}, {kRetrigger, 1}}},
            {"Wobble 1/16", {{kSync, 7}}},
            {"Tremolo 6 Hz", {{kRate, 6}, {kMin, 40}}},
            {"Gentle drift", {{kRate, .1f}, {kMin, 35}, {kMax, 65}}},
            {"Square gate 1/16", {{kShape, 4}, {kSync, 7}}},
            {"Saw down per beat", {{kShape, 3}, {kSync, 5}, {kRetrigger, 1}}},
        };
        return pr;
    }
    void Prepare(int rate) override { rate_ = rate; phase_ = 0; }

protected:
    float wave(int frames, const FxContext& ctx, int) override
    {
        const int sync = std::clamp(int(Get(kSync)), 0, 8);
        const double beat = clock_.beat(frames, ctx);
        if (Get(kRetrigger) >= .5f && noteOn_) { anchor_ = beat; phase_ = 0; }
        double ph;
        if (sync > 0) { // the period in beats, from the song position (or the note that retriggered)
            const double from = Get(kRetrigger) >= .5f ? anchor_ : 0;
            ph = (beat - from) / kSyncBeats[sync];
        } else {
            phase_ += frames * double(Get(kRate)) / rate_;
            phase_ -= std::floor(phase_);
            ph = phase_;
        }
        ph += Get(kPhase) / 360.0;
        ph -= std::floor(ph);
        switch (std::clamp(int(Get(kShape)), 0, 4)) {
        case 0: return float(.5 - .5 * std::cos(kTwoPi * ph)); // starts at the bottom
        case 1: return float(ph < .5 ? ph * 2 : 2 - ph * 2);
        case 2: return float(ph);
        case 3: return float(1 - ph);
        default: return ph < .5 ? 1.f : 0.f;
        }
    }

private:
    int rate_ = 48000;
    double phase_ = 0, anchor_ = 0;
    Clock clock_;
};

/* ------------------------------------------------------------ Random */

class RandomMod : public ModFx {
public:
    enum { kStyle = kFirstOwn, kRate, kSync };
    const char* TypeId() const override { return "random"; }
    const char* Name() const override { return "Random"; }
    const std::vector<ParamInfo>& Params() const override
    {
        static const std::vector<ParamInfo> ps = Common({
            {"Style", K::Choice, 0, 1, 0, "", {"Step (jumps)", "Smooth (glides)"}},
            {"Rate", K::Log, .01f, 20, 2, "Hz", {}, kFirstOwn + 2}, // greyed while synced
            {"Sync", K::Choice, 0, 8, 0, "", kSyncNames},
        });
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Sample & hold 1/16", {{kSync, 7}}},
            {"Sample & hold 1/8", {{kSync, 6}}},
            {"Smooth wander", {{kStyle, 1}, {kRate, .5f}}},
            {"Drift (small, slow)", {{kStyle, 1}, {kRate, .15f}, {kMin, 42}, {kMax, 58}}},
            {"Per beat jumps", {{kSync, 5}}},
        };
        return pr;
    }
    void Prepare(int rate) override { rate_ = rate; phase_ = 0; }

protected:
    float wave(int frames, const FxContext& ctx, int) override
    {
        const int sync = std::clamp(int(Get(kSync)), 0, 8);
        double pos; // periods so far
        if (sync > 0) pos = clock_.beat(frames, ctx) / kSyncBeats[sync];
        else { phase_ += frames * double(Get(kRate)) / rate_; pos = phase_; }
        const long long n = (long long)std::floor(pos);
        if (n != period_) { // a new period: a new random value
            period_ = n;
            from_ = to_;
            seed_ = seed_ * 1664525u + 1013904223u;
            to_ = float(seed_ >> 8) / 16777216.f;
        }
        if (Get(kStyle) < .5f) return to_;
        const float t = float(pos - double(n));
        return from_ + (to_ - from_) * (.5f - .5f * std::cos(float(kTwoPi) * .5f * t)); // eased
    }

private:
    int rate_ = 48000;
    double phase_ = 0;
    long long period_ = -1;
    float from_ = .5f, to_ = .5f;
    uint32_t seed_ = 0x9e3779b9u;
    Clock clock_;
};

/* ------------------------------------------------------------ Follower */

class FollowerMod : public ModFx {
public:
    enum { kSource = kFirstOwn, kAttack, kRelease, kGain, kInvert };
    const char* TypeId() const override { return "follower"; }
    const char* Name() const override { return "Env Follower"; }
    const std::vector<ParamInfo>& Params() const override
    {
        static const std::vector<ParamInfo> ps = Common({
            {"Source", K::ChannelRef, 0, 32, 0},
            {"Attack", K::Log, 1, 500, 10, "ms"},
            {"Release", K::Log, 10, 3000, 250, "ms"},
            {"Gain", K::Linear, -24, 36, 12, "dB"},
            {"Invert", K::Toggle, 0, 1, 0},
        });
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Fast (drums)", {{kAttack, 2}, {kRelease, 120}}},
            {"Smooth (pads, vocals)", {{kAttack, 40}, {kRelease, 600}}},
            {"Duck (inverted)", {{kAttack, 3}, {kRelease, 200}, {kInvert, 1}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        const std::string s = ModFx::Status();
        return int(Get(kSource)) ? s + "  (CH " + std::to_string(int(Get(kSource))) + ")" : s + "  (this channel)";
    }
    void Prepare(int) override { env_ = 0; }

protected:
    float wave(int frames, const FxContext& ctx, int channel) override
    {
        const int src = int(Get(kSource)) > 0 ? int(Get(kSource)) - 1 : channel;
        const float level = ctx.levels && src >= 0 && src < 32 ? ctx.levels[src] : 0.f; // the last block's RMS
        const float sr = float(std::max(ctx.rate, 1));
        const float t = (level > env_ ? Get(kAttack) : Get(kRelease)) / 1000.f;
        env_ += (level - env_) * (1.f - std::exp(-float(frames) / (t * sr)));
        const float v = std::clamp(env_ * std::pow(10.f, Get(kGain) / 20.f), 0.f, 1.f);
        return Get(kInvert) >= .5f ? 1 - v : v;
    }

private:
    float env_ = 0;
};

} // namespace

/* ------------------------------------------------------------ Steps */

class StepsMod : public ModFx {
public:
    static constexpr int kMaxSteps = 16;
    enum { kCount = kFirstOwn, kRate, kGlide, kFirstStep };
    const char* TypeId() const override { return "steps"; }
    const char* Name() const override { return "Steps"; }
    const char* ViewTag() const override { return "fxsteps"; }
    const std::vector<ParamInfo>& Params() const override
    {
        static const std::vector<ParamInfo> ps = [] {
            std::vector<ParamInfo> own = {
                {"Steps", K::Choice, 0, 1, 1, "", {"8", "16"}},
                {"Step", K::Choice, 0, 3, 2, "", {"1/4", "1/8", "1/16", "1/32"}},
                {"Glide", K::Linear, 0, 100, 0, "%"},
            };
            static std::vector<std::string> names;
            for (int i = 0; i < kMaxSteps; ++i) names.push_back("Step " + std::to_string(i + 1));
            for (int i = 0; i < kMaxSteps; ++i) {
                ParamInfo p{names[size_t(i)].c_str(), K::Linear, 0, 1, (i % 4 == 0) ? 1.f : (i % 2 == 0 ? .5f : .25f), ""};
                p.inView = true;
                own.push_back(p);
            }
            return Common(own);
        }();
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        auto steps = [](std::initializer_list<float> v, std::vector<std::pair<int, float>> extra = {}) {
            std::vector<std::pair<int, float>> out = std::move(extra);
            int i = 0;
            for (float x : v) out.push_back({kFirstStep + i++, x});
            return out;
        };
        static const std::vector<FxPreset> pr = {
            {"Accents on the beat", steps({1, .25f, .5f, .25f, 1, .25f, .5f, .25f, 1, .25f, .5f, .25f, 1, .25f, .5f, .25f})},
            {"Rising", steps({0, .07f, .13f, .2f, .27f, .33f, .4f, .47f, .53f, .6f, .67f, .73f, .8f, .87f, .93f, 1})},
            {"Off-beat pumps", steps({0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0})},
            {"Smooth hills", steps({.2f, .5f, .9f, .6f, .3f, .7f, 1, .4f, .1f, .5f, .8f, .5f, .2f, .6f, .9f, .3f}, {{kGlide, 80}})},
            {"Trance gate", steps({1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 1, 0})},
        };
        return pr;
    }
    void Prepare(int) override { playing.store(-1); prev_ = cur_ = 0; step_ = -1; }

    int Count() const { return int(Get(kCount)) ? 16 : 8; }
    std::atomic<int> playing{-1};

protected:
    float wave(int frames, const FxContext& ctx, int) override
    {
        static const double kStep[] = {1, .5, .25, .125};
        const double sb = kStep[std::clamp(int(Get(kRate)), 0, 3)];
        const double pos = clock_.beat(frames, ctx) / sb;
        const int n = Count();
        const long long k = (long long)std::floor(pos);
        const int s = int(((k % n) + n) % n);
        if (s != step_) { step_ = s; prev_ = cur_; playing.store(s); }
        cur_ = Get(kFirstStep + s);
        const float glide = Get(kGlide) / 100.f;
        if (glide <= 0) return cur_;
        const float t = std::clamp(float(pos - double(k)) / glide, 0.f, 1.f); // into the step, over its glide part
        return prev_ + (cur_ - prev_) * t;
    }

private:
    int step_ = -1;
    float prev_ = 0, cur_ = 0;
    Clock clock_;
};

int StepsCount(const Effect* fx) { auto* s = dynamic_cast<const StepsMod*>(fx); return s ? s->Count() : 0; }
int StepsPlaying(const Effect* fx) { auto* s = dynamic_cast<const StepsMod*>(fx); return s ? s->playing.load() : -1; }
float StepsValue(const Effect* fx, int i) { return fx ? fx->Get(StepsMod::kFirstStep + std::clamp(i, 0, 15)) : 0; }
void StepsSetValue(Effect* fx, int i, float v) { if (fx) fx->Set(StepsMod::kFirstStep + std::clamp(i, 0, 15), std::clamp(v, 0.f, 1.f)); }

std::unique_ptr<Effect> MakeLfoMod() { return std::make_unique<LfoMod>(); }
std::unique_ptr<Effect> MakeRandomMod() { return std::make_unique<RandomMod>(); }
std::unique_ptr<Effect> MakeFollowerMod() { return std::make_unique<FollowerMod>(); }
std::unique_ptr<Effect> MakeStepsMod() { return std::make_unique<StepsMod>(); }

} // namespace daw
