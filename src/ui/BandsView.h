#pragma once
#include "ui/FxView.h"

namespace daw {

class Squash;

// Band meters of a Squash effect (nanovg): one row per band (high, mid, low) with the input
// level against the lift zone (below the upward threshold) and the squash zone (above the
// downward threshold), a marker where the output lands, and the gain applied.
class BandsView : public FxView {
public:
    explicit BandsView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;

private:
    Squash* target() const;
    int chain_ = -1, index_ = -1;
    Squash* fx_ = nullptr;
    float shown_[3] = {-120, -120, -120}; // input level with a meter fall
};

} // namespace daw
