// Binaural Room (split out of Effects.cpp; registered there in EffectTypes).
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

/* ------------------------------------------------------------ binaural room */

// Two virtual loudspeakers in a room, heard over headphones. Every path from a speaker to an
// ear (direct sound and six first reflections from walls, floor and ceiling, as image sources
// of a rectangular room) gets the interaural delay and head shadow of the Brown-Duda spherical
// head model for its direction; a feedback delay network adds the late reverb. Wall
// reflectivity follows the room size and reverb time (Sabine). Ear cues: an outer-ear notch
// whose frequency rises with the direction's elevation and falls with the ear size, and less
// highs from behind. Cue strength scales the level cues (head shadow, ear), the time
// differences have their own switch.
class BinauralRoom : public Effect {
public:
    enum { kAngle, kDistance, kSize, kReverb, kRoom, kHead, kSpeaker, kMode, kMix, kCue, kEar, kEarOn, kItd, kCount };
    enum { ModeBoth, ModeLeft, ModeRight, ModeMono, ModeNextDoor, ModeSwap, ModeSide };

    const char* TypeId() const override { return "binaural"; }
    const char* Name() const override { return "Binaural Room"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Speaker angle", K::Linear, 10, 90, 30, "deg"},
            {"Distance", K::Linear, .5f, 5, 1.5f, "m"},
            {"Room size", K::Linear, 0, 100, 40, "%"},
            {"Reverb time", K::Log, .1f, 3, .5f, "s"},
            {"Room level", K::Linear, 0, 100, 50, "%"},
            {"Head size", K::Linear, 13, 20, 17.5f, "cm"},
            {"Speaker", K::Choice, 0, 9, 0, "",
             {"Flat", "Monitor", "Small", "Laptop", "TV", "Near-field small", "Near-field large", "Mid-range cube", "Bookshelf", "HiFi"}},
            {"Mode", K::Choice, 0, 6, 0, "", {"Both", "Left only", "Right only", "Mono", "Next door", "Swap L/R", "L-R (side)"}},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Cue strength", K::Linear, 0, 100, 100, "%"},
            {"Ear size", K::Linear, 5, 8, 6.5f, "cm"},
            {"Ear cues", K::Toggle, 0, 1, 1},
            {"Time cues", K::Toggle, 0, 1, 1},
        };
        return ps;
    }

    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Default", {}},
            {"Anechoic (head only)", {{kRoom, 0}}},
            {"Crosstalk only", {{kRoom, 0}, {kCue, 0}, {kItd, 0}}},
            {"Crosstalk + time differences", {{kRoom, 0}, {kCue, 0}}},
            {"Small room, near", {{kSize, 12}, {kReverb, .25f}, {kDistance, 1}, {kRoom, 45}}},
            {"Small room, far", {{kSize, 12}, {kReverb, .25f}, {kDistance, 2.2f}, {kRoom, 60}}},
            {"Studio, near field", {{kSize, 35}, {kReverb, .35f}, {kDistance, 1.1f}, {kRoom, 40}, {kSpeaker, 5}}},
            {"Studio, far field", {{kSize, 45}, {kReverb, .4f}, {kDistance, 3}, {kRoom, 55}, {kSpeaker, 6}}},
            {"Large room, near", {{kSize, 75}, {kReverb, .7f}, {kDistance, 1.5f}, {kRoom, 50}}},
            {"Large room, far", {{kSize, 80}, {kReverb, .8f}, {kDistance, 4.5f}, {kRoom, 75}}},
            {"Next door", {{kMode, ModeNextDoor}, {kRoom, 80}, {kSize, 40}, {kReverb, .5f}}},
            {"Mono check", {{kMode, ModeMono}}},
            {"Side check (L-R)", {{kMode, ModeSide}}},
            {"Mid-range cube", {{kSpeaker, 7}, {kMode, ModeMono}, {kDistance, 1}, {kSize, 25}, {kReverb, .3f}}},
            {"Laptop", {{kSpeaker, 3}, {kAngle, 12}, {kDistance, .6f}, {kSize, 25}, {kReverb, .35f}, {kRoom, 35}}},
            {"Flatscreen TV", {{kSpeaker, 4}, {kAngle, 15}, {kDistance, 2.5f}, {kSize, 50}, {kReverb, .5f}, {kRoom, 60}}},
            {"HiFi living room", {{kSpeaker, 9}, {kAngle, 30}, {kDistance, 2.6f}, {kSize, 55}, {kReverb, .55f}, {kRoom, 60}}},
        };
        return pr;
    }

    void Upgrade(int savedCount) override
    {
        if (savedCount <= kMix + 1) Set(kEarOn, 0); // saved before the ear cues: as it sounded then
    }

    void Prepare(int rate) override
    {
        rate_ = rate;
        for (auto& l : spk_) l.init(size_t(rate * .2) + 8); // longest reflection path ~ 70 ms
        pre_.init(size_t(rate * .1) + 8);
        static const int base[4] = {1031, 1327, 1523, 1871};
        for (int i = 0; i < 4; ++i) {
            fdn_[i].assign(size_t(base[i] * 1.6 * rate / 48000) + 8, 0.f);
            fdnW_[i] = 0;
            fdnLp_[i] = 0;
        }
        for (auto& sv : voice_) sv = Squash::Svf{};
        for (Biquad& b : peak_) b.reset();
        for (auto& sv : wall_) sv = Squash::Svf{};
        for (Tap& t : taps_) { t.y1 = t.x1 = 0; t.notch.reset(); t.shelf.reset(); }
        sig_ = -1;
    }

    void Process(float* lr, int frames, const FxContext&) override
    {
        update();
        const int mode = int(Get(kMode)), speaker = int(Get(kSpeaker));
        const float mix = Get(kMix) / 100.f, late = Get(kRoom) / 100.f * (mode == ModeNextDoor ? .9f : .35f);
        const bool ears = Get(kEarOn) >= .5f, voicePeak = kSpeakers[speaker].peakDb != 0;
        for (int i = 0; i < frames; ++i) {
            const float inL = lr[2 * i], inR = lr[2 * i + 1];
            float sp[2] = {inL, inR};
            if (mode == ModeLeft) sp[1] = 0;
            else if (mode == ModeRight) sp[0] = 0;
            else if (mode == ModeMono) sp[0] = sp[1] = (inL + inR) * .5f;
            else if (mode == ModeSwap) { sp[0] = inR; sp[1] = inL; }
            else if (mode == ModeSide) sp[0] = sp[1] = (inL - inR) * .5f;
            for (int s = 0; s < 2; ++s) { // loudspeaker voicing: high-pass and low-pass (2nd order each), a peak / dip
                float lo, hi;
                if (speaker > 0) { voice_[s * 2].run(sp[s], lo, hi); sp[s] = hi; voice_[s * 2 + 1].run(sp[s], lo, hi); sp[s] = lo; }
                if (voicePeak) sp[s] = peak_[s].run(sp[s]);
                if (mode == ModeNextDoor) { wall_[s * 2].run(sp[s], lo, hi); wall_[s * 2 + 1].run(lo, sp[s], hi); } // through a wall
                spk_[s].push(sp[s]);
            }
            // direct sound + early reflections, each through the head model
            float ear[2] = {0, 0};
            for (int k = 0; k < nTaps_; ++k) {
                Tap& t = taps_[size_t(k)];
                const float x = spk_[t.speaker].read(t.delay) * t.gain;
                float y = t.b0 * x + t.b1 * t.x1 - t.a1 * t.y1; // head shadow (1st order)
                t.x1 = x;
                t.y1 = y;
                if (ears) y = t.shelf.run(t.notch.run(y)); // outer ear
                ear[t.ear] += y;
            }
            // late reverb: predelay -> 4-line FDN (Hadamard), left / right from different taps
            pre_.push((sp[0] + sp[1]) * .5f);
            const float in = pre_.read(predelay_);
            float o[4];
            for (int l = 0; l < 4; ++l) o[l] = fdn_[l][fdnW_[l]];
            const float h[4] = {(o[0] + o[1] + o[2] + o[3]) * .5f, (o[0] - o[1] + o[2] - o[3]) * .5f, (o[0] + o[1] - o[2] - o[3]) * .5f,
                                (o[0] - o[1] - o[2] + o[3]) * .5f};
            for (int l = 0; l < 4; ++l) {
                fdnLp_[l] += (h[l] - fdnLp_[l]) * damp_;
                fdn_[l][fdnW_[l]] = in * .35f + fdnLp_[l] * fdnG_[l];
                if (++fdnW_[l] >= fdnLen_[l]) fdnW_[l] = 0;
            }
            ear[0] += (o[0] + o[2]) * late;
            ear[1] += (o[1] + o[3]) * late;
            lr[2 * i] = inL * (1 - mix) + ear[0] * mix;
            lr[2 * i + 1] = inR * (1 - mix) + ear[1] * mix;
        }
    }

    std::string Status() const override
    {
        char b[80];
        std::snprintf(b, sizeof b, "room %.1f x %.1f x %.1f m  RT %.2f s", dimW_, dimL_, dimH_, Get(kReverb));
        return b;
    }

private:
    struct Biquad { // transposed direct form II; RBJ cookbook peaking / high shelf
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        float run(float x)
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void reset() { z1 = z2 = 0; }
        void peaking(float f, float q, float db, float rate)
        {
            const float A = std::pow(10.f, db / 40), w = 2 * kPi * f / rate, al = std::sin(w) / (2 * q), c = std::cos(w);
            const float a0 = 1 + al / A;
            b0 = (1 + al * A) / a0; b1 = -2 * c / a0; b2 = (1 - al * A) / a0; a1 = -2 * c / a0; a2 = (1 - al / A) / a0;
        }
        void highShelf(float f, float db, float rate) // slope 1
        {
            const float A = std::pow(10.f, db / 40), w = 2 * kPi * f / rate, c = std::cos(w), al = std::sin(w) / 2 * std::sqrt(2.f);
            const float sA = 2 * std::sqrt(A) * al, a0 = (A + 1) - (A - 1) * c + sA;
            b0 = A * ((A + 1) + (A - 1) * c + sA) / a0; b1 = -2 * A * ((A - 1) + (A + 1) * c) / a0; b2 = A * ((A + 1) + (A - 1) * c - sA) / a0;
            a1 = 2 * ((A - 1) - (A + 1) * c) / a0; a2 = ((A + 1) - (A - 1) * c - sA) / a0;
        }
    };
    struct Tap {
        int speaker = 0, ear = 0;
        double delay = 1;                // samples
        float gain = 0, b0 = 1, b1 = 0, a1 = 0, x1 = 0, y1 = 0;
        Biquad notch, shelf;             // outer ear
    };
    struct Speaker {
        float hp, lp;            // corners (Hz)
        float peakHz, peakDb, q; // a resonance / dip of the cabinet
    };
    static constexpr Speaker kSpeakers[10] = {
        {20, 20000, 1000, 0, 1},      // Flat
        {45, 20000, 1000, 0, 1},      // Monitor
        {120, 14000, 1000, 0, 1},     // Small
        {350, 9000, 1000, 0, 1},      // Laptop
        {180, 12000, 1000, 0, 1},     // TV
        {60, 20000, 1500, 2, .8f},    // Near-field small: forward mids
        {35, 20000, 2500, 1, 1},      // Near-field large
        {180, 7500, 1000, 4, .7f},    // Mid-range cube: boxy, no extremes
        {70, 16000, 110, 3, 1.2f},    // Bookshelf: port bump
        {30, 20000, 1500, -2.5f, .6f}, // HiFi: a gentle mid scoop
    };
    static constexpr float kC = 343; // speed of sound, m/s

    // Recompute the geometry when a parameter changes (cheap: 28 taps).
    void update()
    {
        float sig = 0;
        for (int i = 0; i < kCount; ++i) sig = sig * 1.37f + Get(i);
        if (sig == sig_) return;
        sig_ = sig;
        const float size = Get(kSize) / 100.f, rt = Get(kReverb), dist = Get(kDistance);
        const float angle = Get(kAngle) * kPi / 180, head = Get(kHead) / 200.f; // radius in m
        const int mode = int(Get(kMode)), speaker = int(Get(kSpeaker));
        const float cue = Get(kCue) / 100.f, earScale = 6.5f / Get(kEar);
        const bool itdOn = Get(kItd) >= .5f;
        dimW_ = 3 + 7 * size; dimL_ = 4 + 10 * size; dimH_ = 2.5f + 2 * size;
        dimW_ = std::max(dimW_, 2 * dist * std::sin(angle) + 1);
        dimL_ = std::max(dimL_, dist * std::cos(angle) + 2.5f);
        // Sabine: absorption from volume, surface and RT60 -> wall pressure reflectivity
        const float V = dimW_ * dimL_ * dimH_, S = 2 * (dimW_ * dimL_ + dimW_ * dimH_ + dimL_ * dimH_);
        const float alpha = std::clamp(.161f * V / (S * rt), .05f, .95f), refl = std::sqrt(1 - alpha);
        // listener a bit behind the room centre, ears and speakers 1.2 m high
        const float lx = 0, ly = -dimL_ * .15f, z = 1.2f;
        nTaps_ = 0;
        const float early = Get(kRoom) / 100.f * (mode == ModeNextDoor ? 0.f : 1.f);
        for (int s = 0; s < 2; ++s) {
            const float sx = lx + (s ? 1 : -1) * dist * std::sin(angle), sy = ly + dist * std::cos(angle);
            struct Img { float x, y, dz, g; } imgs[7] = {
                {sx, sy, 0, 1},                                  // direct
                {dimW_ - sx, sy, 0, refl}, {-dimW_ - sx, sy, 0, refl}, // side walls
                {sx, dimL_ - sy, 0, refl}, {sx, -dimL_ - sy, 0, refl}, // front / back
                {sx, sy, 2 * z, refl}, {sx, sy, 2 * (dimH_ - z), refl}, // floor / ceiling
            };
            for (int k = 0; k < 7; ++k) {
                const Img& im = imgs[k];
                if (k > 0 && early <= 0) continue;
                const float dx = im.x - lx, dy = im.y - ly, r = std::sqrt(dx * dx + dy * dy + im.dz * im.dz);
                const float az = std::atan2(dx, dy); // 0 = front, + = right
                // elevation: the floor reflection comes from below, the ceiling's from above
                const float el = k == 5 ? -std::atan2(im.dz, std::sqrt(dx * dx + dy * dy)) : k == 6 ? std::atan2(im.dz, std::sqrt(dx * dx + dy * dy)) : 0.f;
                const float g = im.g * dist / std::max(r, .3f) * (k ? early : 1.f);
                for (int e = 0; e < 2; ++e) {
                    // incidence angle on this ear (left ear at -90 deg, right at +90 deg)
                    float th = std::fabs(az - (e ? kPi / 2 : -kPi / 2));
                    if (th > kPi) th = 2 * kPi - th;
                    // Brown-Duda: interaural delay and head shadow for this incidence
                    const float itd = !itdOn ? 0.f : th < kPi / 2 ? head / kC * (1 - std::cos(th)) : head / kC * (1 + th - kPi / 2);
                    const float a = 1 + cue * (.05f + (1 - .05f) * std::cos(th / (150 * kPi / 180) * kPi)); // cue 0: no shadow
                    const float w0 = kC / head, K = 2.f * rate_;
                    const float A0 = K / (2 * w0) + 1, A1 = 1 - K / (2 * w0);
                    Tap& t = taps_[size_t(nTaps_++)];
                    t.speaker = s;
                    t.ear = e;
                    t.delay = 1.0 + double(r / kC + itd) * rate_;
                    t.gain = g;
                    t.b0 = (a * K / (2 * w0) + 1) / A0;
                    t.b1 = (1 - a * K / (2 * w0)) / A0;
                    t.a1 = A1 / A0;
                    // outer ear: notch ~6 kHz from below, ~8 kHz level, ~10.5 kHz from above (bigger ears: lower),
                    // deepest in front; from behind the highs are shadowed
                    const float front = std::cos(az);
                    const float notchHz = std::min(8000.f * std::exp2(el * 180 / kPi / 40 * .4f) * earScale, rate_ * .45f);
                    t.notch.peaking(notchHz, 2.5f, -10 * (.5f + .5f * front) * cue, float(rate_));
                    t.shelf.highShelf(std::min(4000 * earScale, rate_ * .4f), -7 * std::max(0.f, -front) * cue, float(rate_));
                }
            }
        }
        // loudspeaker voicing: high-pass, low-pass corners and the cabinet's peak / dip
        const Speaker& v = kSpeakers[std::clamp(speaker, 0, 9)];
        for (int s = 0; s < 2; ++s) {
            voice_[s * 2].set(v.hp, rate_);
            voice_[s * 2 + 1].set(v.lp, rate_);
            peak_[s].peaking(v.peakHz, v.q, v.peakDb, float(rate_));
        }
        for (auto& w : wall_) w.set(250, rate_); // next door: the wall lets the lows through
        // late reverb: delays scale with the room, feedback from RT60, damping from absorption
        static const int base[4] = {1031, 1327, 1523, 1871};
        for (int l = 0; l < 4; ++l) {
            fdnLen_[l] = std::min(fdn_[l].size() - 1, size_t(base[l] * (.6 + size) * rate_ / 48000));
            if (fdnW_[l] >= fdnLen_[l]) fdnW_[l] = 0;
            fdnG_[l] = std::pow(10.f, -3.f * float(fdnLen_[l]) / (rt * rate_));
        }
        damp_ = .25f + .7f * (1 - alpha);
        predelay_ = std::clamp((dimL_ * .5f + dimW_ * .3f) / kC * rate_, 2.f, float(rate_) * .09f);
    }

    int rate_ = 48000;
    ModLine spk_[2], pre_;
    Squash::Svf voice_[4], wall_[4];
    Biquad peak_[2];
    std::array<Tap, 28> taps_{};
    int nTaps_ = 0;
    std::vector<float> fdn_[4];
    size_t fdnW_[4] = {}, fdnLen_[4] = {1, 1, 1, 1};
    float fdnG_[4] = {}, fdnLp_[4] = {}, damp_ = .5f, predelay_ = 100;
    float sig_ = -1, dimW_ = 0, dimL_ = 0, dimH_ = 0;
};


} // namespace

std::unique_ptr<Effect> MakeBinauralRoom() { return std::make_unique<BinauralRoom>(); }

} // namespace daw
