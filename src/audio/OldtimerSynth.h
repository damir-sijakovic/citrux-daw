#pragma once
// Oldtimer: a monophonic three-oscillator synth wired like the classic 1970s portable mono synth
// (our own implementation; no samples, no code of anyone else).
//   Controllers: Tune, Glide (+ the Glide switch), Modulation mix (oscillator 3 <-> noise), Mod wheel
//     (how much of it reaches the switches below), Oscillator modulation (osc 1 + 2 pitch), Filter
//     modulation, Osc 3 control (off: osc 3 ignores the keys, a free LFO / drone), Keyboard control
//     1 / 2 (the filter follows the keys by 1/3 and 2/3, both: fully), the Decay switch (release =
//     the decay time), note priority (low as the original, last, high), bend range.
//   Oscillator bank: Range LO / 32' / 16' / 8' / 4' / 2' each, Frequency of osc 2 / 3 (+-7 st),
//     waveforms triangle, tri-saw, saw (osc 3: reverse saw), square, wide and narrow pulse.
//   Mixer: three oscillator volumes with on switches, External input (here: the output fed back,
//     the famous overdrive loop), Noise (white / pink). The mixer overdrives the filter when pushed.
//   Modifiers: a 4-pole transistor ladder low-pass (zero-delay, exact cutoff, tanh in its input and
//     stages, 2x oversampled; Emphasis up to self-oscillation, the bass thins as it rises), Amount of
//     contour, filter and loudness contours (attack, decay, sustain; single-triggered: a key held
//     keeps them going). Waveforms are bandlimited (PolyBLEP / BLAMP), the saw slightly curved.
//   Output: Volume, A-440 (a reference tone). Drift: the oscillators wander a little.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw {

struct OldParams {
    enum {
        // controllers
        kTune, kGlide, kGlideOn, kModMix, kModWheel, kOscMod, kFiltMod, kOsc3Ctrl, kKbd1, kKbd2, kDecaySw, kPriority, kBendRange,
        // oscillator bank
        kRange1, kWave1, kRange2, kFreq2, kWave2, kRange3, kFreq3, kWave3,
        // mixer
        kOn1, kVol1, kOn2, kVol2, kOn3, kVol3, kFbOn, kFeedback, kNoiseOn, kNoise, kNoiseColor,
        // modifiers
        kCutoff, kEmphasis, kContour, kFAttack, kFDecay, kFSustain, kAAttack, kADecay, kASustain,
        // output
        kVolume, kA440, kDrift, kCount
    };
    // the Instrument window's sections
    static constexpr int kFirstOsc = kRange1, kFirstMixer = kOn1, kFirstMod = kCutoff, kFirstOut = kVolume;
    enum { kLow, kLast, kHigh };

    OldParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

// One Oldtimer channel. Audio thread only.
class OldSynth {
public:
    void SetParams(const OldParams* p) { params_ = p; }
    void NoteOn(int key, float velocity, int from = -1, float glideSec = 0);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float amount) { bend_ = amount; } // -1..1 (times the bend range)
    int Active() const;
    void Render(float* out, int frames, int rate); // adds into interleaved stereo

private:
    int pickKey() const; // the key that sounds, by priority
    float noise();       // white -1..1

    const OldParams* params_ = nullptr;
    int held_[16] = {};
    int nHeld_ = 0;
    int key_ = -1;
    float pitch_ = 60, target_ = 60;
    bool gate_ = false;
    int fStage_ = 0, aStage_ = 0; // 0 idle, 1 attack, 2 decay / sustain, 3 release
    float fEnv_ = 0, aEnv_ = 0;
    double phase_[3] = {0, .31, .67};
    float drift_[3] = {0, 0, 0}, driftT_[3] = {0, 0, 0};
    float lad_[4] = {0, 0, 0, 0}; // filter stages (zero-delay ladder states)
    float prevX_ = 0, hp_ = 0;    // the filter input one sample ago (2x upsampling); the mixer's slow high pass
    float last_ = 0;              // the last output (feedback loop)
    float pink_[7] = {};
    double refPhase_ = 0;
    float bend_ = 0;
    uint32_t seed_ = 0x1234567u;
    int driftCount_ = 0;
};

} // namespace daw
