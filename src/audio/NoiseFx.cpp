// Noise (effect): the Noise Generator's noise added to a channel's audio. Mode Follow: the noise
// follows the input's loudness (Attack / Release: how fast), so it sounds with the channel and goes
// quiet with it (air or grit on a snare, a vocal, a synth); Always: a steady bed at Level (vinyl
// crackle, rain, wind under a track; works on the master too); Duck: the steady bed dips while the
// input is above Threshold and comes back in the gaps; Gate: noise only while the input is above
// Threshold (a burst on every hit). Duck / Gate fade in over Attack and out over Release. The same 13 types, low pass, high pass
// and stereo width as the instrument; Pitch: the note of the playable types (Digital, Pitched).
#include "audio/Effects.h"
#include "audio/NoiseGen.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace daw {

namespace {

constexpr int kFirstKey = 24, kKeys = 73; // Pitch: C1 .. C7

std::vector<const char*> keyNames()
{
    static std::vector<std::string> s;
    static const char* const n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (s.empty())
        for (int k = 0; k < kKeys; ++k) s.push_back(std::string(n[(kFirstKey + k) % 12]) + std::to_string((kFirstKey + k) / 12 - 1));
    std::vector<const char*> out;
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}

class NoiseFx : public Effect {
public:
    enum { kMode, kType, kLevel, kAttack, kRelease, kDensity, kSpeed, kResonance, kWidth, kCutoff, kFilterReso, kHighPass, kPitch, kThreshold, kCount };

    NoiseFx() { synth_.SetParams(&np_); }
    const char* TypeId() const override { return "noise"; }
    const char* Name() const override { return "Noise"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = [] {
            const ParamInfo& type = NoiseGenParams::Params()[NoiseGenParams::kType];
            std::vector<ParamInfo> v = {
                {"Mode", K::Choice, 0, 3, 0, "", {"Follow", "Always", "Duck", "Gate"}},
                {"Type", K::Choice, type.min, type.max, 0, "", type.choices},
                {"Level", K::Linear, -60, 6, -18, "dB"},
                {"Attack", K::Log, 1, 1000, 5, "ms"},
                {"Release", K::Log, 5, 3000, 150, "ms"},
                {"Density", K::Linear, 0, 100, 50, "%"},
                {"Speed", K::Linear, 0, 100, 50, "%"},
                {"Resonance", K::Linear, 0, 100, 50, "%"},
                {"Width", K::Linear, 0, 100, 60, "%"},
                {"Cutoff", K::Log, 50, 20000, 20000, "Hz"},
                {"Filter reso", K::Linear, 0, 100, 0, "%"},
                {"High pass", K::Log, 20, 10000, 20, "Hz"},
                {"Pitch", K::Choice, 0, float(kKeys - 1), float(60 - kFirstKey), "", keyNames()},
                {"Threshold", K::Linear, -60, 0, -30, "dB"}, // (Duck, Gate)
            };
            return v;
        }();
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        using N = NoiseGenParams;
        static const std::vector<FxPreset> pr = {
            {"Snare air (follow)", {{kMode, 0}, {kType, N::kWhite}, {kLevel, -12}, {kAttack, 1}, {kRelease, 80}, {kHighPass, 3000}}},
            {"Vocal breath (follow)", {{kMode, 0}, {kType, N::kPink}, {kLevel, -24}, {kAttack, 10}, {kRelease, 200}, {kHighPass, 2000}, {kCutoff, 12000}}},
            {"Grit (follow)", {{kMode, 0}, {kType, N::kCrackle}, {kLevel, -15}, {kDensity, 70}, {kRelease, 100}}},
            {"Bitcrushed hash (follow)", {{kMode, 0}, {kType, N::kDigital}, {kLevel, -20}, {kPitch, 84 - kFirstKey}}},
            {"Vinyl crackle", {{kMode, 1}, {kType, N::kCrackle}, {kLevel, -30}, {kDensity, 40}, {kCutoff, 8000}}},
            {"Tape hiss", {{kMode, 1}, {kType, N::kWhite}, {kLevel, -42}, {kHighPass, 4000}, {kCutoff, 14000}}},
            {"Rain", {{kMode, 1}, {kType, N::kRain}, {kLevel, -24}, {kDensity, 60}}},
            {"Wind", {{kMode, 1}, {kType, N::kWind}, {kLevel, -24}, {kSpeed, 30}}},
            {"Ocean", {{kMode, 1}, {kType, N::kOcean}, {kLevel, -24}, {kSpeed, 25}}},
            {"Brown rumble", {{kMode, 1}, {kType, N::kBrown}, {kLevel, -30}, {kCutoff, 400}}},
            {"Breathing hiss (duck)", {{kMode, 2}, {kType, N::kWhite}, {kLevel, -36}, {kThreshold, -35}, {kAttack, 20}, {kRelease, 400}, {kHighPass, 4000}}},
            {"Rain in the gaps (duck)", {{kMode, 2}, {kType, N::kRain}, {kLevel, -24}, {kThreshold, -30}, {kAttack, 50}, {kRelease, 800}}},
            {"Noise burst (gate)", {{kMode, 3}, {kType, N::kWhite}, {kLevel, -12}, {kThreshold, -24}, {kAttack, 1}, {kRelease, 30}}},
            {"Crackle hits (gate)", {{kMode, 3}, {kType, N::kCrackle}, {kLevel, -12}, {kThreshold, -24}, {kDensity, 80}, {kRelease, 60}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        const ParamInfo& type = Params()[kType];
        const int t = std::clamp(int(Get(kType)), 0, int(type.choices.size()) - 1);
        char b[64];
        static const char* const modes[] = {"follow", "always", "duck", "gate"};
        std::snprintf(b, sizeof b, "%s %s %.0f dB", type.choices[size_t(t)], modes[std::clamp(int(Get(kMode)), 0, 3)], Get(kLevel));
        return b;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        env_ = det_ = gate_ = 0;
        synth_.Kill();
        key_ = -1;
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        using N = NoiseGenParams;
        // the noise: the instrument's, one note held (no envelope, no velocity, no key track)
        np_.Set(N::kType, Get(kType));
        np_.Set(N::kDensity, Get(kDensity));
        np_.Set(N::kSpeed, Get(kSpeed));
        np_.Set(N::kResonance, Get(kResonance));
        np_.Set(N::kWidth, Get(kWidth));
        np_.Set(N::kCutoff, Get(kCutoff));
        np_.Set(N::kFilterReso, Get(kFilterReso));
        np_.Set(N::kKeyTrack, 0);
        np_.Set(N::kHighPass, Get(kHighPass));
        np_.Set(N::kAttack, 1);
        np_.Set(N::kSustain, 100);
        np_.Set(N::kVelocity, 0);
        np_.Set(N::kVolume, 0);
        const int key = kFirstKey + std::clamp(int(Get(kPitch)), 0, kKeys - 1);
        if (key != key_) {
            if (key_ >= 0) synth_.Kill();
            synth_.NoteOn(key, 1.f);
            key_ = key;
        }
        if (int(buf_.size()) < 2 * frames) buf_.assign(size_t(2 * frames), 0.f);
        std::fill(buf_.begin(), buf_.begin() + 2 * frames, 0.f);
        synth_.Render(buf_.data(), frames, rate_);

        const float level = std::pow(10.f, Get(kLevel) / 20.f);
        const int mode = std::clamp(int(Get(kMode)), 0, 3);
        if (mode == 1) { // Always
            for (int i = 0; i < 2 * frames; ++i) lr[i] += buf_[size_t(i)] * level;
            return;
        }
        const float atk = 1.f - std::exp(-1.f / (std::max(1.f, Get(kAttack)) / 1000.f * float(rate_)));
        const float rel = 1.f - std::exp(-1.f / (std::max(5.f, Get(kRelease)) / 1000.f * float(rate_)));
        if (mode >= 2) { // Duck / Gate: is the input above Threshold? (a quick detector), the noise fades in / out
            const float thr = std::pow(10.f, Get(kThreshold) / 20.f);
            const float dAtk = 1.f - std::exp(-1.f / (.001f * float(rate_))), dRel = 1.f - std::exp(-1.f / (.05f * float(rate_)));
            for (int i = 0; i < frames; ++i) {
                const float peak = std::max(std::fabs(lr[2 * i]), std::fabs(lr[2 * i + 1]));
                det_ += (peak - det_) * (peak > det_ ? dAtk : dRel);
                const float target = det_ > thr ? 1.f : 0.f;
                gate_ += (target - gate_) * (target > gate_ ? atk : rel);
                const float g = (mode == 3 ? gate_ : 1.f - gate_) * level;
                lr[2 * i] += buf_[size_t(2 * i)] * g;
                lr[2 * i + 1] += buf_[size_t(2 * i + 1)] * g;
            }
            return;
        }
        // Follow: the input's peak level, smoothed (Attack up, Release down)
        for (int i = 0; i < frames; ++i) {
            const float peak = std::max(std::fabs(lr[2 * i]), std::fabs(lr[2 * i + 1]));
            env_ += (peak - env_) * (peak > env_ ? atk : rel);
            const float g = std::min(env_, 1.f) * level;
            lr[2 * i] += buf_[size_t(2 * i)] * g;
            lr[2 * i + 1] += buf_[size_t(2 * i + 1)] * g;
        }
    }

private:
    NoiseGenParams np_;
    NoiseGenSynth synth_;
    std::vector<float> buf_;
    int rate_ = 48000, key_ = -1;
    float env_ = 0, det_ = 0, gate_ = 0; // Follow's level; Duck / Gate: the detector, the noise's on (0..1)
};

} // namespace

std::unique_ptr<Effect> MakeNoiseFx() { return std::make_unique<NoiseFx>(); }

} // namespace daw
