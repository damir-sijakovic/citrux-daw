#pragma once
// Pad: an FFT-based additive synth (the PADsynth idea, our own code). 16 partials, each not a line
// but a band of frequencies Width wide (in cents; Width scale: wider or narrower up the series) with
// a Profile (Gauss: smooth; Flat: an even band; Twin: two close peaks, a slow beating). The bands
// are drawn into one long spectrum with random phases and turned into a seamless loop by one inverse
// FFT: the sound of many slightly detuned voices (choirs, strings, glass, drones) at no cost while
// playing. Stereo: left and right get different phases (wide). One loop per octave (C0..C8), so
// high notes do not alias. The loops are rebuilt on a background thread when a sound parameter
// changes (the envelope, Velocity and Volume act at once). 16 voices, each from a random point of
// the loop; ADSR; pitch bend.
// Built to grow: new parameters go at the end of the list (old songs keep theirs).
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace daw {

struct PadParams {
    static constexpr int kPartials = 16;
    enum {
        kH1, kH16 = kH1 + kPartials - 1, // the partials' levels (0..100 %)
        kWidth, kWidthScale, kProfile, kStretch, kBright, kOddEven, kStereo, kLength,
        kAttack, kDecay, kSustain, kRelease, kVelocity, kVolume, kCount
    };
    static constexpr int kFirstRow = kWidth;   // the window: the partials are the bars, the rest rows
    static constexpr int kFirstPlay = kAttack; // before it: the sound (a change rebuilds the loops)

    PadParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();
    // the partials' levels from a shape: sine, saw, square, organ, choir, glass, clear
    void SetShape(const char* name);
    uint32_t Revision() const { return rev_.load(std::memory_order_relaxed); } // bumped by a sound change

private:
    std::atomic<float> p_[kCount];
    std::atomic<uint32_t> rev_{1};
};

class PadSynth {
public:
    static constexpr int kVoices = 16, kTables = 9; // one loop per octave: C0 .. C8
    PadSynth() = default;
    ~PadSynth();
    PadSynth(const PadSynth&) = delete;
    PadSynth& operator=(const PadSynth&) = delete;
    void SetParams(const PadParams* p) { params_ = p; }
    void Start(int rate); // UI thread: the builder thread (once) and its first loops
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    // adds into interleaved stereo; offline (export): waits for loops being built (not live: silence)
    void Render(float* out, int frames, int rate, bool offline);

private:
    struct Tables {
        int rate = 0, n = 0;     // the loops' sample rate and length (a power of two)
        uint32_t rev = 0;        // the parameters' revision they were built from
        std::vector<float> data; // [table][channel][n]
        const float* Get(int t, int c) const { return data.data() + (size_t(t) * 2 + size_t(c)) * size_t(n); }
    };
    struct Voice {
        int key = 0, stage = 0; // 0 off, 1 attack, 2 decay / sustain, 3 release
        bool held = false;
        float env = 0, vel = 1;
        double pos = 0;         // in the loop (samples)
        uint32_t age = 0;
    };
    void loop();                                       // the builder thread
    Tables* build(const PadParams& p, int rate, uint32_t rev) const;

    const PadParams* params_ = nullptr;
    Voice voices_[kVoices];
    uint32_t counter_ = 0, seed_ = 12345;
    float bend_ = 0;
    Tables* cur_ = nullptr;                    // audio thread
    std::atomic<Tables*> pending_{nullptr};    // built, not yet taken by the audio thread
    std::atomic<Tables*> retired_{nullptr};    // given back by the audio thread, for the builder to free
    std::atomic<int> rate_{0};
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic<bool> quit_{false}, busy_{false};
};

} // namespace daw
