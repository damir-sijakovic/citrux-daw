#pragma once
#include "ui/FxView.h"
#include <complex>
#include <deque>
#include <vector>

namespace daw {

class Stereoscope;

// Display of a Stereoscope effect, drawn with nanovg:
//   Goniometer - Lissajous trace (mono vertical, wide = spread, out of phase = horizontal)
//   Polar      - every sample as a dot at its stereo angle and level
//   Panorama   - per frequency band: pan position (x), level (dot size), phase (colour, red =
//                out of phase) and spread (line length)
// plus correlation and balance bars along the bottom.
class StereoView : public FxView {
public:
    explicit StereoView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;

private:
    Stereoscope* target() const;
    void drawGoniometer(NVGcontext* vg, float x, float y, float w, float h, float persistence);
    void drawPolar(NVGcontext* vg, float x, float y, float w, float h);
    void drawPanorama(NVGcontext* vg, float x, float y, float w, float h, int rate);
    void drawMeters(NVGcontext* vg, float x, float y, float w, float h, const Stereoscope& s);

    int chain_ = -1, index_ = -1;
    Stereoscope* fx_ = nullptr;
    std::vector<float> l_, r_;
    float scale_ = 1;
    std::deque<std::vector<float>> trails_;         // goniometer: previous traces (x, y pairs)
    std::vector<std::complex<float>> fl_, fr_;      // panorama FFT buffers
    std::vector<float> window_, bandPan_, bandLevel_, bandCorr_;
};

} // namespace daw
