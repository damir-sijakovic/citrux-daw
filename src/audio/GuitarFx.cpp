// guitar pedals: Preamp Warmth, Green / Yellow Overdrive, Orange Distortion, Guitar Phaser, Guitar Reverb, Wah Wah, Guitar Chorus (split out of Effects.cpp; registered there in EffectTypes).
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


} // namespace

std::unique_ptr<Effect> MakePreampWarmth() { return std::make_unique<PreampWarmth>(); }
std::unique_ptr<Effect> MakeGreenOverdrive() { return std::make_unique<GreenOverdrive>(); }
std::unique_ptr<Effect> MakeGuitarPhaser() { return std::make_unique<GuitarPhaser>(); }
std::unique_ptr<Effect> MakeGuitarReverb() { return std::make_unique<GuitarReverb>(); }
std::unique_ptr<Effect> MakeYellowOverdrive() { return std::make_unique<YellowOverdrive>(); }
std::unique_ptr<Effect> MakeOrangeDistortion() { return std::make_unique<OrangeDistortion>(); }
std::unique_ptr<Effect> MakeWahWah() { return std::make_unique<WahWah>(); }
std::unique_ptr<Effect> MakeGuitarChorus() { return std::make_unique<GuitarChorus>(); }

} // namespace daw
