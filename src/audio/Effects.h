#pragma once
// Insert effects. Every rack channel has a chain of effects that runs on the channel's
// stereo signal before its mixer strip (fader / pan).
//
// Threads: the UI creates an effect (Prepare allocates its buffers) and the engine inserts
// it under its lock; the audio thread only calls Process. Parameters are atomics, written
// by the UI and read by the audio thread once per block.
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace daw {

struct ParamInfo {
    // Hidden: stored and saved but not shown (e.g. a Sidechain's ID).
    // SidechainRef: the ID of a Sidechain effect (0 = off); the UI lists the live Sidechains.
    // ChannelRef: a rack channel 1..32 whose audio the effect hears (0 = none); the UI lists the
    // channels in use. Neither is automated nor set by presets.
    enum class Kind { Linear, Log, Choice, Toggle, Hidden, SidechainRef, ChannelRef };
    const char* name;
    Kind kind;
    float min, max, def;
    const char* unit = "";             // shown after the value ("ms", "%", "Hz")
    std::vector<const char*> choices{}; // Choice: one label per value 0..n-1
    int disabledBy = -1;               // greyed out while that parameter is not 0
    bool inView = false;               // edited in the effect's view, not listed as a row
};

// Value <-> slider position 0..1 (log parameters map exponentially).
float ParamToNorm(const ParamInfo& p, float v);
float ParamFromNorm(const ParamInfo& p, float n);
std::string FormatParam(const ParamInfo& p, float v);

struct FxContext {
    int rate = 48000;
    double bpm = 120;
    uint64_t block = 0; // audio block counter (sidechain values carry the block they were made in)
    bool playing = false; // transport running
    double beat = 0;      // song position at the start of this block (beats)
    // every channel's audio of this block after its effects, before its fader / pan / mute
    // (interleaved stereo, `frames` long); a channel an effect listens to (SourceChannel) is rendered
    // before the others, so its tap is this block's
    const float* const* taps = nullptr;
    // every channel's loudness in the last block (RMS after its effects; 0 when silent): the Follower
    const float* levels = nullptr;
    // every channel's notes at its note taps this block ([channel * kNoteTaps + tap], see
    // Effect::NoteTap; filled only for channels a Route takes notes from): the Route effect
    const class NoteBuf* noteTaps = nullptr;
};

// note taps of a channel: 0 its note chain's end, 1 its input (before its note effects), 2.. after
// each of its first 8 note effects
constexpr int kNoteTaps = 10;

// A note travelling through a channel's note effects to its instrument. `from` >= 0 asks the
// instrument to glide: an "on" whose `from` key is still sounding slides that voice to `key`
// (legato, no new attack); otherwise a new voice starts at `from`'s pitch and slides.
// bend: not a note but the pitch of the channel's sounding notes, `semis` from their keys (the
// Tracker's slides, vibrato, arpeggio); note effects after the one that made it never see it, the
// engine passes it on past them.
struct NoteEv {
    bool on = true;
    int key = 60, vel = 100;
    int from = -1;
    float glideMs = 0;
    bool bend = false;
    float semis = 0;
};

// Fixed-size event list (the audio thread never allocates).
class NoteBuf {
public:
    static constexpr int kCap = 256;
    void clear() { n_ = 0; }
    void push(const NoteEv& e) { if (n_ < kCap) ev_[n_++] = e; }
    void assign(const NoteBuf& o) { n_ = o.n_; for (int i = 0; i < n_; ++i) ev_[i] = o.ev_[i]; } // (only the events used)
    int size() const { return n_; }
    const NoteEv& operator[](int i) const { return ev_[i]; }
private:
    NoteEv ev_[kCap];
    int n_ = 0;
};

// Sidechain bus: every Sidechain effect publishes its control value under its ID once per block;
// a Compressor (or anything else) reads it. A value older than two blocks counts as absent, so a
// removed, bypassed or missing Sidechain simply switches the reader off.
constexpr int kMaxSidechainId = 255;
void SidechainPublish(int id, float value, uint64_t block);
bool SidechainRead(int id, uint64_t block, float& value);

// A named setting of an effect: these parameters on top of the defaults.
struct FxPreset {
    const char* name;
    std::vector<std::pair<int, float>> values;
};

class Effect {
public:
    static constexpr int kMaxParams = 160; // Tracker: 64 rows x 2 values + its settings
    virtual ~Effect() = default;

    virtual const char* TypeId() const = 0; // stable id, used in the session file
    virtual const char* Name() const = 0;
    virtual std::string DisplayName() const { return Name(); } // e.g. "Sidechain #2"
    virtual const std::vector<ParamInfo>& Params() const = 0;

    virtual void Prepare(int rate) = 0;                                    // UI thread, may allocate
    virtual void Process(float* lr, int frames, const FxContext& ctx) = 0; // audio thread, interleaved stereo, in place

    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v);    // clamped to the parameter range
    void ResetParams();          // all parameters to their defaults
    virtual std::string Status() const { return {}; } // live readout for the UI (e.g. gain reduction)
    virtual const std::vector<FxPreset>& Presets() const { static const std::vector<FxPreset> none; return none; }
    virtual void ApplyPreset(size_t i); // defaults, then the preset's values
    int MatchPreset() const;    // the preset the parameters equal, -1 if none
    // After loading a song that saved `savedCount` parameters: an effect whose newer parameters
    // would change how an older song sounds sets them to the old behaviour here.
    virtual void Upgrade(int savedCount) { (void)savedCount; }
    virtual const char* ViewTag() const { return nullptr; } // element tag of a custom view in the Effects window

    // Note effects (Arpeggiator, Glide...) sit before the instrument: they turn the notes of a
    // block (`in`) into the notes for the next stage (`out`); called once per block, also with no
    // input, so they can generate notes over time. Process() is not used for them.
    virtual bool IsNoteFx() const { return false; }
    virtual bool IsModFx() const { return false; } // a modulator (ModFx.h): first in the chain, moves a slider
    virtual int SourceChannel() const { return -1; } // a channel (0-based) whose audio this effect hears
    virtual int NoteSource() const { return -1; } // a channel (0-based) whose notes this note effect takes (Route)
    virtual int NoteTap() const { return 0; }     // ... at which of its note taps
    virtual void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) {}
    virtual void NotesReset() {} // forget held / sounding notes (panic, chain changes)
    // every note the channel's instrument starts / stops (after the note effects), told to its
    // audio effects so they can follow the played pitch (Ring Modulator); audio thread
    virtual void HearNote(int key, bool on) { (void)key; (void)on; }
    // an effect that uses a file besides its numbers (Convolution: the impulse response sample);
    // saved with the song and in effect presets. SetFilePath: UI thread (the effect loads it itself)
    virtual bool UsesFile() const { return false; }
    virtual std::string FilePath() const { return {}; }
    virtual void SetFilePath(const std::string& path) { (void)path; }
    // more than numbers to keep (Note Circle: its drawing), as text without ':' ';' ',' or line
    // breaks; saved with the song and in effect presets. UI thread
    virtual std::string Data() const { return {}; }
    virtual void SetData(const std::string& data) { (void)data; }

    std::atomic<bool> bypass{false};

protected:
    std::atomic<float> p_[kMaxParams];
};

// Lock-free copy of the latest samples, written by the audio thread, read by the UI (a reader
// may see a few samples being overwritten: fine for displays).
struct SampleRing {
    static constexpr int kSize = 16384;
    SampleRing();
    void Push(float l, float r);       // audio thread
    int Capture(float* l, float* r, int n) const; // UI thread: latest n samples, returns how many
    void Publish() { written_.store(w_, std::memory_order_release); } // after a block of pushes
private:
    std::unique_ptr<std::atomic<float>[]> l_, r_;
    uint64_t w_ = 0;
    std::atomic<uint64_t> written_{0};
};

// Spectrum analyzer / sonogram with a loudness meter. Audio passes unchanged: the audio thread
// only copies samples into a ring buffer (the UI does the FFT) and runs the ITU-R BS.1770
// K-weighting for momentary (400 ms) and short-term (3 s) loudness plus a sample peak.
class Analyzer : public Effect {
public:
    enum { kView, kSource, kSize, kSmooth, kSlope, kSpeed, kRange, kPeakHold };
    static constexpr int kRing = SampleRing::kSize;

    Analyzer();
    const char* TypeId() const override { return "analyzer"; }
    const char* Name() const override { return "Analyzer"; }
    const std::vector<ParamInfo>& Params() const override;
    void Prepare(int rate) override;
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;
    const char* ViewTag() const override { return "fxanalyzer"; }

    // UI thread: the latest n samples (n <= kRing); returns how many were available.
    int Capture(float* l, float* r, int n) const { return ring_.Capture(l, r, n); }
    int Rate() const { return rate_; }
    float Momentary() const { return mom_.load(std::memory_order_relaxed); } // LUFS (-inf = silence)
    float ShortTerm() const { return short_.load(std::memory_order_relaxed); }
    float PeakDb() const;

private:
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float z1[2] = {}, z2[2] = {};
        float run(float x, int c)
        {
            const float y = b0 * x + z1[c];
            z1[c] = b1 * x - a1 * y + z2[c];
            z2[c] = b2 * x - a2 * y;
            return y;
        }
    };
    SampleRing ring_;
    int rate_ = 48000;
    Biquad shelf_, highpass_;     // K-weighting stages
    double blockSum_ = 0;         // K-weighted power of the current 100 ms block
    int blockN_ = 0, blockLen_ = 4800;
    double blocks_[30] = {};      // last 3 s of 100 ms blocks
    int blockIdx_ = 0, blocksFilled_ = 0;
    std::atomic<float> mom_, short_, peak_{0};
};

// Oscilloscope. Audio passes unchanged; samples go to a ring buffer and the view (ScopeView)
// draws them. Sync Pitch detects the period (on the UI thread) and shows whole cycles from a
// rising zero crossing, so a held note stands still; Trigger shows a fixed time from a zero
// crossing; Free just shows the latest samples.
class Oscilloscope : public Effect {
public:
    enum { kSync, kCycles, kTime, kSource, kAutoGain, kZoom, kFreeze };

    const char* TypeId() const override { return "oscilloscope"; }
    const char* Name() const override { return "Oscilloscope"; }
    const std::vector<ParamInfo>& Params() const override;
    void Prepare(int rate) override { rate_ = rate; }
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;
    const char* ViewTag() const override { return "fxscope"; }

    int Capture(float* l, float* r, int n) const { return ring_.Capture(l, r, n); }
    int Rate() const { return rate_; }
    std::atomic<float> detectedHz{0}; // written by the view's pitch detector (0 = none)

private:
    SampleRing ring_;
    int rate_ = 48000;
};

// Stereo field analyzer. The view (StereoView) shows a goniometer, a polar plot or a
// per-frequency panorama of the input; correlation, width and balance are measured here
// (smoothed, ~300 ms). Solo replaces the output with one part of the input (mid, side, left or
// right, as mono) to listen to it; the display always shows the input.
class Stereoscope : public Effect {
public:
    enum { kMode, kSolo, kAutoGain, kZoom, kPersistence };

    const char* TypeId() const override { return "stereoscope"; }
    const char* Name() const override { return "Stereoscope"; }
    const std::vector<ParamInfo>& Params() const override;
    void Prepare(int rate) override { rate_ = rate; cLR_ = cLL_ = cRR_ = cM_ = cS_ = 0; }
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;
    const char* ViewTag() const override { return "fxstereo"; }

    int Capture(float* l, float* r, int n) const { return ring_.Capture(l, r, n); }
    int Rate() const { return rate_; }
    float Correlation() const { return corr_.load(std::memory_order_relaxed); } // -1..1
    float Width() const { return width_.load(std::memory_order_relaxed); }      // side share 0..1
    float BalanceDb() const { return bal_.load(std::memory_order_relaxed); }    // + = right louder

private:
    SampleRing ring_;
    int rate_ = 48000;
    double cLR_ = 0, cLL_ = 0, cRR_ = 0, cM_ = 0, cS_ = 0;
    std::atomic<float> corr_{1}, width_{0}, bal_{0};
};

// Squash: three-band upward + downward compressor. Linkwitz-Riley crossovers (phase-coherent
// sum) split low / mid / high; in each band loud parts are compressed down above one threshold
// and quiet parts lifted up below another (lift capped, nothing below -80 dB). Depth mixes the
// result with the dry signal; Time scales all attack / release times. The view (fxbands) shows
// each band's level against the up / down zones and the gain it gets.
class Squash : public Effect {
public:
    enum { kDepth, kTime, kInGain, kOutGain, kUpward, kDownward, kLowGain, kMidGain, kHighGain, kLowXover, kHighXover };
    static constexpr float kDownThresh = -24, kUpThresh = -42; // dB, per band

    const char* TypeId() const override { return "squash"; }
    const char* Name() const override { return "Squash"; }
    const std::vector<ParamInfo>& Params() const override;
    void Prepare(int rate) override;
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;
    const char* ViewTag() const override { return "fxbands"; }

    // per band (0 low, 1 mid, 2 high), for the view
    float LevelDb(int b) const { return level_[b].load(std::memory_order_relaxed); }
    float GainDb(int b) const { return gainOut_[b].load(std::memory_order_relaxed); }

    struct Svf { // trapezoidal state-variable filter, Q 0.707 (one Butterworth 2nd-order section)
        float a1 = 0, a2 = 0, a3 = 0, k = 1.41421356f, ic1 = 0, ic2 = 0;
        void set(float fc, int rate);
        void run(float x, float& lp, float& hp);
    };

private:
    struct Lr4 { // Linkwitz-Riley 4th order: two Butterworth sections for each output
        Svf lp1, lp2, hp1, hp2;
        void set(float fc, int rate) { lp1.set(fc, rate); lp2.set(fc, rate); hp1.set(fc, rate); hp2.set(fc, rate); }
        void split(float x, float& lo, float& hi)
        {
            float l, h, d;
            lp1.run(x, l, d); lp2.run(l, lo, d);
            hp1.run(x, d, h); hp2.run(h, d, hi);
        }
    };
    int rate_ = 48000;
    Lr4 xLow_[2], xHigh_[2], allpass_[2]; // allpass_: the low band passes the high crossover's phase too
    float env_[3] = {0, 0, 0};           // detector level per band (amplitude)
    float gain_[3] = {0, 0, 0};          // applied gain per band, dB (smoothed)
    float fLow_ = -1, fHigh_ = -1;
    std::atomic<float> level_[3], gainOut_[3];
};

// FL-style peak controller: follows the level of the signal passing through and publishes a
// control value under its ID: Base + Volume * envelope (Invert: Base - Volume * envelope),
// clamped to 0..1. Peaks are taken instantly; Decay sets the fall time and Tension its curve
// (negative: falls fast then tails off, positive: holds then drops). Mute silences the output
// after the analysis (ghost trigger). Compressors pick it in their Sidechain dropdown.
class Sidechain : public Effect {
public:
    enum { kBase, kVolume, kTension, kDecay, kInvert, kMute, kId };

    ~Sidechain() override;
    const char* TypeId() const override { return "sidechain"; }
    const char* Name() const override { return "Sidechain"; }
    std::string DisplayName() const override { return "Sidechain #" + std::to_string(Id()); }
    const std::vector<ParamInfo>& Params() const override;
    void Prepare(int rate) override { rate_ = rate; peak_ = env_ = 0; phase_ = 0; }
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;

    int Id() const { return int(Get(kId)); }
    float Value() const { return value_.load(std::memory_order_relaxed); } // last published, for the UI

private:
    int rate_ = 48000;
    float peak_ = 0, env_ = 0, phase_ = 0; // phase: 1 at a peak, falls to 0 over Decay
    std::atomic<float> value_{0};
};

struct EffectType {
    const char* id;
    const char* name;
    const char* info; // one line, shown in the list
    std::unique_ptr<Effect> (*make)();
};
const std::vector<EffectType>& EffectTypes();
// Spectral Bender's convolution kernel across its 1024 bands, peak 1 (for its display).
void SpectralKernel(float widthBands, std::vector<float>& out);

std::unique_ptr<Effect> MakeEffect(const std::string& id); // nullptr if unknown; parameters at their defaults

} // namespace daw
