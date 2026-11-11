#pragma once
// HexWave synth: a polyphonic subtractive synth on stb_hexwave's bandlimited oscillators.
//
// Per voice: oscillator A (shape: reflect / peak time / half height / zero wait, or a preset
// wave) + oscillator B (same shape, octave + detune, level), a resonant low-pass filter with its
// own decay envelope, an ADSR amp envelope. Velocity scales the level; pitch bend +-2 semitones.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

struct HexWave; // stb_hexwave

namespace daw {

void HexWaveInit(); // once, before any oscillator is created (Engine constructor)

// Settings of one HexWave channel. Written by the UI, read by the audio thread.
struct HexParams {
    enum {
        kWave, kReflect, kPeak, kHalf, kZero, kLevelB, kOctaveB, kDetuneB, kCutoff, kResonance, kEnvAmount, kFilterDecay,
        kAttack, kDecay, kSustain, kRelease, kVolume, kCount
    };
    enum Wave { Saw, Square, Triangle, AltSaw, Stairs, Custom };

    HexParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v);  // clamped; picking a Wave sets the four shape values, editing a shape value makes it Custom
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

// The voices of one channel. Audio thread only.
class HexSynth {
public:
    static constexpr int kVoices = 16;
    HexSynth();
    ~HexSynth();
    HexSynth(const HexSynth&) = delete;
    HexSynth& operator=(const HexSynth&) = delete;

    void SetParams(const HexParams* p) { params_ = p; }
    void NoteOn(int key, float velocity, int from = -1, float glideSec = 0); // from >= 0: glide (see NoteEv)
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    void Render(float* out, int frames, int rate); // adds into interleaved stereo

private:
    struct Voice {
        HexWave* a = nullptr;
        HexWave* b = nullptr;
        int key = 0;
        bool held = false;
        int stage = 0; // 0 off, 1 attack, 2 decay, 3 sustain, 4 release
        float env = 0, fenv = 0, vel = 1, ic1 = 0, ic2 = 0;
        float pitch = 60, target = 60, glide = 0; // MIDI key (fractional); glide speed in semitones / s
        uint32_t age = 0;
    };
    void shape(float& reflect, float& peak, float& half, float& zero) const;

    const HexParams* params_ = nullptr;
    Voice voices_[kVoices];
    float shownShape_[4] = {-1, -1, -1, -1};
    float bend_ = 0;
    uint32_t counter_ = 0;
};

// One cycle of the waveform (for the Instrument window's picture), n samples.
void HexWavePreview(const HexParams& p, float* out, int n);

} // namespace daw
