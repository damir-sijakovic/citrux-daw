// Vocoder: goes on the voice (modulator) channel; Carrier picks an instrument channel (its audio
// after its effects, before its fader and mute: mute the carrier channel to hear only the vocoder).
// A bank of 8..32 band passes (log spaced, Low..High, 4th order) splits both: the modulator's level
// in each band (Attack, Release = the filter bank release) shapes the carrier's same band. Formant
// shifts the carrier's bands (+ up: smaller, - down: bigger). Width: narrow (more resonant) .. wide.
// Sibilance: the modulator's highs (s, t, f) let noise through, so words stay clear. Tilt: highs up
// / down. Mixer: Vocoded, Carrier mix and Voice mix (the modulator dry); Input flip swaps the roles.
#include "audio/Effects.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kMaxBands = 32;
constexpr int kRackChannels = 32; // (the engine's kChannels)

// RBJ band pass (0 dB peak), transposed direct form II
struct Bp {
    float b0 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void set(float fc, float q, float rate)
    {
        const float w = 2 * kPi * std::clamp(fc, 20.f, rate * .45f) / rate, al = std::sin(w) / (2 * q), a0 = 1 + al;
        b0 = al / a0; b2 = -al / a0; a1 = -2 * std::cos(w) / a0; a2 = (1 - al) / a0;
    }
    float run(float x)
    {
        const float y = b0 * x + z1;
        z1 = -a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void reset() { z1 = z2 = 0; }
};

class Vocoder : public Effect {
public:
    enum { kCarrier, kBands, kLow, kHigh, kAttack, kRelease, kFormant, kWidth, kSibilance, kTilt, kVocoded, kCarrierMix, kModMix, kFlip, kCount };

    const char* TypeId() const override { return "vocoder"; }
    const char* Name() const override { return "Vocoder"; }
    int SourceChannel() const override { return int(Get(kCarrier)) - 1; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Carrier", K::ChannelRef, 0, 32, 0},
            {"Bands", K::Choice, 0, 4, 2, "", {"8", "12", "16", "24", "32"}},
            {"Low", K::Log, 50, 500, 100, "Hz"},
            {"High", K::Log, 2000, 16000, 8000, "Hz"},
            {"Attack", K::Log, .5f, 100, 3, "ms"},
            {"Release", K::Log, 10, 2000, 80, "ms"},
            {"Formant", K::Linear, -12, 12, 0, "st"},
            {"Width", K::Linear, 0, 100, 50, "%"},
            {"Sibilance", K::Linear, 0, 100, 40, "%"},
            {"Tilt", K::Linear, -12, 12, 0, "dB"},
            {"Vocoded", K::Linear, 0, 100, 100, "%"},
            {"Carrier mix", K::Linear, 0, 100, 0, "%"},
            {"Voice mix", K::Linear, 0, 100, 0, "%"}, // the modulator, dry
            {"Input flip", K::Toggle, 0, 1, 0},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Classic robot (16 bands)", {{kBands, 2}, {kAttack, 3}, {kRelease, 60}, {kSibilance, 40}}},
            {"Clear speech (32 bands)", {{kBands, 4}, {kAttack, 2}, {kRelease, 50}, {kSibilance, 60}, {kTilt, 4}}},
            {"Lo-fi (8 bands)", {{kBands, 0}, {kLow, 150}, {kHigh, 5000}, {kRelease, 120}, {kSibilance, 20}}},
            {"Choir pad (slow)", {{kBands, 3}, {kAttack, 30}, {kRelease, 600}, {kWidth, 70}, {kSibilance, 15}}},
            {"Haunted (formant down)", {{kBands, 3}, {kFormant, -7}, {kRelease, 300}, {kSibilance, 30}}},
            {"Chipmunk (formant up)", {{kBands, 3}, {kFormant, 7}, {kSibilance, 50}}},
            {"Whisper machine", {{kBands, 4}, {kWidth, 85}, {kSibilance, 90}, {kTilt, 6}}},
            {"Half vocoded, half voice", {{kModMix, 50}, {kVocoded, 80}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        const int c = int(Get(kCarrier));
        if (c <= 0) return "pick a carrier channel";
        return "carrier CH " + std::to_string(c) + (heard_.load(std::memory_order_relaxed) ? "" : "  (silent)");
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        last_[0] = -1; // the bands are set again
        for (int b = 0; b < kMaxBands; ++b) {
            for (auto& f : mod_[b]) f.reset();
            for (auto& f : car_[b]) f.reset();
            env_[b] = 0;
        }
        hp1_.reset(); hp2_.reset(); nHp2_[0].reset(); nHp2_[1].reset();
        sibEnv_ = 0;
    }

    void Process(float* lr, int frames, const FxContext& ctx) override
    {
        const float sr = float(rate_);
        const int carrierCh = int(Get(kCarrier)) - 1;
        const float* tap = carrierCh >= 0 && carrierCh < kRackChannels && ctx.taps ? ctx.taps[carrierCh] : nullptr;
        if (!tap) { heard_.store(false, std::memory_order_relaxed); return; } // no carrier yet: the voice passes unchanged
        // the bands (set again when the settings change)
        static const int kN[5] = {8, 12, 16, 24, 32};
        const int n = kN[std::clamp(int(Get(kBands)), 0, 4)];
        const float lo = Get(kLow), hi = std::max(Get(kHigh), lo * 2), form = std::exp2(Get(kFormant) / 12);
        const float now[6] = {float(n), lo, hi, form, Get(kWidth), Get(kTilt)}; // (no strings: audio thread)
        if (!std::equal(now, now + 6, last_)) {
            std::copy(now, now + 6, last_);
            const float ratio = std::pow(hi / lo, 1.f / float(n - 1));
            const float qBase = 1.f / (std::sqrt(ratio) - 1.f / std::sqrt(ratio)); // neighbours meet at -3 dB
            const float q = qBase * std::pow(2.f, (50.f - Get(kWidth)) / 50.f);    // width: 2x narrower .. 2x wider
            for (int b = 0; b < n; ++b) {
                const float fc = lo * std::pow(ratio, float(b));
                for (auto& f : mod_[b]) f.set(fc, q, sr);
                for (auto& f : car_[b]) f.set(fc * form, q, sr);
                // tilt across the bands, and the level a 4th-order band loses (two 0 dB peaks: makeup)
                gain_[b] = std::pow(10.f, Get(kTilt) * (float(b) / float(n - 1) - .5f) / 20.f);
            }
            hp1_.set(6000, .7f, sr); hp2_.set(6000, .7f, sr);      // the modulator's sibilance detector
            nHp2_[0].set(7000, .7f, sr); nHp2_[1].set(7000, .7f, sr); // the noise it lets through
        }
        auto coef = [&](float ms) { return 1.f - std::exp(-1.f / std::max(1.f, ms / 1000.f * sr)); };
        const float att = coef(Get(kAttack)), rel = coef(Get(kRelease));
        const float sib = Get(kSibilance) / 100.f;
        const float wVoc = Get(kVocoded) / 100.f, wCar = Get(kCarrierMix) / 100.f, wMod = Get(kModMix) / 100.f;
        const bool flip = Get(kFlip) >= .5f;
        const float makeup = 2.f * std::sqrt(float(n)); // n narrow bands of an envelope ~0.1 each: back near unity
        bool heard = false;
        for (int i = 0; i < frames; ++i) {
            const float inL = lr[2 * i], inR = lr[2 * i + 1];
            const float tL = tap ? tap[2 * i] : 0.f, tR = tap ? tap[2 * i + 1] : 0.f;
            // the roles: the voice (this channel) modulates the carrier channel, or flipped
            const float m = flip ? .5f * (tL + tR) : .5f * (inL + inR);
            const float cL = flip ? inL : tL, cR = flip ? inR : tR;
            heard |= cL != 0 || cR != 0;
            float oL = 0, oR = 0;
            for (int b = 0; b < n; ++b) {
                const float mb = mod_[b][1].run(mod_[b][0].run(m));
                const float a = std::fabs(mb);
                env_[b] += (a - env_[b]) * (a > env_[b] ? att : rel);
                const float g = env_[b] * gain_[b];
                oL += car_[b][1].run(car_[b][0].run(cL)) * g;
                oR += car_[b][3].run(car_[b][2].run(cR)) * g;
            }
            oL *= makeup;
            oR *= makeup;
            // sibilance: the modulator's highs open noise (s, t, f stay understandable)
            if (sib > 0) {
                const float hs = std::fabs(hp2_.run(hp1_.run(m)));
                sibEnv_ += (hs - sibEnv_) * (hs > sibEnv_ ? att : rel);
                seed_ = seed_ * 1664525u + 1013904223u;
                const float w1 = float(seed_ >> 8) / 8388608.f - 1.f;
                seed_ = seed_ * 1664525u + 1013904223u;
                const float w2 = float(seed_ >> 8) / 8388608.f - 1.f;
                oL += nHp2_[0].run(w1) * sibEnv_ * sib * 4.f;
                oR += nHp2_[1].run(w2) * sibEnv_ * sib * 4.f;
            }
            const float dL = flip ? tL : inL, dR = flip ? tR : inR; // the modulator, dry
            lr[2 * i] = oL * wVoc + cL * wCar + dL * wMod;
            lr[2 * i + 1] = oR * wVoc + cR * wCar + dR * wMod;
        }
        heard_.store(heard, std::memory_order_relaxed);
    }

private:
    int rate_ = 48000;
    float last_[6] = {-1, 0, 0, 0, 0, 0}; // the settings the bands were made for
    Bp mod_[kMaxBands][2];      // the modulator: two band passes in a row (4th order) per band
    Bp car_[kMaxBands][4];      // the carrier: left (0, 1) and right (2, 3)
    float env_[kMaxBands] = {};
    float gain_[kMaxBands] = {};
    Bp hp1_, hp2_, nHp2_[2]; // the sibilance detector (two band passes around 6 kHz); the noise's band (7 kHz)
    float sibEnv_ = 0;
    uint32_t seed_ = 0xa341316cu;
    std::atomic<bool> heard_{false};
};

} // namespace

std::unique_ptr<Effect> MakeVocoder() { return std::make_unique<Vocoder>(); }

} // namespace daw
