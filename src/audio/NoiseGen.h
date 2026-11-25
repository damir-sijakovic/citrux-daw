#pragma once
// Noise Generator: noise as an instrument, 8 voices (each note its own noise), an ADSR, velocity.
//   Types: White (flat), Pink (-3 dB / octave), Brown (-6 dB / octave), Blue (+3), Violet (+6),
//   Grey (equal loudness to the ear), Velvet (sparse random impulses: Density), Crackle (vinyl:
//   clicks and hiss), Digital (sample-and-hold steps at the note's pitch: playable), Pitched (a
//   resonant band at the note's pitch: playable, Resonance), Wind (a drifting band, gusts: Speed),
//   Ocean (slow swelling waves: Speed), Rain (droplets on a soft hiss: Density).
//   Then a resonant low pass (Cutoff, Resonance, Key track) and a high pass; Stereo width (one noise
//   in the middle .. two independent ones), Volume.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw {

struct NoiseGenParams {
    enum {
        kType, kDensity, kSpeed, kResonance, kWidth,
        kCutoff, kFilterReso, kKeyTrack, kHighPass,
        kAttack, kDecay, kSustain, kRelease, kVelocity, kVolume, kCount
    };
    enum { kWhite, kPink, kBrown, kBlue, kViolet, kGrey, kVelvet, kCrackle, kDigital, kPitched, kWind, kOcean, kRain, kTypes };
    static constexpr int kFirstFilter = kCutoff, kFirstEnv = kAttack; // the Instrument window's sections

    NoiseGenParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

// One Noise Generator channel. Audio thread only.
class NoiseGenSynth {
public:
    static constexpr int kVoices = 8;
    void SetParams(const NoiseGenParams* p) { params_ = p; }
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    void Render(float* out, int frames, int rate); // adds into interleaved stereo

private:
    struct Biquad { // transposed direct form II
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        float run(float x) { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    };
    struct Gen { // one noise source (a voice has two: left and right)
        float pink[7] = {}, brown = 0, prevPink = 0, prevWhite = 0;
        Biquad grey[3], band[2];
        float hold = 0, holdPhase = 0;   // Digital
        float click = 0, clickHp = 0;    // Crackle / Rain
        float drift = 0, driftT = 0;     // Wind: the band's wandering centre
    };
    struct Voice {
        int key = 0, stage = 0; // 0 off, 1 attack, 2 decay / sustain, 3 release
        bool held = false;
        float env = 0, vel = 1;
        uint32_t age = 0;
        Gen g[2];
        float svf[2][2] = {};    // the low pass (per side)
        float hp[2] = {};        // the high pass (one pole)
        float swell = 0;         // Ocean / Wind gusts phase
    };
    float white();                                   // -1..1
    float sample(Gen& g, int type, float hz, float sr, float density, float reso, float speedPhase, float& aux);

    const NoiseGenParams* params_ = nullptr;
    Voice voices_[kVoices];
    uint32_t seed_ = 0x9e3779b9u, counter_ = 0;
    float bend_ = 0;
    int greyRate_ = 0;
};

} // namespace daw
