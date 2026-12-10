#pragma once
#include "ui/FxView.h"

namespace daw {

class MultibandComp;

// Multiband Compressor view (nanovg): a column per band (Low .. High): its input level, threshold
// (the yellow line: drag up / down on the column to move it; Shift: fine), gain reduction (red,
// from the top) with its value, the band's frequency range, and S (solo) / B (bypass) boxes.
class MultibandView : public FxView {
public:
    explicit MultibandView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    MultibandComp* target() const;
    int columnAt(float x) const;

    int chain_ = -1, index_ = -1;
    MultibandComp* fx_ = nullptr;
    float w_ = 0, h_ = 0;
    int drag_ = -1;
    float dragY_ = 0, dragTh_ = 0;
};

} // namespace daw
