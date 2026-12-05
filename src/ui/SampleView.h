#pragma once
#include "ui/NvgView.h"
#include <memory>
#include <vector>

namespace daw {

struct SampleData;

// Waveform of the selected channel's sample (Instrument window), drawn with nanovg: the parts trimmed
// off by Start / End shaded; a drag selects a range (the ☰ menu's Fade In / Fade Out / Normalize /
// Delete selection work on it), Shift + left-click puts Start there, Shift + right-click End.
// With the attribute `clip`: the Audio Clips window's selected clip (its own range; there Shift +
// right-click is Start, Shift + left-click End). With `grain`: the
// Granular channel's sample, its Position (a click / drag sets it), Spray area and the grains now.
class SampleView : public NvgView {
public:
    explicit SampleView(const Rml::String& tag) : NvgView(tag) {}

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    int channel() const; // whose sample
    float& rangeA() const; // the selected range (AppState: the clip's or the Sampler's)
    float& rangeB() const;
    std::shared_ptr<const SampleData> sample() const; // (with `grain`: the Granular's)
    std::shared_ptr<const SampleData> shown_; // sample the envelope was built for
    int builtW_ = 0;
    std::vector<float> lo_, hi_;              // min/max per pixel column
    std::string sig_;
    enum class Drag { None, Range } drag_ = Drag::None;
    float range0_ = 0;
    int rangeCh_ = -1; // the clip the range belongs to
};

} // namespace daw
