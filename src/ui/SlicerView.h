#pragma once
#include "ui/NvgView.h"
#include <memory>
#include <string>
#include <vector>

namespace daw {

struct SliceSet;

// The Slicer's loop (Instrument window): waveform, a red line at every slice, the selected slice
// highlighted, playing slices lit. Click a slice: select it and hear it (until the button is up).
class SlicerView : public NvgView {
public:
    explicit SlicerView(const Rml::String& tag) : NvgView(tag) {}

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    std::shared_ptr<const SliceSet> shown_;
    int builtW_ = 0;
    std::vector<float> lo_, hi_;
    std::string sig_;
    int playingKey_ = -1, playingCh_ = -1; // auditioned from a click
};

} // namespace daw
