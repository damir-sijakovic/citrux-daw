#pragma once
// Insert effects. Every rack channel has a chain of effects that runs on the channel's
// stereo signal before its mixer strip (fader / pan).
//
// Threads: the UI creates an effect (Prepare allocates its buffers) and the engine inserts
// it under its lock; the audio thread only calls Process. Parameters are atomics, written
// by the UI and read by the audio thread once per block.
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace daw {

struct ParamInfo {
    enum class Kind { Linear, Log, Choice, Toggle };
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
};

class Effect {
public:
    static constexpr int kMaxParams = 16;
    virtual ~Effect() = default;

    virtual const char* TypeId() const = 0; // stable id, used in the session file
    virtual const char* Name() const = 0;
    virtual const std::vector<ParamInfo>& Params() const = 0;

    virtual void Prepare(int rate) = 0;                                    // UI thread, may allocate
    virtual void Process(float* lr, int frames, const FxContext& ctx) = 0; // audio thread, interleaved stereo, in place

    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v);    // clamped to the parameter range
    void ResetParams();          // all parameters to their defaults
    virtual std::string Status() const { return {}; } // live readout for the UI (e.g. gain reduction)

    std::atomic<bool> bypass{false};

protected:
    std::atomic<float> p_[kMaxParams];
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
