#pragma once
#include "ui/FxView.h"
#include <vector>

namespace daw {

class Oscilloscope;

// Display of an Oscilloscope effect, drawn with nanovg. Pitch sync detects the period with YIN
// (on the UI thread) and starts each frame at the steepest rising zero crossing of a cycle, so a
// held note stands still even when it has strong harmonics.
class ScopeView : public FxView {
public:
    explicit ScopeView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;

private:
    Oscilloscope* target() const;
    float detectPeriod(const std::vector<float>& x, int rate); // samples, 0 = none

    int chain_ = -1, index_ = -1;
    Oscilloscope* fx_ = nullptr;
    std::vector<float> l_, r_, sig_[2], yinD_;
    float period_ = 0; // smoothed detected period
    float scale_ = 1;  // auto gain
};

} // namespace daw
