// Chorus, Flanger, Vibrato (modulated delays) (split out of Effects.cpp; registered there in EffectTypes).
#include "audio/Effects.h"
#include "audio/FxUtil.h"
#include "NoteNames.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace daw {

using namespace fx;

namespace {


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


} // namespace

std::unique_ptr<Effect> MakeChorus() { return std::make_unique<Chorus>(); }
std::unique_ptr<Effect> MakeFlanger() { return std::make_unique<Flanger>(); }
std::unique_ptr<Effect> MakeVibrato() { return std::make_unique<Vibrato>(); }

} // namespace daw
