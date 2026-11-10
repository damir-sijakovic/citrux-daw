#pragma once
#include "ui/FxView.h"

namespace daw {

class Effect;

// Graphic EQ display (nanovg): one vertical slider per band with the frequency on top, guide
// lines at +12 / +6 / 0 / -6 / -12 dB. Drag a knob (or click anywhere on its track), wheel for
// 0.5 dB steps, double-click resets the band to 0 dB.
class GeqView : public FxView {
public:
    explicit GeqView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    Effect* target() const;
    int bandAt(float x) const;       // -1 outside the tracks
    float valueAt(float y) const;    // dB
    float columnX(int b) const;      // centre of a band's track

    int chain_ = -1, index_ = -1;
    Effect* fx_ = nullptr;
    int drag_ = -1, hover_ = -1;
    std::string sig_;
    float w_ = 0, h_ = 0;
};

} // namespace daw
