#pragma once
#include "ui/NvgView.h"
#include <complex>
#include <vector>

namespace daw {

class Analyzer;

// Display of an Analyzer effect (in the Effects window): spectrum or sonogram, drawn with
// nanovg. The FFT runs here on the UI thread from the effect's sample ring buffer.
// Click: reset the peak hold.
class AnalyzerView : public NvgView {
public:
    explicit AnalyzerView(const Rml::String& tag) : NvgView(tag) {}
    ~AnalyzerView() override;

    void SetTarget(int chain, int index); // chain: channel or kMasterFx

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    Analyzer* target() const;   // nullptr if the effect is gone
    void analyze(Analyzer& a, int columns, float w); // -> level_ / peak_ (dB per column)
    void drawGrid(NVGcontext* vg, float w, float h, float lo, float hi);
    void drawSonogram(NVGcontext* vg, float w, float h, float lo, float hi);

    int chain_ = -1, index_ = -1;
    Analyzer* fx_ = nullptr;
    double dt_ = 0;

    std::vector<float> l_, r_, window_;
    std::vector<std::complex<float>> fft_;
    std::vector<float> power_[2];        // per bin, per curve
    std::vector<float> level_[2], peak_[2]; // per column, dB (shown values with ballistics)
    int curves_ = 1;
    bool resetPeak_ = true;

    NVGcontext* vg_ = nullptr;
    int image_ = 0, imgW_ = 0, imgH_ = 0;
    std::vector<unsigned char> pixels_;
};

} // namespace daw
