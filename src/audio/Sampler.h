#pragma once
// Simple sampler: one WAV per rack channel, played across the keyboard.
//
// The root key plays the sample at its own pitch and rate; other keys are resampled
// (linear interpolation). Options: root key, one-shot / gated, attack, release,
// start / end trim, reverse, loop and cut. Velocity scales the volume.
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace daw {

// Decoded audio, read-only once loaded (shared between the UI and the audio thread).
struct SampleData {
    std::string path, name; // name = file name without the extension
    int rate = 44100;
    int channels = 1;       // 1 or 2
    size_t frames = 0;
    std::vector<float> data; // interleaved, channels * frames

    double Seconds() const { return rate > 0 ? double(frames) / rate : 0; }
};

// Reads PCM 8/16/24/32-bit and float 32/64-bit WAV files (mono, stereo; more channels keep the first two).
std::shared_ptr<SampleData> LoadWav(const std::string& path, std::string& error);

// Per-channel settings. Written by the UI, read by the audio thread at note-on / note-off.
struct SamplerParams {
    std::atomic<int> root{60};          // MIDI key that plays the sample unchanged (60 = C4)
    std::atomic<bool> oneShot{false};   // false (default): the note's end stops it (Release); true: play to the end
    std::atomic<bool> reverse{false};
    std::atomic<bool> loop{false};
    std::atomic<bool> cut{false};       // a new note cuts what is still playing (a ~5 ms fade: no click)      // Start..End repeats while the note sounds (its end: Release, even with 1-Shot)
    std::atomic<float> attack{0.f};     // seconds
    std::atomic<float> release{0.05f};  // seconds (gated mode)
    std::atomic<float> start{0.f};      // 0..1 of the sample
    std::atomic<float> end{1.f};        // 0..1, > start
    std::atomic<float> fadeOut{0.f};    // seconds: the volume falls to 0 over the last part of the played range
    std::atomic<bool> clip{false};      // "Audio Clip": an audio clip (its pattern is one note as long as the sample)

    void Reset();
};

// The voices of one channel. Audio thread only (the engine swaps the sample under its lock).
class Sampler {
public:
    static constexpr int kMaxVoices = 32;

    void SetParams(const SamplerParams* p) { params_ = p; }
    void SetSample(std::shared_ptr<const SampleData> s); // stops all voices
    bool Loaded() const { return sample_ != nullptr; }

    // from >= 0: glide (see NoteEv): slide the voice playing `from`, or start at its pitch
    void NoteOn(int key, float velocity, int outRate, int from = -1, float glideSec = 0);
    void NoteOff(int key, int outRate);
    void ReleaseAll(int outRate); // note-off for every held voice
    void Kill();                  // silence now
    int Active() const;

    // Adds the voices into an interleaved stereo buffer.
    void Render(float* out, int frames);
    void SetTune(float semitones) { tune_ = std::exp2(double(semitones) / 12.0); } // the master Pitch: faster / slower

private:
    enum class Stage : uint8_t { Off, Attack, Sustain, Release };
    struct Voice {
        Stage stage = Stage::Off;
        uint8_t key = 0;
        bool held = false;
        double pos = 0, step = 1; // frames into the sample, frames per output frame
        double lo = 0, hi = 0;    // playable frames [lo, hi]
        int dir = 1;              // +1 forward, -1 reverse
        float gain = 1, env = 0, attackInc = 1, releaseDec = 1;
        uint32_t age = 0;
        float pitch = 0, target = 0, glide = 0; // semitones from the root key; glide speed in semitones / s
    };
    void release(Voice& v, int outRate);

    std::shared_ptr<const SampleData> sample_;
    const SamplerParams* params_ = nullptr;
    Voice voices_[kMaxVoices];
    uint32_t counter_ = 0;
    int outRate_ = 48000;
    double tune_ = 1; // playback speed x (the master Pitch)
};

} // namespace daw
