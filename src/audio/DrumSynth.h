#pragma once
// Drum Synth: a drum machine of 48 synthesized pads (our own engine, no samples): the default kit
// has every General MIDI drum sound (keys 35-81). Each pad has a Model (kick, snare, clap, hats,
// cymbal, tom, rim, cowbell, shaker, clave, zap, conga, timbale, bell, tambourine, whistle, guiro,
// wood block, cuica, vibraslap) made by analog-style synthesis, played live on every hit: sine
// bodies with pitch sweeps, filtered noise, six detuned square oscillators for metal, inharmonic
// partials for bells, click trains for scrapes and rattles. Velocity changes the level, brightness and punch;
// each hit varies a little (a few cents, the noise), as real synth drums do.
//   per pad: Model, Key (a General MIDI drum key, or None), Level, Pan, Tune, Decay, Tone
//   (brightness / pitch sweep, per model), Snap (click / noise / attack, per model), Drive,
//   Velocity (how much velocity changes the sound), Choke group (open / closed hats), High pass
//   (12 dB/oct; 20 Hz = off).
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace daw {

// (new models go at the end: songs and kits store the number)
enum DrumModel { kKick, kSnare, kClap, kClosedHat, kOpenHat, kCymbal, kTom, kRim, kCowbell, kShaker, kClave, kZap,
                 kConga, kTimbale, kBell, kTambourine, kWhistle, kGuiro, kWoodBlock, kCuica, kVibraslap, kDrumModels };

struct DrumPadParams {
    // (new parameters go at the end: songs store them in this order)
    enum { kModel, kKey, kLevel, kPan, kTune, kDecay, kTone, kSnap, kDrive, kVelocity, kChoke, kHighPass, kCount };
    static constexpr int kCountV1 = 11; // songs saved before High pass
    static const std::vector<ParamInfo>& Params();
    static int KeyOf(float keyParam);        // the MIDI key of a Key value, -1 = none
    static float KeyParam(int key);          // the Key value of a MIDI key (35..81), 0 = none
    static const char* GmName(int key);      // "Closed Hi Hat"; nullptr outside 35..81
    static float DefaultDecay(int model);    // ms
    // automation: every pad's parameters in one list, index = pad * kCount + parameter ("Pad 3 Tune")
    static const std::vector<ParamInfo>& Flat();
    static bool Automatable(int flatIndex); // not Model, Key or Choke (they change what the pad is)
};

// The pads of one channel: written by the UI (and automation), read by the audio thread.
struct DrumKit {
    static constexpr int kPads = 48;
    DrumKit() { Reset(); }
    float Get(int pad, int i) const { return p_[pad][i].load(std::memory_order_relaxed); }
    void Set(int pad, int i, float v); // clamped
    void Reset();                      // the default kit: every GM drum sound (pads 1-16 the common ones)
    std::string PadName(int pad) const; // the GM sound of its key, else the model
    int selected = 0;                   // UI

private:
    std::atomic<float> p_[kPads][DrumPadParams::kCount];
};

class DrumSynth {
public:
    static constexpr int kVoices = 32;
    void Prepare(int rate) { rate_ = float(rate); }
    void SetKit(const DrumKit* kit) { kit_ = kit; }
    // audio thread
    void NoteOn(int key, float velocity);
    void NoteOff(int) {} // one-shots
    void Kill();
    int Active() const;
    void Render(float* out, int frames); // adds into interleaved stereo

private:
    struct Svf { // state-variable filter (TPT): low / band / high pass
        float g = 0, k = 1, a1 = 0, a2 = 0, a3 = 0, ic1 = 0, ic2 = 0;
        void set(float hz, float q, float rate);
        void run(float x, float& lp, float& bp, float& hp);
    };
    struct Voice {
        int pad = -1, model = 0;
        bool on = false;
        uint32_t age = 0;
        double t = 0;              // seconds since the hit
        float vel = 1, tune = 1, decay = .3f, tone = .5f, snap = .5f, drive = 0, gl = 1, gr = 1;
        float fade = 1, fadeStep = 0; // a choke / retrigger fades it out
        double phase[6] = {};
        Svf f1, f2, hpf;
        bool hpOn = false;
        uint32_t seed = 1;
    };
    void start(Voice& v, int pad, float velocity);
    float sample(Voice& v);
    static float noise(Voice& v);

    const DrumKit* kit_ = nullptr;
    float rate_ = 48000;
    Voice voices_[kVoices];
    uint32_t counter_ = 0, rand_ = 0x2545F491u;
};

} // namespace daw
