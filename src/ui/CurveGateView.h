#pragma once
#include "ui/FxView.h"
#include <string>

namespace daw {

class CurveGate;

// Curve Gate editor (nanovg): the volume curve over one cycle with a grid (16ths of the cycle),
// its points and a playhead.
//   drag a point: move it (snaps to 1/32 of the cycle; Shift: free)   click empty: add a point
//   right-click a point: delete it   wheel over a segment: bend it   double-click a point: straight
class CurveGateView : public FxView {
public:
    explicit CurveGateView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    CurveGate* target() const;
    float px(float x) const; // curve x (0..1) -> view x
    float py(float y) const; // curve y (0..1) -> view y
    int pointAt(float x, float y) const; // index in the sorted list, -1 = none

    int chain_ = -1, index_ = -1;
    CurveGate* fx_ = nullptr;
    int drag_ = -1, hover_ = -1;
    std::string sig_;
    float w_ = 0, h_ = 0;
};

} // namespace daw
