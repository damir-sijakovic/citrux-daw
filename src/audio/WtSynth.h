#pragma once
// Wavetable synth: two wavetable oscillators (position through the table's frames, octave /
// semitone / fine tune, level, unison up to 8 with detune and stereo spread), a position envelope
// and an LFO that move the positions, a resonant filter (low / band / high pass) with its own
// decay envelope, an ADSR amp envelope. 16 voices, velocity, pitch bend +-2 semitones, glide.
// PORTA: Poly off makes it a mono synth like Mono (Legato: overlapping notes slide without a new
// attack and only they glide; Porta time: the slide).
#include "audio/Effects.h" // ParamInfo
#include "audio/Wavetable.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace daw {

// Settings of one wavetable channel. Written by the UI, read by the audio thread.
struct WtParams {
    enum {
        // oscillator A, then B (same layout, kOscB + offset)
        kPos, kLevel, kOctave, kSemi, kFine, kUnison, kUniDetune, kUniSpread, kOscCount,
        kOscA = 0, kOscB = kOscCount,
        kPosEnv = 2 * kOscCount, kPosEnvDecay, kLfoWave, kLfoRate, kLfoPos, kLfoPitch, kLfoCutoff,
        kFilterType, kCutoff, kResonance, kFilterEnv, kFilterDecay,
        kAttack, kDecay, kSustain, kRelease, kVolume,
        kPoly, kLegato, kPorta, // PORTA (added later: songs save the parameters in this order)
        kCount
    };
    static constexpr int kFirstMod = kPosEnv, kFirstFilter = kFilterType, kFirstPorta = kPoly; // UI sections

    WtParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();

    std::string table[2]; // wavetable ids of A and B (UI thread; the audio side gets the data via Engine)
    std::string presetName = "INIT"; // UI thread: the preset's name (shown, saved with the song)
    std::string presetFile;          // UI thread: the .preset it came from (< > step through its folder)

private:
    std::atomic<float> p_[kCount];
};

// The voices of one channel. Audio thread only.
class WtSynth {
public:
    static constexpr int kVoices = 16, kMaxUnison = 8;
    void SetParams(const WtParams* p) { params_ = p; }
    // under the engine lock; returns the previous table so the caller frees it outside the audio thread
    std::shared_ptr<const Wavetable> SetTable(int osc, std::shared_ptr<const Wavetable> t) { table_[osc].swap(t); return t; }
    void NoteOn(int key, float velocity, int from = -1, float glideSec = 0); // from >= 0: glide
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    void Render(float* out, int frames, int rate); // adds into interleaved stereo

private:
    struct Voice {
        int key = 0;
        bool held = false;
        int stage = 0; // 0 off, 1 attack, 2 decay, 3 sustain, 4 release
        float env = 0, fenv = 0, penv = 0, vel = 1;
        float pitch = 60, target = 60, glide = 0;
        float phase[2][kMaxUnison] = {};
        float lfo = 0, sh = 0;
        float pos[2] = {-1, -1}; // last position (smoothed per chunk)
        float ic[2][2] = {};     // filter state, left / right
        uint32_t age = 0;
    };
    float random(); // -1..1
    void startVoice(Voice& v);                         // fresh voice state (phases, filter, envelopes)
    void monoNoteOn(int key, float velocity, int from, float glideSec);
    void monoNoteOff(int key);
    int held_[16] = {};                                // mono: the held keys, last pressed last
    int nHeld_ = 0;
    const WtParams* params_ = nullptr;
    std::shared_ptr<const Wavetable> table_[2];
    Voice voices_[kVoices];
    float bend_ = 0;
    uint32_t counter_ = 0, rand_ = 0x9e3779b9u;
};

} // namespace daw
