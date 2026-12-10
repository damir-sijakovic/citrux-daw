// Ring Modulator: the audio multiplied by a carrier wave. Every frequency f in the sound becomes
// f + carrier and f - carrier, and f itself is gone: robot voices, clangy bells, sci-fi metal.
// Unlike the Frequency Shifter (always a sine), the carrier can be a triangle, a square or a saw
// (many more tones: the rough sound of old analog ring modulators), it can Follow the note the
// channel plays (carrier = note x interval, so the clang stays in tune across the keyboard),
// and an LFO can sweep it (warbling sci-fi). Amount blends towards plain amplitude modulation
// (the original kept, sidebands added). No delay.
#include "audio/Effects.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {

constexpr double kTwoPi = 6.283185307179586;

// PolyBLEP: smooths a jump in a naive wave (fewer aliasing whistles at high carriers)
double Blep(double t, double dt)
{
    if (t < dt) { t /= dt; return t + t - t * t - 1; }
    if (t > 1 - dt) { t = (t - 1) / dt; return t * t + t + t + 1; }
    return 0;
}

class RingMod : public Effect {
public:
    enum { kWave, kMode, kFreq, kInterval, kFine, kGlide, kLfoRate, kLfoDepth, kAmount, kStereo, kMix, kCount };
    const char* TypeId() const override { return "ringmod"; }
    const char* Name() const override { return "Ring Modulator"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Carrier", K::Choice, 0, 3, 0, "", {"Sine", "Triangle", "Square", "Saw"}},
            {"Mode", K::Choice, 0, 1, 0, "", {"Fixed Hz", "Follow note"}},
            {"Frequency", K::Log, 1, 5000, 200, "Hz"},
            {"Interval", K::Linear, -24, 36, 7, "st"},
            {"Fine", K::Linear, -100, 100, 0, "ct"},
            {"Glide", K::Linear, 0, 500, 0, "ms"},
            {"LFO rate", K::Log, .05f, 20, 1, "Hz"},
            {"LFO depth", K::Linear, 0, 100, 0, "%"},
            {"Amount", K::Linear, 0, 100, 100, "%"},
            {"Stereo", K::Linear, 0, 100, 0, "%"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        // Wave, Mode, Freq, Interval, Fine, Glide, LfoRate, LfoDepth, Amount, Stereo, Mix
        static const std::vector<FxPreset> pr = {
            P("Robot voice", 0, 0, 30, 7, 0, 0, 1, 0, 100, 0, 100),
            P("Clangy bells", 0, 0, 440, 7, 0, 0, 1, 0, 100, 0, 100),
            P("Tuned bells (fifth)", 0, 1, 200, 7, 0, 0, 1, 0, 100, 0, 100),
            P("Tuned metal (tritone)", 1, 1, 200, 6, 0, 0, 1, 0, 100, 20, 100),
            P("Octave grit", 2, 1, 200, 12, 0, 20, 1, 0, 80, 0, 100),
            P("Analog square", 2, 0, 180, 7, 0, 0, 1, 0, 100, 0, 100),
            P("Sci-fi warble", 0, 0, 600, 7, 0, 0, 3, 60, 100, 40, 100),
            P("Slow sweep", 1, 0, 300, 7, 0, 0, .1f, 90, 100, 30, 70),
            P("Tremolo", 0, 0, 6, 7, 0, 0, 1, 0, 50, 50, 100),
            P("Saw buzz", 3, 1, 200, 0, 0, 0, 1, 0, 100, 0, 100),
        };
        return pr;
    }
    std::string Status() const override
    {
        char b[32];
        std::snprintf(b, sizeof b, "%.1f Hz", shownHz_.load(std::memory_order_relaxed));
        return b;
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        phase_[0] = phase_[1] = lfo_ = 0;
        dc_[0] = dc_[1] = 0;
        hz_ = -1;
        nHeld_ = 0;
    }
    void HearNote(int key, bool on) override
    {
        // the held keys, latest last: the carrier follows the newest; releasing it falls back to the
        // one before; with none held, the last note stays (the tail keeps its pitch)
        for (int i = 0; i < nHeld_; ++i)
            if (held_[i] == key) { std::copy(held_ + i + 1, held_ + nHeld_, held_ + i); --nHeld_; break; }
        if (on) {
            if (nHeld_ == kHeld) { std::copy(held_ + 1, held_ + kHeld, held_); --nHeld_; }
            held_[nHeld_++] = key;
        }
        if (nHeld_ > 0) key_ = held_[nHeld_ - 1];
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        const int wave = std::clamp(int(Get(kWave)), 0, 3);
        double target;
        if (int(Get(kMode)) == 1)
            target = 440.0 * std::pow(2.0, (key_ - 69 + Get(kInterval) + Get(kFine) / 100.0) / 12.0);
        else
            target = double(Get(kFreq)) * std::pow(2.0, Get(kFine) / 1200.0);
        if (hz_ < 0) hz_ = target;
        const double glide = Get(kGlide) / 1000.0;
        const double gk = glide > 0 ? 1 - std::exp(-1.0 / (glide * rate_ / 4)) : 1; // ~ settled within Glide
        const double lfoInc = Get(kLfoRate) / rate_;
        const double lfoSt = Get(kLfoDepth) / 100.0 * 24; // the LFO sweeps the carrier up to +-2 octaves
        const float amount = Get(kAmount) / 100.f, mix = Get(kMix) / 100.f;
        const float ringK = std::sin(amount * 1.5707963f), keepK = std::cos(amount * 1.5707963f); // equal power
        const float dcK = 1.f - std::exp(-kTwoPi * 8.0 / rate_); // the DC blocker (8 Hz)
        const double stereo = Get(kStereo) / 100.0 * .5; // the right carrier's phase offset (up to half a cycle)
        // every carrier scaled to RMS 1: the output as loud as the input
        static const float kNorm[] = {1.4142f, 1.7321f, 1.f, 1.7321f};
        const float norm = kNorm[wave];
        const double nyq = rate_ * .45;
        double hz = hz_;
        for (int i = 0; i < frames; ++i) {
            hz += (target - hz) * gk;
            double f = hz;
            if (lfoSt > 0) f *= std::pow(2.0, lfoSt * std::sin(kTwoPi * lfo_) / 12.0);
            f = std::min(f, nyq);
            const double dt = f / rate_;
            for (int c = 0; c < 2; ++c) {
                double t = phase_[0] + (c ? stereo : 0);
                t -= std::floor(t);
                double w;
                switch (wave) {
                case 0: w = std::sin(kTwoPi * t); break;
                case 1: w = t < .5 ? 4 * t - 1 : 3 - 4 * t; break;
                case 2: w = (t < .5 ? 1 : -1) + Blep(t, dt) - Blep(std::fmod(t + .5, 1.0), dt); break;
                default: w = 2 * t - 1 - Blep(t, dt); break;
                }
                // Amount 100: ring (the carrier alone); 0: the sound unchanged; between: AM (original + sidebands)
                const float m = float(w) * norm * ringK + keepK;
                const float x = lr[2 * i + c];
                // a carrier on the input's own pitch makes a DC offset: removed (8 Hz high-pass)
                float y = x * m;
                dc_[c] += (y - dc_[c]) * dcK;
                y -= dc_[c];
                lr[2 * i + c] = x * (1 - mix) + y * mix;
            }
            phase_[0] += dt;
            phase_[0] -= std::floor(phase_[0]);
            lfo_ += lfoInc;
            lfo_ -= std::floor(lfo_);
        }
        hz_ = hz;
        shownHz_.store(float(hz), std::memory_order_relaxed);
    }

private:
    static FxPreset P(const char* name, float w, float mode, float hz, float iv, float fine, float glide,
                      float lr, float ld, float amt, float st, float mix)
    {
        return {name, {{kWave, w}, {kMode, mode}, {kFreq, hz}, {kInterval, iv}, {kFine, fine}, {kGlide, glide},
                       {kLfoRate, lr}, {kLfoDepth, ld}, {kAmount, amt}, {kStereo, st}, {kMix, mix}}};
    }
    static constexpr int kHeld = 16;
    int rate_ = 48000;
    double phase_[2] = {}, lfo_ = 0, hz_ = -1;
    float dc_[2] = {};
    int held_[kHeld] = {}, nHeld_ = 0;
    int key_ = 57; // A3 until a note is heard
    std::atomic<float> shownHz_{0};
};

} // namespace

std::unique_ptr<Effect> MakeRingMod() { return std::make_unique<RingMod>(); }

} // namespace daw
