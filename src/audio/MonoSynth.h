#pragma once
// Mono: a monophonic bass / lead synth (our own design, laid out like the classic one-voice
// software monos).
//
//   OSC   pitch, wave (saw -> pulse morph), pulse width, an oscillator LFO (tempo-synced or free)
//         with amounts to pitch / wave / width, a sub oscillator one octave down, a second saw
//         detuned (unison)
//   PORTA legato (overlapping notes glide without a new attack) and glide time
//   AMP   gain, velocity, ADSR
//   FLT   24 dB/oct ladder, low-pass or high-pass: cutoff, resonance (self-oscillates at the top),
//         drive, key tracking, velocity, envelope amount (bipolar: the amp ADSR or its own), its own LFO
//   FX    mod (stereo chorus -> flanger: depth, color) and output drive
// Band-limited oscillators (PolyBLEP); one voice, last-note priority.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace daw {

struct MonoParams {
    enum {
        kPitch, kWave, kWidth, kLfoPitch, kLfoWave, kLfoWidth, kOscLfoSync, kOscLfoRate, kSub,
        kLegato, kPorta,
        kGain, kAmpVelo, kAttack, kDecay, kSustain, kRelease,
        kCutoff, kReso, kFilterDrive, kKeyTrack, kFilterVelo, kEnvAmount, kFilterLfo, kFltLfoSync, kFltLfoRate,
        kModDepth, kModColor, kDrive,
        // (added later: at the end, so songs keep their values)
        kSaw2, kDetune, kFilterMode, kFltUseAmp, kFAttack, kFDecay, kFSustain, kFRelease,
        kCount
    };
    enum { kLowPass, kHighPass }; // Filter mode
    static int Section(int i); // UI section: 0 osc, 1 porta, 2 amp, 3 filter, 4 fx
    static constexpr int kFirstPorta = kLegato, kFirstAmp = kGain, kFirstFilter = kCutoff, kFirstFx = kModDepth; // UI sections

    MonoParams() { Reset(); }
    std::string presetName = "INIT"; // UI thread: the preset's name (shown, saved with the song)
    std::string presetFile;          // UI thread: the .preset it came from (< > step through its folder)
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

// The voice of one channel. Audio thread only.
class MonoSynth {
public:
    void SetParams(const MonoParams* p) { params_ = p; }
    void Prepare(int rate); // UI thread (allocates the mod effect's delay), before the audio thread uses it
    void NoteOn(int key, float velocity, int from = -1, float glideSec = 0); // from >= 0: slide from that key
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const; // 1 while sounding (or the mod effect still rings)
    void Render(float* out, int frames, int rate, double bpm); // adds into interleaved stereo

private:
    void trigger(bool retrigger);
    float lfoRate(int syncParam, int rateParam, double bpm) const;

    const MonoParams* params_ = nullptr;
    // notes held, oldest first (last-note priority)
    int held_[16] = {};
    int nHeld_ = 0;
    int key_ = 60;
    float vel_ = 1;
    float pitch_ = 60, glideFrom_ = 60, glideSec_ = 0, glideT_ = 1; // glide: from -> key over glideSec
    // envelope: 0 off, 1 attack, 2 decay, 3 sustain, 4 release
    int stage_ = 0, fstage_ = 0; // the amp's, the filter's own
    float env_ = 0, fenv_ = 0;
    // oscillators
    double phase_ = 0, subPhase_ = 0, phase2_ = .37; // (saw 2 starts apart from saw 1)
    float lfoPhase_[2] = {0, 0};
    // ladder filter
    float s_[4] = {};
    // mod effect (stereo chorus / flanger)
    std::vector<float> modBuf_;
    int modPos_ = 0;
    float modLfo_ = 0, modFb_[2] = {0, 0}, modTail_ = 0;
    float dc_ = 0;
    float bend_ = 0;
};

} // namespace daw
