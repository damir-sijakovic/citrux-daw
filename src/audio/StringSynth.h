#pragma once
// String: a plucked-string synth (our own design), a waveguide string model:
//   - the string is a delay line, one round trip per period, read with cubic (Lagrange)
//     interpolation so every note is in tune; a loss filter (Color) and a loop gain (Decay) per
//     round trip; Stiffness adds dispersion (four allpasses: the overtones go sharp, as on stiff
//     steel or piano wire), compensated so the fundamental stays in tune
//   - the pluck: a noise burst one period long, low-passed by Color and velocity, through a comb
//     for the pluck Position (near the bridge: bright and nasal; in the middle: round and hollow)
//   - Tension: a hard pluck starts sharp and settles (as real strings do)
//   - Norm: every note rings for Decay (off: low notes ring longer, high notes shorter)
//   - Gate: releasing the key damps the string (Release); off: every note rings out
//   - Widen: left and right are two strings, a little apart in tuning and pluck
//   - Body: the resonances of a body (guitar, harp, koto, mandolin) on the strings' sound
//     (equivalent to commuting the body into the pluck); Body amount
// 16 voices; velocity: loudness and brightness (Velocity); pitch bend.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw {

struct StringParams {
    enum {
        kDecay, kColor, kPosition, kStiffness, kTension,
        kNorm, kGate, kRelease, kVelocity,
        kWiden, kBody, kBodyAmount, kVolume,
        kCount
    };
    static constexpr int kFirstPlay = kNorm, kFirstSound = kWiden; // UI sections

    StringParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

class StringSynth {
public:
    static constexpr int kVoices = 16, kMaxDelay = 4096; // the lowest note: ~12 Hz at 48 kHz
    void SetParams(const StringParams* p) { params_ = p; }
    void Prepare(int rate); // UI thread: the delay lines (before the audio thread uses it)
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    void Render(float* out, int frames, int rate); // adds into interleaved stereo

private:
    struct Str {
        float* buf = nullptr;      // kMaxDelay
        int w = 0;
        float lp = 0;              // loss filter
        float ap[4][2] = {};       // dispersion allpasses (x1, y1)
        float dcX = 0, dcY = 0;    // DC blocker in the loop (the loop gain may exceed 1 at DC)
        uint32_t seed = 1;
    };
    struct Voice {
        int key = -1;
        bool on = false, held = false, released = false;
        uint32_t age = 0;
        float vel = 1, t = 0, peak = 0, quiet = 0;
        float detune[2] = {0, 0};  // cents, left / right string
        float relPass = 1;         // the release damping per round trip (Gate)
        int exc = 0, excLen = 0;   // the pluck: samples of excitation still to feed
        float excLp[2] = {0, 0};
        std::vector<float> excHist[2]; // for the pluck-position comb
        Str s[2];
    };
    void pluck(Voice& v, float velocity);
    float runString(Voice& v, int c, float neff, float a, float g, float apc, float excIn);

    const StringParams* params_ = nullptr;
    int rate_ = 48000;
    std::vector<float> mem_;  // all delay lines
    Voice voices_[kVoices];
    uint32_t counter_ = 0;
    float bend_ = 0;
    // body resonances (on the summed strings), left / right
    float bodyZ_[2][4][2] = {};
    int bodyType_ = -1;
    float bodyB_[4][3] = {}, bodyA_[4][2] = {}, bodyGain_[4] = {};
};

} // namespace daw
