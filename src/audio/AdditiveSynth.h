#pragma once
// Additive: a sound built from 16 sine partials (harmonics) per note, each with its own level (the
// Instrument window's bars). Stretch moves the partials off the harmonic series (bells, metal);
// Brightness tilts the levels up / down the series; Odd / even fades the even or the odd ones
// (hollow, square-like / ...); Damping makes the higher partials die away sooner (plucks, mallets).
// Two sets of bars, A and B: Morph blends their levels partial by partial (0 % A, 100 % B), and the
// Morph envelope moves it during each note (Env amount, over Morph time). Then an ADSR, Velocity and Volume. 8 voices; a partial above the Nyquist limit is left out.
// Built to grow: new parameters go at the end of the list (old songs keep theirs).
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw {

struct AdditiveParams {
    static constexpr int kPartials = 16;
    enum {
        kH1, kH16 = kH1 + kPartials - 1, // the partials' levels (0..100 %)
        kStretch, kBright, kOddEven, kDamping,
        kAttack, kDecay, kSustain, kRelease, kVelocity, kVolume,
        kMorph, kMorphEnv, kMorphTime,       // A -> B
        kB1, kB16 = kB1 + kPartials - 1,     // set B's levels
        kCount
    };
    static constexpr int kFirstRow = kStretch; // the window: the partials are the bars, the rest rows (up to kB1)

    AdditiveParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();
    // the partials' levels from a shape: sine, saw, square, triangle, organ, bell, clear (all off); set A or B
    void SetShape(const char* name, bool b = false);

private:
    std::atomic<float> p_[kCount];
};

// One Additive channel. Audio thread only.
class AdditiveSynth {
public:
    static constexpr int kVoices = 8;
    void SetParams(const AdditiveParams* p) { params_ = p; }
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    void Render(float* out, int frames, int rate); // adds into interleaved stereo

private:
    struct Voice {
        int key = 0, stage = 0; // 0 off, 1 attack, 2 decay / sustain, 3 release
        bool held = false;
        float env = 0, vel = 1;
        uint32_t age = 0;
        double phase[AdditiveParams::kPartials] = {}; // 0..1
        float damp[AdditiveParams::kPartials] = {};   // Damping: each partial's own fade (1 at the start)
        float morphT = 0;                             // the Morph envelope: 0 at the note's start .. 1 after Morph time
    };
    const AdditiveParams* params_ = nullptr;
    Voice voices_[kVoices];
    uint32_t counter_ = 0;
    float bend_ = 0;
};

} // namespace daw
