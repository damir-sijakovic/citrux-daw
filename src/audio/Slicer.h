#pragma once
#include <cmath>
// Slicer: a beat slicer. A loop (WAV) is cut into slices at its transients (or on a beat grid);
// slice 1 plays on C4 (key 60), slice 2 on C#4 and so on. "Dump" writes the slices as notes at
// their places in the loop, so the pattern plays the loop back (and can be rearranged).
//
//   Pitch shift, Fit (play speed follows the song tempo against the loop's own tempo, like tape),
//   Attack / Decay per slice, Declick (short fades at the slice edges), Play to end (run on past
//   the slice until the key is released), Gate (stop on key release; off = the whole slice),
//   Volume. Each slice can be reversed.
#include "audio/Effects.h" // ParamInfo
#include "audio/Sampler.h" // SampleData, LoadWav
#include <atomic>
#include <memory>
#include <vector>

namespace daw {

struct SlicerParams {
    enum { kSliceMode, kSensitivity, kBeats, kPitch, kFit, kAttack, kDecay, kDeclick, kPlayToEnd, kGate, kVolume, kCount };
    enum Mode { Transients, Grid4, Grid8, Grid16 };

    SlicerParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    static int BeatsOf(int choice); // Beats choice -> beats (1, 2, 4 ... 64)
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v);
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

// A sliced loop, immutable once made (the UI makes a new one when the slicing changes).
struct SliceSet {
    std::shared_ptr<const SampleData> sample;
    std::vector<size_t> starts;   // slice start frames (ascending, first is 0)
    std::vector<uint8_t> reverse; // per slice
    int beats = 4;                // the loop's length in beats
    double Bpm() const { return sample && sample->frames ? beats * 60.0 * sample->rate / double(sample->frames) : 120; }
    size_t End(size_t i) const { return i + 1 < starts.size() ? starts[i + 1] : (sample ? sample->frames : 0); }
};

// Slicing (UI thread): transients (sensitivity 0..100) or an even grid of the loop's beats.
std::vector<size_t> FindSlices(const SampleData& s, int mode, float sensitivity, int beats);
int GuessBeats(const SampleData& s); // the beat count that gives a tempo nearest 120 BPM (80..160)
const char* SlicerBeatChoice(int beats); // label for a beat count

// The voices of one channel. Audio thread only (SetSlices under the engine lock).
class SlicerSynth {
public:
    static constexpr int kVoices = 16, kFirstKey = 60;
    void SetParams(const SlicerParams* p) { params_ = p; }
    std::shared_ptr<const SliceSet> SetSlices(std::shared_ptr<const SliceSet> s); // returns the old one (free it off the audio thread)
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    int Active() const;
    void Render(float* out, int frames, int rate, double bpm);
    void SetTune(float semitones) { tune_ = std::exp2(double(semitones) / 12.0); } // the master Pitch

private:
    struct Voice {
        bool on = false, held = false, releasing = false;
        int key = 0;
        double pos = 0, lo = 0, hi = 0; // frames; plays from lo to hi (reverse: hi to lo)
        int dir = 1;
        float gain = 1, env = 0, rel = 1;
        uint32_t age = 0;
    };
    const SlicerParams* params_ = nullptr;
    std::shared_ptr<const SliceSet> set_;
    Voice voices_[kVoices];
    uint32_t counter_ = 0;
    double tune_ = 1;
};

} // namespace daw
