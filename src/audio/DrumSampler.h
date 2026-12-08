#pragma once
#include <cmath>
// Drum Sampler: 16 pads, a sample each. Pad 1 (top left) plays on the Starting note (C3 by
// default), the next pads on the semitones above it, left to right, row by row. One-shot: a hit
// plays the whole sample (the note's length does not matter); the same pad again restarts it
// (the old hit fades out in a few ms). Each pad: Volume, Pitch (semitones, the sample read faster
// / slower), Pan, High pass and Low pass (12 dB, set at the hit). Velocity scales the volume.
#include "audio/Effects.h" // ParamInfo
#include "audio/Sampler.h" // SampleData
#include <atomic>
#include <memory>
#include <vector>

namespace daw {

struct DrumSamplerParams {
    static constexpr int kPads = 16;
    enum { kVolume, kPitch, kPan, kHighPass, kLowPass, kPerPad }; // a pad's settings
    enum { kStart = 0, kFirstPad = 1 };
    static constexpr int kCount = kFirstPad + kPads * kPerPad;
    static int Index(int pad, int what) { return kFirstPad + pad * kPerPad + what; }

    DrumSamplerParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();   // all (save, presets)
    static const std::vector<ParamInfo>& PadParams(); // the window's rows: Starting note, then a pad's five
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();
    int StartKey() const { return 24 + int(Get(kStart)); } // pad 1's key (the choices start at C1)

private:
    std::atomic<float> p_[kCount];
};

// The pads' samples (immutable once made; a change makes a new kit, swapped in under the lock).
struct DrumPadSet {
    std::shared_ptr<const SampleData> pad[DrumSamplerParams::kPads];
};

// One Drum Sampler channel. Audio thread only.
class DrumSamplerSynth {
public:
    static constexpr int kVoices = 32;
    void SetParams(const DrumSamplerParams* p) { params_ = p; }
    std::shared_ptr<const DrumPadSet> SetKit(std::shared_ptr<const DrumPadSet> kit); // returns the old one (freed by the caller)
    void NoteOn(int key, float velocity, int outRate);
    void NoteOff(int) {} // one-shot
    void ReleaseAll() {}
    void Kill();
    int Active() const;
    void Render(float* out, int frames, int outRate); // adds into interleaved stereo
    void SetTune(float semitones) { tune_ = std::exp2(double(semitones) / 12.0); } // the master Pitch

private:
    struct Svf { float ic1 = 0, ic2 = 0; };
    struct Voice {
        bool on = false;
        int pad = 0;
        const SampleData* smp = nullptr; // the kit's (a swap stops the voices whose pad changed)
        double pos = 0, step = 1;
        float gl = 1, gr = 1;   // volume x velocity x pan
        float fade = 1, fadeDec = 0; // a restarted hit fading out
        float hpG = 0, hpK = 1.414f, lpG = 0, lpK = 1.414f; // the filters (TPT state-variable, 12 dB)
        bool hp = false, lp = false;
        Svf h[2], l[2];
    };
    std::shared_ptr<const DrumPadSet> kit_;
    const DrumSamplerParams* params_ = nullptr;
    Voice voices_[kVoices];
    unsigned age_ = 0;
    double tune_ = 1;
};

} // namespace daw
