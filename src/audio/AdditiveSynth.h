#pragma once
// Additive: a sound built from 16 sine partials (harmonics) per note, each with its own level (the
// Instrument window's bars). Stretch moves the partials off the harmonic series (bells, metal);
// Brightness tilts the levels up / down the series; Odd / even fades the even or the odd ones
// (hollow, square-like / ...); Damping makes the higher partials die away sooner (plucks, mallets).
// Then an ADSR, Velocity and Volume. 8 voices; a partial above the Nyquist limit is left out.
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
        kAttack, kDecay, kSustain, kRelease, kVelocity, kVolume, kCount
    };
    static constexpr int kFirstRow = kStretch; // the window: the partials are the bars, the rest rows

    AdditiveParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();
    // the partials' levels from a shape: sine, saw, square, triangle, organ, bell, clear (all off)
    void SetShape(const char* name);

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
    };
    const AdditiveParams* params_ = nullptr;
    Voice voices_[kVoices];
    uint32_t counter_ = 0;
    float bend_ = 0;
};

} // namespace daw
