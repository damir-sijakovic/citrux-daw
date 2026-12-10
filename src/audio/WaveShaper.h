#pragma once
// Waveshaper: distortion by a drawn transfer curve: every sample's level (IN, along the bottom)
// is replaced by the curve's value (OUT, up the side). A straight diagonal leaves the sound as it
// is; an S bend saturates softly, a flat top clips, folds and steps fold and crush.
//   Mode Unipolar: the curve is the positive half (0..1), the negative half its mirror (symmetric:
//   odd harmonics, tube / tape-like). Bipolar: the curve spans -1..+1 (left to right), the halves
//   may differ (even harmonics too, warmer, "transistor").
//   Pre: drive into the curve; Post: the level after; Mix; Oversample (Off, 2x, 4x: the curve
//   runs at a higher rate, far less aliasing; 16 samples of delay, the dry part delayed to match);
//   Center: removes the DC offset an uneven curve leaves.
// The curve: up to 32 points (the first at IN 0, the last at IN 1, both fixed in x), each point's
// Bend shapes the segment after it.
#include "audio/Effects.h"
#include <atomic>
#include <vector>

namespace daw {

class WaveShaper : public Effect {
public:
    enum { kMode, kPre, kPost, kMix, kOversample, kCenter, kCountParam, kFirstPoint };
    static constexpr int kMaxPoints = 32;
    static int X(int p) { return kFirstPoint + 3 * p; }
    static int Y(int p) { return kFirstPoint + 3 * p + 1; }
    static int Bend(int p) { return kFirstPoint + 3 * p + 2; }

    struct Point { float x, y, bend; };
    // the curve's value at x 0..1 (points sorted by x, n >= 1); outside the points: the end values
    static float Eval(const Point* pts, int n, float x);
    int Points(Point* out) const; // the active points, sorted by x

    const char* TypeId() const override { return "waveshaper"; }
    const char* Name() const override { return "Waveshaper"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    const char* ViewTag() const override { return "fxwaveshaper"; }
    void Prepare(int rate) override;
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;

    std::atomic<float> shownIn{0}; // the input's recent peak after Pre (0..1+), for the view

private:
    static constexpr int kTable = 4096;
    void rebuild(); // the curve into table_ (when the points or the mode changed)
    float shape(float x) const;
    void setOversample(int factor);

    int rate_ = 48000;
    std::vector<float> table_ = std::vector<float>(kTable + 1, 0.f);
    double sig_ = -1; // the curve's parameters when table_ was made
    bool bipolar_ = false;
    // oversampling: windowed-sinc FIR (16 taps per phase + 1), up and down
    int factor_ = 1;
    std::vector<float> fir_;
    std::vector<float> histIn_[2], histOut_[2];
    int posIn_[2] = {}, posOut_[2] = {};
    std::vector<float> dry_[2];
    int dryPos_ = 0;
    float dcX_[2] = {}, dcY_[2] = {};
    float peak_ = 0;
};

std::unique_ptr<Effect> MakeWaveShaper();

} // namespace daw
