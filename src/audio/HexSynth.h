#pragma once
// HexWave synth: a polyphonic subtractive synth on stb_hexwave's bandlimited oscillators.
//
// Per voice: oscillator A (shape: reflect / peak time / half height / zero wait, or a preset
// wave) + oscillator B (same shape, octave + detune, level), a resonant low-pass filter with its
// own decay envelope, an ADSR amp envelope. Velocity scales the level; pitch bend +-2 semitones.
// Oscillator B can have its own wave. Shape mod moves the shape while a note plays (stb_hexwave
// morphs without artifacts): a decay envelope and the LFO push Peak time, Half height, Zero wait
// (or Peak + half: square toward triangle) on A, B or both. The LFO (per voice, restarts with the
// note, fades in over its delay) also does vibrato, filter wobble and tremolo.
// Unison stacks up to 7 detuned copies of A + B per note (random start phases), spread across the
// stereo field by Width (unison off: Width puts A left and B right). The filter: low pass 12 / 24 dB,
// high pass, band pass or notch, with key tracking, velocity to cutoff and a full ADSR (amount +-).
// Sub: a square or sine one or two octaves down; Noise: white noise with its own decay (the
// longest: no decay); both go into the filter. Porta: Poly off = one voice, the last held key
// sounds (Legato: overlapping notes slide without a new attack; Porta time: the slide).
#include "audio/AcidFilters.h"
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
        kAttack, kDecay, kSustain, kRelease, kVolume,
        kWaveB, kModTarget, kModOsc, kShapeEnv, kShapeDecay,
        kLfoWave, kLfoRate, kLfoDelay, kLfoShape, kLfoPitch, kLfoCutoff, kLfoAmp,
        kFilterType, kFilterAttack, kFilterSustain, kFilterRelease, kKeyTrack, kVelCutoff, kUnison, kUnisonDetune, kWidth,
        kPoly, kLegato, kPorta, kSubLevel, kSubOctave, kSubWave, kNoiseLevel, kNoiseDecay, kCount
    };
    enum Wave { Saw, Square, Triangle, AltSaw, Stairs, Custom };
    enum { kTargetPeak, kTargetHalf, kTargetZero, kTargetPeakHalf };
    enum { kOscAB, kOscA, kOscB };
    enum { kLfoSine, kLfoTriangle, kLfoSaw, kLfoSquare, kLfoRandom };
    enum { kLowPass, kLowPass24, kHighPass, kBandPass, kNotch, kLadder, kDiode, kCircuit }; // (the last three: Acid's)
    static constexpr int kMaxUnison = 7;
    static constexpr float kNoiseHold = 5000; // Noise decay at this: no decay
    // the Instrument window's rows: a heading ("Osc A", ...) or a parameter index
    struct Row { const char* heading; int param; };
    static const std::vector<Row>& Layout();
    // a wave preset's shape: reflect, peak time, half height, zero wait
    static void WaveShape(int wave, float shape[4]);

    HexParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v);  // clamped; picking a Wave sets the four shape values, editing a shape value makes it Custom
    void Reset();

    std::string presetName = "INIT"; // UI thread: the preset's name (shown, saved with the song)
    std::string presetFile;          // UI thread: the .preset it came from (< > step through its folder)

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
        HexWave* a[HexParams::kMaxUnison] = {};
        HexWave* b[HexParams::kMaxUnison] = {};
        HexWave* sub = nullptr;
        float subPhase = 0, nenv = 0; // sine sub; noise envelope
        int key = 0;
        bool held = false;
        int stage = 0; // 0 off, 1 attack, 2 decay, 3 sustain, 4 release
        float env = 0, fenv = 0, vel = 1;
        int fstage = 0;               // filter envelope: 1 attack, 2 decay / sustain, 3 release
        float ic[2][2][2] = {};       // filter state: [left / right][stage 1 / 2][ic1, ic2]
        LadderLP ladder[2];           // Acid's filters, left / right
        DiodeLP diode[2];
        CircuitLP circuit[2];
        float pitch = 60, target = 60, glide = 0; // MIDI key (fractional); glide speed in semitones / s
        uint32_t age = 0;
        float senv = 0;               // shape envelope 1 -> 0
        float lfoPhase = 0, lfoRand = 0, lfoLast = 0; // lfoLast: for the tremolo ramp
        int lfoTime = 0;              // samples since the note started (LFO delay)
        float lastA[4] = {-9, -9, -9, -9}, lastB[4] = {-9, -9, -9, -9}; // the shapes the oscillators have
    };
    void shapes(float a[4], float b[4]) const; // the base shapes of A and B
    void startVoice(Voice& v);                   // a silent voice: oscillators and filter from the start
    void attack(Voice& v, float velocity);       // a new attack (envelopes from where they are: no click)
    void monoNoteOn(int key, float velocity, int from, float glideSec);
    void monoNoteOff(int key);
    float lfoValue(Voice& v, float phaseInc);
    float rnd01() { seed_ = seed_ * 1664525u + 1013904223u; return float(seed_ >> 8) / 16777216.f; } // 0..1 // -1..1 at the voice's phase

    const HexParams* params_ = nullptr;
    Voice voices_[kVoices];
    uint32_t seed_ = 0x2545f491u;
    int held_[16] = {}; // mono: the held keys, last pressed last
    int nHeld_ = 0;
    float bend_ = 0;
    uint32_t counter_ = 0;
};

// One cycle of oscillator A's (osc 0) or B's (osc 1) base waveform (the Instrument window's picture), n samples.
void HexWavePreview(const HexParams& p, float* out, int n, int osc = 0);

} // namespace daw
