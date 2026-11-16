#pragma once
// Limiter: a lookahead brickwall limiter (our own design).
//   Threshold (where limiting starts), Output (the ceiling), Maximize (on: the input is raised by
//   Output - Threshold so input peaks over Threshold land on Output: lowering Threshold makes it
//   louder; off: the peaks are held at the lower of Threshold and Output), Release with Auto (program dependent),
//   Lookahead 1.5 / 3 / 6 ms, Mode Standard / Soft Clip / True Peak, stereo Link, Routing L/R or
//   M/S. The gain each sample needs is held over the lookahead window, released, then averaged
//   over the window, so it is fully down when the peak arrives; a last stage holds the ceiling.
//   Latency: the lookahead (no delay compensation).
#include "audio/Effects.h"
#include <atomic>
#include <vector>

namespace daw {

class Limiter : public Effect {
public:
    enum { kThreshold, kOutput, kMaximize, kRelease, kAuto, kLookahead, kMode, kLink, kRouting, kCount };
    enum Mode { Standard, SoftClip, TruePeak };

    const char* TypeId() const override { return "limiter"; }
    const char* Name() const override { return "Limiter"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    const char* ViewTag() const override { return "fxlimiter"; }
    void Prepare(int rate) override;
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;

    // meters for the view (the audio thread writes, with a fall-back): linear peaks; dB reduction (<= 0)
    std::atomic<float> inPeak[2] = {0.f, 0.f}, outPeak[2] = {0.f, 0.f}, reduction{0.f};

    static constexpr int kMaxWindow = 2048; // 6 ms up to ~340 kHz
    static constexpr int kDetect = 8;       // detection delay (True Peak looks 8 samples ahead)

private:
    void reset(int window);

    float rate_ = 48000;
    int n_ = 0;                        // the window (lookahead) in samples
    float delay_[2][kMaxWindow + kDetect] = {}; // the audio, delayed by n_ + kDetect
    float env_[2][kMaxWindow] = {};    // the released gain, for the average
    double sum_[2] = {0, 0};           // running sum of env_ over the window
    // sliding minimum of the needed gain over the window (a monotonic queue per channel)
    float qv_[2][kMaxWindow] = {};
    int qi_[2][kMaxWindow] = {};
    int qh_[2] = {0, 0}, qt_[2] = {0, 0};
    int pos_ = 0, t_ = 0;
    float rel_[2] = {1, 1};            // released gain
    float hist_[2][32] = {};           // the last 16 input samples, written twice (a ring read as a straight run)
    int hpos_ = 0, dpos_ = 0;
    float limitSec_ = 0;               // auto release: how long limiting has gone on
    float blockRed_ = 0;
    int lastWindowChoice_ = -1;
};

std::unique_ptr<Effect> MakeLimiter();

} // namespace daw
