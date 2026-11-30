#pragma once
#include "ui/FxView.h"

namespace daw {

class GlitchFx;

// Glitch's grid (nanovg): a row per effect lane, a column per step (every 4th shaded), the step
// playing lit, the cells that fired on it bright. Click a cell to switch it, drag across to paint
// the same value. Buttons on top: Clear, Random.
class GlitchView : public FxView {
public:
    explicit GlitchView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    GlitchFx* target() const;
    bool cellAt(float x, float y, int& lane, int& step) const;
    int buttonAt(float x, float y) const;

    int chain_ = -1, index_ = -1;
    GlitchFx* fx_ = nullptr;
    std::string sig_;
    int hover_ = -1;
    float x0_ = 70, y0_ = 40, cw_ = 10, rh_ = 16;
    int steps_ = 16;
    int dragLane_ = -1;
    bool paint_ = false;
};

} // namespace daw
