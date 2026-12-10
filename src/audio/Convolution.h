#pragma once
// Convolution: the sound played through a recorded space (or speaker, telephone...): every sample
// of the input starts a copy of an impulse response (IR), a short recording of that space's echo
// to a click. Any sample can be the IR (a reverb tail, a cabinet, a drum hit, a vocal: creative
// smears), or one of the built-in ones: rooms, halls, a plate, a cathedral, a cabinet, a telephone.
//   Mix, Gain (the wet level; IRs are evened out to the same loudness), Pre-delay, Length (the IR
//   cut shorter, faded), Low cut / High cut (on the wet), Width, Reverse (the IR backwards: swells).
// No delay: the IR's first 512 samples run directly, the rest in FFT blocks of 512 (uniformly
// partitioned overlap-save) that are due exactly when they are needed. Up to 8 s of IR.
// A new IR (file, Source, Length, Reverse) is built on the effect's own thread and swapped in
// at the start of a block; the audio thread never loads, allocates or frees.
#include "audio/Effects.h"
#include "audio/SpectralFft.h"
#include <atomic>
#include <complex>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace daw {

class Convolution : public Effect {
public:
    enum { kSource, kMix, kGain, kPreDelay, kLength, kLowCut, kHighCut, kWidth, kReverse, kCount };
    enum { kSourceFile = 0 };
    static constexpr int kPeaks = 400; // the view's waveform columns

    Convolution();
    ~Convolution() override;
    const char* TypeId() const override { return "convolution"; }
    const char* Name() const override { return "Convolution"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    const char* ViewTag() const override { return "fxconvolution"; }
    void Prepare(int rate) override;
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;
    bool UsesFile() const override { return true; }
    std::string FilePath() const override;
    void SetFilePath(const std::string& path) override;

    // for the view (UI thread): the IR's shape (peaks per column, 0..1; 1 or 2 channels), its name,
    // length (s) and the last load error
    struct Shape { std::vector<float> peaks[2]; int channels = 0; std::string name, error; float seconds = 0; };
    Shape GetShape() const;

private:
    static constexpr int kB = 512, kN = 2 * kB, kBins = kB + 1;
    struct Kernel; // the IR made ready for the audio thread, with its running state
    void worker();
    std::unique_ptr<Kernel> build(int source, const std::string& path, float lengthPct, bool reverse, int rate, Shape& shape);

    std::atomic<int> rate_{48000};
    std::unique_ptr<Kernel> cur_;     // audio thread
    std::unique_ptr<Kernel> pending_; // the worker's newest (or, after a swap, the old one to free)
    std::atomic<bool> pendingReady_{false};
    mutable std::mutex swapM_, pathM_, shapeM_;
    std::string path_;
    std::atomic<int> pathRev_{0};
    Shape shape_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    // runtime (audio thread): the pre-delay line, the wet filters
    std::vector<float> pre_[2];
    int prePos_ = 0;
    float lc_[2][4] = {}, hc_[2][4] = {}; // biquad states (x1, x2, y1, y2)
};

std::unique_ptr<Effect> MakeConvolution();

} // namespace daw
