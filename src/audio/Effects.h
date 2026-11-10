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
    enum class Kind { Linear, Log, Choice, Toggle, Hidden, SidechainRef };
    const char* name;
    Kind kind;
    float min, max, def;
    const char* unit = "";             // shown after the value ("ms", "%", "Hz")
    std::vector<const char*> choices{}; // Choice: one label per value 0..n-1
    int disabledBy = -1;               // greyed out while that parameter is not 0
};

// Value <-> slider position 0..1 (log parameters map exponentially).
float ParamToNorm(const ParamInfo& p, float v);
float ParamFromNorm(const ParamInfo& p, float n);
std::string FormatParam(const ParamInfo& p, float v);

struct FxContext {
    int rate = 48000;
    double bpm = 120;
    uint64_t block = 0; // audio block counter (sidechain values carry the block they were made in)
};

// Sidechain bus: every Sidechain effect publishes its control value under its ID once per block;
// a Compressor (or anything else) reads it. A value older than two blocks counts as absent, so a
// removed, bypassed or missing Sidechain simply switches the reader off.
constexpr int kMaxSidechainId = 255;
void SidechainPublish(int id, float value, uint64_t block);
bool SidechainRead(int id, uint64_t block, float& value);

class Effect {
public:
    static constexpr int kMaxParams = 16;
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
    virtual const char* ViewTag() const { return nullptr; } // element tag of a custom view in the Effects window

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
std::unique_ptr<Effect> MakeEffect(const std::string& id); // nullptr if unknown; parameters at their defaults

} // namespace daw
