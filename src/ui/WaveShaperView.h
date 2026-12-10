#pragma once
#include "ui/FxView.h"
#include <string>

namespace daw {

class WaveShaper;

// Waveshaper editor (nanovg): the transfer curve (IN along the bottom, OUT up the side) on a grid,
// its points and the input's level (where the sound reaches on the curve now).
//   drag a point: move it (snaps to a 1/32 grid; Shift: free; the end points move only up / down)
//   click empty: add a point   right-click a point: delete it (not the ends)
//   wheel over a segment: bend it   double-click a point: its segment straight again
class WaveShaperView : public FxView {
public:
    explicit WaveShaperView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    WaveShaper* target() const;
    float px(float x) const; // curve x (0..1) -> view x
    float py(float y) const; // curve y (0..1) -> view y
    int pointAt(float x, float y) const; // index in the sorted list, -1 = none

    int chain_ = -1, index_ = -1;
    WaveShaper* fx_ = nullptr;
    int drag_ = -1, hover_ = -1;
    std::string sig_;
    float w_ = 0, h_ = 0;
};

} // namespace daw
