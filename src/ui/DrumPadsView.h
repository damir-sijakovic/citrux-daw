#pragma once
#include "ui/NvgView.h"
#include <algorithm>
#include <string>
#include <vector>

namespace daw {

struct SampleData;

// The Drum Sampler's face (nanovg): the selected pad's waveform on top, the 16 pads below (4 x 4,
// pad 1 top left). A click selects a pad and plays it (as long as the button is held: one-shot
// anyway); the selected pad has a red frame, a pad lights while it plays. Samples dropped from
// the browser land on the pad under the mouse (BrowserPanel asks PadAtWindow).
class DrumPadsView : public NvgView {
public:
    explicit DrumPadsView(const Rml::String& tag) : NvgView(tag) {}
    // the pad under a window position (-1: none); the view under it, if any
    static int PadAtWindow(Rml::Element* target, float wx, float wy);

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    int padAt(float x, float y) const;
    float waveH(float h) const { return std::max(40.f, h * .26f); }

    std::string sig_;
    int held_ = -1; // the key a mousedown plays
    float w_ = 0, h_ = 0;
    // the waveform's peaks (per pixel column), for one sample and width
    const SampleData* peaksOf_ = nullptr;
    int peaksW_ = 0;
    std::vector<float> lo_, hi_;
};

} // namespace daw
