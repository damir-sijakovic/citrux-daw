#pragma once
#include "ui/NvgView.h"
#include <memory>
#include <vector>

namespace daw {

struct SampleData;

// Waveform of the selected channel's sample (Instrument window), drawn with nanovg; with the attribute
// `clip`, of the Audio Clips window's selected clip. The parts trimmed off by Start / End are shaded;
// drag the markers to change them.
class SampleView : public NvgView {
public:
    explicit SampleView(const Rml::String& tag) : NvgView(tag) {}

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    int channel() const; // whose sample
    std::shared_ptr<const SampleData> shown_; // sample the envelope was built for
    int builtW_ = 0;
    std::vector<float> lo_, hi_;              // min/max per pixel column
    std::string sig_;
    enum class Drag { None, Start, End } drag_ = Drag::None;
};

} // namespace daw
