#pragma once
// Granular: a sample played as a cloud of short grains (windowed slices) at the notes' pitches.
// Each note schedules grains at Density per second; each grain reads Grain size of the sample from
// Position (moved by Scan while the note is held, scattered by Spray), at the note's pitch (Root =
// the sample's own pitch; Pitch spread: random cents), panned at random (Pan spread), sometimes
// backwards (Reverse: the chance), with a Hann window; the note has a simple Attack / Release.
// Built to grow: a grain carries everything it plays with (position, speed, length, pan, window),
// so new grain features (window shapes, per-grain filters, tempo-synced density, freeze...) are new
// parameters at the end of the list (old songs keep theirs) and new fields of Grain.
#include "audio/Effects.h" // ParamInfo
#include "audio/Sampler.h" // SampleData
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace daw {

struct GranularParams {
    enum { kPosition, kScan, kSpray, kSize, kDensity, kPitchSpread, kPanSpread, kReverse, kAttack, kRelease, kRoot, kVolume, kCount };
    GranularParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();
    int RootKey() const;      // the key that plays the sample at its own pitch

private:
    std::atomic<float> p_[kCount];
};

// One Granular channel. Audio thread only (SetSample: under the engine's lock).
class GranularSynth {
public:
    static constexpr int kVoices = 8, kGrains = 64; // grains per voice at once
    void SetParams(const GranularParams* p) { params_ = p; }
    std::shared_ptr<const SampleData> SetSample(std::shared_ptr<const SampleData> s); // the old one back (freed by the caller)
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    void Render(float* out, int frames, int rate); // adds into interleaved stereo
    float ShownPosition() const { return shownPos_.load(std::memory_order_relaxed); } // 0..1, for the view

private:
    struct Grain {
        bool on = false;
        double pos = 0, step = 1; // frames into the sample, frames per output sample (negative: backwards)
        int len = 1, age = 0;     // output samples
        float gl = 1, gr = 1;     // pan x level
    };
    struct Voice {
        bool on = false, held = false;
        int key = 0;
        float vel = 1, env = 0;
        double scan = 0;          // how far Scan has moved the position (0..1 of the sample)
        double untilNext = 0;     // output samples until the next grain
        uint32_t order = 0;
        Grain grains[kGrains];
    };
    void spawn(Voice& v, int rate);
    float rnd() { seed_ = seed_ * 1664525u + 1013904223u; return float(seed_ >> 8) / 16777216.f; } // 0..1

    const GranularParams* params_ = nullptr;
    std::shared_ptr<const SampleData> sample_;
    Voice voices_[kVoices];
    uint32_t seed_ = 0x3c6ef372u, counter_ = 0;
    float bend_ = 0;
    std::atomic<float> shownPos_{-1};
};

} // namespace daw
