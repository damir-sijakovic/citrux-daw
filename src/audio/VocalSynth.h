#pragma once
// Vocal: human-like sounds sung by MBROLA (a diphone speech synthesizer) at the notes' pitches. No
// words: a Sound (a vowel, a hum, a syllable, or random syllables, one per note) at each note's pitch,
// chords too. The voice is an MBROLA voice database (e.g. us1) from ~/Documents/citrux-files/voices.
//   Each note is synthesized whole on a background thread (MBROLA reads the voice file and
//   allocates: not in the audio thread), well under a millisecond, with a long vowel. While the key
//   is held the vowel loops (whole pitch periods: seamless); the release jumps, in step with the
//   period, near the vowel's end, so the ending (the coda, the breath out) follows at once.
//   Formant: the synthesis is pitched down / up and played back faster / slower: the same note with
//   a lighter / deeper voice (smaller / bigger throat). Vibrato (after a delay), Drift (slow random
//   pitch), Attack, Release, Volume.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct MbVoice;

namespace daw {

struct VocalParams {
    enum { kSound, kFormant, kVibDepth, kVibRate, kVibDelay, kDrift, kAttack, kRelease, kPoly, kVolume, kCount };
    enum { kRandomSound = 0 }; // the first Sound: random syllables
    VocalParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v);
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

// One Vocal channel. NoteOn / NoteOff / Render: the audio thread; SetVoice: the UI thread.
class VocalSynth {
public:
    static constexpr int kVoices = 12;
    VocalSynth();
    ~VocalSynth();
    void SetParams(const VocalParams* p) { params_ = p; }
    // a voice database (nullptr: none, silent); the old one is closed here. False: not a voice.
    bool SetVoice(const std::string& path, std::string& error);
    const std::string& VoicePath() const { return path_; }
    std::string VoiceName() const;
    std::string Phonemes() const; // the voice's phonemes (for the window)

    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    // adds into interleaved stereo; offline (a WAV export, no device): waits for the notes' synthesis
    void Render(float* out, int frames, int rate, bool offline = false);

private:
    struct Voice {
        std::atomic<int> state{0}; // 0 free, 1 waiting for its synthesis, 2 playing
        std::atomic<uint32_t> gen{0};
        std::vector<float> buf;    // the synthesis (the voice's rate)
        int len = 0, vowelA = 0, vowelB = 0, tailAt = 0; // the loop (vowel), where a release jumps to
        float period = 100;        // samples
        double loopLen = 0;        // whole periods (the loop's length, fractional samples)
        double xfOfs = 0;          // a jump's crossfade: the old place is pos + xfOfs, for xf more output samples
        int xf = 0, xfLen = 1;
        float synthF0 = 220, hz = 220; // what was synthesized, what is wanted
        int key = 0;
        float vel = 1;
        bool held = false, released = false;
        double pos = 0;
        float env = 0, relEnv = 1;
        double age = 0;            // seconds since the note began (vibrato delay)
        uint32_t order = 0;
    };
    struct Job { int voice; uint32_t gen; float f0; int sound; uint32_t seed; };
    void worker();
    void synthesize(Voice& v, const Job& j);

    const VocalParams* params_ = nullptr;
    Voice voices_[kVoices];
    // the background synthesis
    std::thread thread_;
    std::mutex m_;              // the voice database and the queue
    std::condition_variable cv_;
    std::vector<Job> queue_;    // (reserved: no allocation when the audio thread adds)
    bool quit_ = false;
    MbVoice* mb_ = nullptr;
    std::string path_;
    int dbRate_ = 16000;
    std::vector<short> scratch_;
    Job pending_[kVoices];      // notes not yet queued (the worker held the lock): the next block
    int pendingN_ = 0;
    // audio side
    float bend_ = 0;
    uint32_t counter_ = 0, seed_ = 0x51ed27u;
    float drift_ = 0, driftTarget_ = 0;
    double driftClock_ = 0;
};

} // namespace daw
