#pragma once
// Acid: a simple monophonic bass-line synth in the classic style (our own design, made to go with
// the Pattern note effect). One oscillator (saw or square, bandlimited), a resonant 4-pole low-pass
// with a soft-saturating feedback path, two envelopes:
//   - filter: jumps up at each new note and falls over Decay; Env mod sets how far it opens
//   - amp: a quick attack, held while the key is down, a short release
// Accent (velocity 100 and up, e.g. Pattern's Accent): louder, and a short filter sweep through a
// capacitor that Resonance shapes: low, a quick bright stab; high, a slower rise peaking some 40 ms
// into the note (the "wow"), building up over consecutive accents. Slide: a note that starts while the previous one is
// still held (or a glide from Pattern / Note Glide) slides its pitch over Slide time without
// restarting the envelopes; releasing it slides back to a key still held. One voice.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw {

struct AcidParams {
    // (new parameters go at the end: songs store them in this order)
    enum { kWave, kTuning, kCutoff, kResonance, kEnvMod, kDecay, kAccent, kSlide, kDrive, kVolume, kFilter, kCount };
    enum { kSaw, kSquare };
    enum { kLadder, kDiode, kCircuit }; // Filter

    AcidParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

// Filter: Ladder (four separate one-pole stages, resonance up to self-oscillation: round and full) or
// Diode (the classic bass-line box's kind: four coupled stages, the first capacitor half the others,
// a high pass in the resonance feedback: leaner, about 20 dB/oct near cutoff, the bass kept with
// resonance up, stopping short of self-oscillation) or Circuit (the same diode core with everything
// around it as in the classic box's circuit, after Tim Stinchcombe's analysis of it: the coupling
// capacitors' high passes in the resonance loop and in the signal path, the resonance range).
// One Acid channel. Audio thread only.
class AcidSynth {
public:
    static constexpr int kAccentVel = 100; // velocity from which a note is accented (of 127)

    void SetParams(const AcidParams* p) { params_ = p; }
    void NoteOn(int key, float velocity, int from = -1, float glideSec = 0); // from >= 0: slide from that key
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const { return stage_ != 0; }
    void Render(float* out, int frames, int rate); // adds into interleaved stereo

private:
    void trigger(bool accent); // a new note: the envelopes start again

    const AcidParams* params_ = nullptr;
    int held_[16] = {}; // the keys held, last pressed last
    int nHeld_ = 0;
    int key_ = -1;      // the key sounding
    int stage_ = 0;     // 0 off, 1 attack, 2 held, 3 release
    float amp_ = 0, fenv_ = 0, accCap_ = 0; // accCap_: the accent sweep's capacitor (0..1)
    bool accent_ = false;
    float pitch_ = 60, target_ = 60, slideSec_ = 0; // MIDI key (fractional)
    double phase_ = 0;
    float s_[4] = {}, dc_ = 0; // filter stages, a DC blocker
    float d_[5] = {}, dIn_ = 0; // the diode filter: its four nodes and the feedback high pass; the last input
    float diode(float x, float fc, float r, float sr); // one sample through the diode filter
    // the Circuit filter: the core's four nodes, its last input current, the high passes (one-pole
    // sections) in the signal path and in the resonance loop
    float c_[4] = {}, cU_ = 0, cFwd_[5] = {}, cLoop_[6] = {};
    float circuit(float x, float fc, float r, float sr);
    float bend_ = 0;
};

} // namespace daw
