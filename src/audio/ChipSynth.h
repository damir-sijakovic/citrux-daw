#pragma once
// Chip: the sound of 4-bit game / computer sound chips (our own emulation of their behaviour).
//   Chip: the hardware the details come from: 2A03 (NES-style), DMG (Game Boy-style), SN76489, AY-3-8910:
//     the volume curve (linear 4-bit, or logarithmic steps), the noise shift register, the clock
//     (Tuning "Chip clock": notes as the chip's integer dividers make them, slightly out of tune up
//     high) and the console's output filter.
//   Channel: Pulse (duty 12.5 / 25 / 50 / 75 %), Triangle (32 steps of 4 bits), Wave (32 x 4-bit
//     table: built-in shapes), Noise (long: hiss, short: metallic; the chip's 16 rates, fixed or by
//     key), Buzzer (the AY's hardware envelope at the note's pitch: saw down / up, triangle).
//   Everything moves in frames (60 Hz, or 50 Hz PAL), as on the consoles: the 4-bit volume
//   envelope (attack, frames per step down, sustain, release), the arpeggio (a chord cycled each
//   Arp speed frames), the pitch sweep (lasers, kicks), vibrato (with a delay), the duty sweep.
//   Poly: every note its own channel; off (Chip mode): one channel, the last note.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw {

struct ChipParams {
    enum {
        kChip, kChannel, kDuty, kWave, kNoiseMode, kNoiseRate, kNoiseKey, kBuzzer,
        kVolume, kAttack, kDecay, kSustain, kRelease,
        kArp, kArpSpeed, kSweep, kSweepTime, kVibDepth, kVibRate, kVibDelay, kDutySweep,
        kFrameRate, kTuning, kFilter, kPoly, kOutVolume, kCount
    };
    enum { k2A03, kDMG, kSN, kAY };
    enum { kPulse, kTriangle, kWaveCh, kNoise, kBuzzerCh };
    static constexpr int kFirstSound = kVolume, kFirstMod = kArp, kFirstOut = kFrameRate; // the window's sections
    static constexpr int kWaves = 8;

    ChipParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

// One Chip channel. Audio thread only.
class ChipSynth {
public:
    static constexpr int kVoices = 8;
    void SetParams(const ChipParams* p) { params_ = p; }
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    void Render(float* out, int frames, int rate); // adds into interleaved stereo

private:
    struct Voice {
        int key = 0, stage = 0;  // 0 off, 1 attack, 2 decay / sustain, 3 release
        bool held = false;
        float level = 0;         // the envelope, 0..15 (a 4-bit volume on the way out)
        float vel = 1;
        uint32_t age = 0;
        double phase = 0;        // the oscillator, 0..1
        double noisePhase = 0;   // noise: clocks owed to the shift register
        uint32_t lfsr = 1;
        float noiseOut = 0;
        double frameClock = 0;   // samples until the next frame
        int frame = 0;           // frames since the note started
        int arpStep = 0;
        float pitchOfs = 0;      // the sweep, in semitones
        int duty = 2;            // the duty sweep's current duty
    };
    void frameTick(Voice& v, const ChipParams& p);
    float sample(Voice& v, const ChipParams& p, double hz, double sr);
    float white();

    const ChipParams* params_ = nullptr;
    Voice voices_[kVoices];
    int held_[16] = {};
    int nHeld_ = 0;
    uint32_t counter_ = 0, seed_ = 0x13579bdfu;
    float bend_ = 0;
    float hpL_ = 0, lpL_ = 0; // the console filter (mono: the voices are summed before it)
};

} // namespace daw
