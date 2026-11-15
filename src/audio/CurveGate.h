#pragma once
// Curve Gate: the volume follows a drawn curve that loops in time with the song (gates,
// stutters, sidechain-style pumping without a sidechain). Up to 32 points; each point's Bend
// shapes the segment after it; the last segment runs into the first point of the next cycle.
//   Speed (1/16 .. 4 bars, or Free with Rate in Hz), Depth, Smooth (no clicks at hard steps),
//   Offset (shift the curve in time), Mix. While the song plays the curve follows the song
//   position; when stopped it keeps running at the tempo.
#include "audio/Effects.h"
#include <atomic>

namespace daw {

class CurveGate : public Effect {
public:
    enum { kSpeed, kRate, kDepth, kSmooth, kOffset, kMix, kCountParam, kFirstPoint };
    static constexpr int kMaxPoints = 32;
    static int X(int p) { return kFirstPoint + 3 * p; }
    static int Y(int p) { return kFirstPoint + 3 * p + 1; }
    static int Bend(int p) { return kFirstPoint + 3 * p + 2; }

    struct Point { float x, y, bend; };
    // the curve's value at phase 0..1 (points sorted by x, n >= 1)
    static float Eval(const Point* pts, int n, float phase);
    int Points(Point* out) const; // the active points, sorted by x

    const char* TypeId() const override { return "curvegate"; }
    const char* Name() const override { return "Curve Gate"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    const char* ViewTag() const override { return "fxcurvegate"; }
    void Prepare(int rate) override;
    void Process(float* lr, int frames, const FxContext& ctx) override;
    std::string Status() const override;

    std::atomic<float> shownPhase{-1}; // for the view's playhead (audio thread writes)

private:
    float rate_ = 48000;
    double phase_ = 0;
    float gain_ = 1;
};

std::unique_ptr<Effect> MakeCurveGate();

} // namespace daw
