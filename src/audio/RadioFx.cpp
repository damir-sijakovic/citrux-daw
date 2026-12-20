// Radio: a weak AM / shortwave station (registered in Effects.cpp EffectTypes).
//
// The sound really goes over a simulated AM link, in complex baseband at the receiver:
//   broadcast processing (band limit, leveling) -> AM envelope 1 + m (overmodulation pinches the
//   carrier) -> mistuning (the station off the receiver's centre) -> a second, delayed path with a
//   wandering phase (selective fading: the carrier cancels, harsh swirling distortion) -> slow
//   fading -> noise, static crackles, a whistle (another carrier) and a murmuring neighbour
//   station -> the IF filter (the receiver's bandwidth) -> envelope detector -> AGC (the receiver
//   turns the gain up as the station fades, so the hiss rises when the signal drops) -> hum ->
//   the radio's amplifier and speaker.
// Mono, like AM radio: the wet sound is the same on both sides.
#include "audio/Effects.h"
#include "audio/FxUtil.h"
#include <algorithm>
#include <atomic>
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

using cf = std::complex<float>;

struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float run(float x)
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void reset() { z1 = z2 = 0; }
    void set(float nb0, float nb1, float nb2, float a0, float na1, float na2)
    {
        b0 = nb0 / a0; b1 = nb1 / a0; b2 = nb2 / a0; a1 = na1 / a0; a2 = na2 / a0;
    }
    // RBJ cookbook
    void lowpass(float f, float q, float fs)
    {
        const float w = 2 * kPi * std::clamp(f, 10.f, fs * .45f) / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void highpass(float f, float q, float fs)
    {
        const float w = 2 * kPi * std::clamp(f, 10.f, fs * .45f) / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
    }
    void bandpass(float f, float q, float fs) // 0 dB peak
    {
        const float w = 2 * kPi * std::clamp(f, 10.f, fs * .45f) / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set(al, 0, -al, 1 + al, -2 * c, 1 - al);
    }
    void peak(float f, float q, float db, float fs)
    {
        const float A = std::pow(10.f, db / 40), w = 2 * kPi * std::clamp(f, 10.f, fs * .45f) / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
        set(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
};

struct Rng {
    uint32_t s = 0x9E3779B9u;
    float uni() // 0..1
    {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return float(s >> 8) * (1.f / 16777216.f);
    }
    float gauss() // ~N(0, 1): the sum of 4 uniforms, scaled
    {
        return (uni() + uni() + uni() + uni() - 2.f) * 1.732f;
    }
};

// A smooth random wander: white noise through two one-pole low-passes at `hz`, about unit size.
struct Wander {
    float a = 0, b = 0;
    float run(Rng& r, float hz, int fs)
    {
        const float k = 1.f - std::exp(-2 * kPi * hz / float(fs));
        a += k * (r.gauss() * std::sqrt(2.f / std::max(k, 1e-6f)) - a);
        b += k * (a - b);
        return b;
    }
};

class RadioFx : public Effect {
public:
    enum { kSignal, kFading, kFadeSpeed, kMultipath, kTuning, kDrift, kBandwidth, kStatic, kWhistle, kWhistleHz,
           kMurmur, kHum, kHumHz, kSpeaker, kDrive, kAgc, kOutput, kMix, kCount };

    const char* TypeId() const override { return "radio"; }
    const char* Name() const override { return "Radio"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Signal", K::Linear, 0, 60, 26, "dB"},          // the station over the noise (in the receiver's band)
            {"Fading", K::Linear, 0, 40, 10, "dB"},          // how deep the slow fades go
            {"Fade speed", K::Log, .02f, 3, .15f, "Hz"},
            {"Multipath", K::Linear, 0, 100, 25, "%"},       // a second path: selective fading, swirl, distortion
            {"Tuning", K::Linear, -3000, 3000, 0, "Hz"},     // off the station: thin, distorted, whistling
            {"Drift", K::Linear, 0, 300, 0, "Hz"},           // the tuning wandering (an old receiver, shortwave)
            {"Bandwidth", K::Log, 1500, 12000, 4500, "Hz"},  // the receiver's IF filter: narrower = duller
            {"Static", K::Linear, 0, 100, 30, "%"},          // crackles and pops (far lightning)
            {"Whistle", K::Linear, 0, 100, 0, "%"},          // another carrier beating with this one
            {"Whistle pitch", K::Log, 100, 6000, 1200, "Hz"},
            {"Murmur", K::Linear, 0, 100, 0, "%"},           // a neighbour station's garbled voices
            {"Hum", K::Linear, 0, 100, 0, "%"},
            {"Hum freq", K::Choice, 0, 1, 0, "", {"50 Hz", "60 Hz"}},
            {"Speaker", K::Choice, 0, 3, 1, "", {"None", "Table radio", "Pocket radio", "Old valve set"}},
            {"Drive", K::Linear, 0, 100, 20, "%"},           // the radio's detector and amplifier distortion
            {"AGC", K::Choice, 0, 2, 1, "", {"Slow", "Medium", "Fast"}},
            {"Output", K::Linear, -24, 12, 0, "dB"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Local AM station", {{kSignal, 45}, {kFading, 2}, {kMultipath, 0}, {kStatic, 8}, {kBandwidth, 6000}}},
            {"Distant AM at night", {{kSignal, 23}, {kFading, 18}, {kFadeSpeed, .12f}, {kMultipath, 45}, {kStatic, 45}, {kMurmur, 25}, {kBandwidth, 4000}}},
            {"Shortwave", {{kSignal, 24}, {kFading, 18}, {kFadeSpeed, .3f}, {kMultipath, 60}, {kDrift, 60}, {kStatic, 40}, {kWhistle, 20}, {kWhistleHz, 900}, {kBandwidth, 3500}, {kSpeaker, 2}}},
            {"Barely there", {{kSignal, 5}, {kFading, 28}, {kFadeSpeed, .08f}, {kMultipath, 55}, {kStatic, 70}, {kMurmur, 35}, {kBandwidth, 3000}}},
            {"Off station", {{kSignal, 20}, {kTuning, 1400}, {kStatic, 35}, {kWhistle, 35}, {kWhistleHz, 2300}, {kMurmur, 20}}},
            {"Old valve set", {{kSignal, 32}, {kFading, 6}, {kMultipath, 15}, {kStatic, 20}, {kHum, 35}, {kSpeaker, 3}, {kDrive, 40}, {kBandwidth, 3800}}},
            {"Pocket transistor", {{kSignal, 24}, {kFading, 8}, {kStatic, 25}, {kSpeaker, 2}, {kDrive, 45}}},
        };
        return pr;
    }

    std::string Status() const override
    {
        const float db = sMeter_.load(std::memory_order_relaxed);
        // S-units: S9 is a strong station, 6 dB per S-unit below it
        const int s = std::clamp(int(std::lround(9 + (db - 40.f) / 6.f)), 0, 9);
        char b[48];
        std::snprintf(b, sizeof b, "S%d  (%+.0f dB over the noise)", s, db);
        return b;
    }

    void Prepare(int rate) override
    {
        fs_ = rate;
        ring_.assign(size_t(rate / 100 + 8), cf(0, 0)); // 10 ms: the second path's delay
        w_ = 0;
        for (Biquad* b : {&txHp_, &txLp1_, &txLp2_, &rxHp_, &rxLp_, &spHp_, &spPeak_, &spLp_, &mBp1_, &mBp2_, &dcHp_}) b->reset();
        for (auto& b : ifI_) b.reset();
        for (auto& b : ifQ_) b.reset();
        txHp_.highpass(90, .7f, float(rate));
        txLp1_.lowpass(4800, .54f, float(rate));
        txLp2_.lowpass(4800, 1.31f, float(rate));
        dcHp_.highpass(30, .7f, float(rate));
        lev_ = .1f;
        carrier_ = 1;
        theta_ = phi_ = wh_ = mph_ = humPh_ = 0;
        burst_ = 0;
        burstAmp_ = 0;
        shownBw_ = shownSpk_ = -1;
        syll_ = 0;
        meterAcc_ = 0;
        meterN_ = 0;
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        if (ring_.empty()) return;
        const float fs = float(fs_);
        const float snr = Get(kSignal), fadeDb = Get(kFading), fadeHz = Get(kFadeSpeed), multi = Get(kMultipath) / 100.f;
        const float tune = Get(kTuning), drift = Get(kDrift), bw = Get(kBandwidth);
        const float stat = Get(kStatic) / 100.f, whis = Get(kWhistle) / 100.f, whHz = Get(kWhistleHz);
        const float murm = Get(kMurmur) / 100.f, hum = Get(kHum) / 100.f, humHz = Get(kHumHz) >= .5f ? 60.f : 50.f;
        const int spk = std::clamp(int(Get(kSpeaker)), 0, 3);
        const float drive = Get(kDrive) / 100.f, out = dbToGain(Get(kOutput)), mix = Get(kMix) / 100.f;
        static const float kAgcSec[3] = {.8f, .25f, .06f};
        const float agcK = smoothCoef(kAgcSec[std::clamp(int(Get(kAgc)), 0, 2)], fs_);
        if (int(bw) != shownBw_) { // the IF filter: a 4-pole low-pass on I and Q at half the bandwidth
            shownBw_ = int(bw);
            ifI_[0].lowpass(bw / 2, .54f, fs); ifI_[1].lowpass(bw / 2, 1.31f, fs);
            ifQ_[0].lowpass(bw / 2, .54f, fs); ifQ_[1].lowpass(bw / 2, 1.31f, fs);
            rxLp_.lowpass(std::min(bw / 2 * 1.1f, 7000.f), .7f, fs);
        }
        if (spk != shownSpk_) { // the radio's speaker (and cabinet)
            shownSpk_ = spk;
            static const float hp[4] = {70, 130, 380, 90}, pk[4] = {1000, 900, 1700, 260}, pdb[4] = {0, 4, 7, 4}, pq[4] = {1, 1, 1.4f, .8f}, lp[4] = {9000, 5000, 3600, 3200};
            spHp_.highpass(hp[spk], .7f, fs);
            spPeak_.peak(pk[spk], pq[spk], pdb[spk], fs);
            spLp_.lowpass(lp[spk], .7f, fs);
            rxHp_.highpass(spk == 0 ? 60.f : 120.f, .7f, fs);
        }
        // the noise in the receiver's band: n0 relative to the carrier (1); per-component std before the IF filter
        const float n0 = std::pow(10.f, -snr / 20.f);
        const float sigma = n0 * std::sqrt(fs / (2 * bw));
        const float tw = 2 * kPi / fs;
        const int ringN = int(ring_.size());
        for (int i = 0; i < frames; ++i) {
            const float dryL = lr[2 * i], dryR = lr[2 * i + 1];
            // 1. broadcast processing: band-limited, leveled (a fast-ish compressor) to ~80 % modulation
            float x = txLp2_.run(txLp1_.run(txHp_.run(.5f * (dryL + dryR))));
            const float ax = std::fabs(x);
            lev_ += (ax > lev_ ? .002f : .00004f) * (ax - lev_);
            float m = x * std::clamp(.55f / std::max(lev_, 1e-4f), .2f, 30.f);
            m = std::clamp(m, -1.f, 1.6f); // over-modulation: the carrier pinched off (and soft peaks)
            const float env = 1.f + m;
            // 2. the station off the receiver's centre (tuning + drift)
            const float off = tune + drift * driftW_.run(rng_, .05f, fs_);
            theta_ = std::fmod(theta_ + tw * off, 2 * kPi);
            const cf s1 = std::polar(env, theta_);
            ring_[size_t(w_)] = s1;
            // 3. the second path: 0.4 .. 3 ms later, its phase wandering (selective fading)
            const float tau = (1.7f + 1.3f * std::clamp(tauW_.run(rng_, fadeHz * .5f, fs_), -1.f, 1.f)) * fs * .001f;
            float rp = float(w_) - tau;
            while (rp < 0) rp += float(ringN);
            const int r0 = int(rp), r1 = (r0 + 1) % ringN;
            const float fr = rp - float(r0);
            const cf s2 = ring_[size_t(r0)] * (1 - fr) + ring_[size_t(r1)] * fr;
            phi_ = std::fmod(phi_ + tw * 6.f * fadeHz * phiW_.run(rng_, fadeHz, fs_), 2 * kPi);
            w_ = (w_ + 1) % ringN;
            cf sig = s1 + s2 * std::polar(multi * .95f, phi_);
            // 4. slow fading (dips, in dB)
            const float fw = std::fabs(fadeW_.run(rng_, fadeHz, fs_));
            sig *= std::pow(10.f, -fadeDb * std::min(fw / 1.6f, 1.f) / 20.f);
            // 5. noise, static, whistle, murmur
            cf rf = sig + cf(rng_.gauss() * sigma, rng_.gauss() * sigma);
            if (stat > 0) {
                if (rng_.uni() < stat * stat * 25.f / fs) { // a crackle: heavy-tailed size, a few ms
                    burstAmp_ = n0 * std::min(2.f * std::exp(rng_.gauss() * 1.f), 25.f) * (.3f + stat);
                    burst_ = 1;
                    burstK_ = std::exp(-1.f / (fs * (.0005f + .004f * rng_.uni())));
                }
                if (burst_ > 1e-3f) {
                    rf += cf(rng_.gauss(), rng_.gauss()) * (burstAmp_ * burst_) * std::sqrt(fs / (2 * bw));
                    burst_ *= burstK_;
                }
            }
            if (whis > 0) {
                wh_ = std::fmod(wh_ + tw * whHz, 2 * kPi);
                rf += std::polar(whis * .25f, wh_);
            }
            if (murm > 0) rf += murmur(murm) * std::polar(1.f, mph_ = std::fmod(mph_ + tw * 650.f, 2 * kPi));
            // 6. the receiver: IF filter, envelope detector, AGC
            const float I = ifI_[1].run(ifI_[0].run(rf.real())), Q = ifQ_[1].run(ifQ_[0].run(rf.imag()));
            const float det = std::sqrt(I * I + Q * Q);
            carrier_ += agcK * (det - carrier_);
            const float c = std::max(carrier_, n0 * 2.2f + 1e-4f); // the receiver's gain has a limit
            float a = dcHp_.run((det - c) / c);
            meterAcc_ += carrier_;
            if (++meterN_ >= 4096) {
                sMeter_.store(20.f * std::log10(std::max(meterAcc_ / float(meterN_), 1e-5f) / n0), std::memory_order_relaxed);
                meterAcc_ = 0;
                meterN_ = 0;
            }
            // 7. hum, the amplifier (drive), the speaker
            if (hum > 0) {
                humPh_ = std::fmod(humPh_ + tw * humHz, 2 * kPi);
                a += hum * .12f * (std::sin(humPh_) + .5f * std::sin(2 * humPh_) + .3f * std::sin(3 * humPh_));
            }
            a = rxLp_.run(rxHp_.run(a));
            const float g = 1.f + drive * 5.f;
            a = std::tanh(a * g * .6f) / std::tanh(g * .6f);
            a = std::tanh(spLp_.run(spPeak_.run(spHp_.run(a))) * .4f) * out; // (soft: no crackle clips)
            lr[2 * i] = dryL + mix * (a - dryL);
            lr[2 * i + 1] = dryR + mix * (a - dryR);
        }
    }

private:
    // the neighbour station: voice-like babble (two wandering formants, syllable bursts), no carrier,
    // so only its sidebands come through, garbled against this station's carrier
    cf murmur(float amount)
    {
        const float fs = float(fs_);
        if (++mUpd_ >= 64) { // formants move a few times a second
            mUpd_ = 0;
            const float f1 = 550 + 250 * std::clamp(f1W_.run(rng_, 3.f, fs_ / 64), -1.5f, 1.5f);
            const float f2 = 1600 + 600 * std::clamp(f2W_.run(rng_, 2.5f, fs_ / 64), -1.5f, 1.5f);
            mBp1_.bandpass(f1, 5, fs);
            mBp2_.bandpass(f2, 6, fs);
        }
        const float n = rng_.gauss();
        const float v = mBp1_.run(n) + .6f * mBp2_.run(n);
        syll_ = std::max(0.f, sylW_.run(rng_, 4.f, fs_)); // ~4 syllables a second
        const float b = v * syll_ * amount * .9f;
        return cf(b, mQ_.run(b));
    }

    int fs_ = 48000;
    Rng rng_;
    Biquad txHp_, txLp1_, txLp2_, ifI_[2], ifQ_[2], rxHp_, rxLp_, spHp_, spPeak_, spLp_, mBp1_, mBp2_, dcHp_;
    struct OnePoleAllpass { // a rough 90-degree partner for the murmur (its other quadrature)
        float z = 0;
        float run(float x) { const float y = -.6f * x + z; z = x + .6f * y; return y; }
    } mQ_;
    Wander driftW_, tauW_, phiW_, fadeW_, f1W_, f2W_, sylW_;
    std::vector<cf> ring_;
    int w_ = 0;
    float lev_ = .1f, carrier_ = 1, theta_ = 0, phi_ = 0, wh_ = 0, mph_ = 0, humPh_ = 0;
    float burst_ = 0, burstAmp_ = 0, burstK_ = 0, syll_ = 0;
    int shownBw_ = -1, shownSpk_ = -1, mUpd_ = 0;
    float meterAcc_ = 0;
    int meterN_ = 0;
    std::atomic<float> sMeter_{0};
};

} // namespace

std::unique_ptr<Effect> MakeRadioFx() { return std::make_unique<RadioFx>(); }

} // namespace daw
