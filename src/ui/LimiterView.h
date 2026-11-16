#pragma once
#include "ui/FxView.h"
#include <string>

namespace daw {

class Limiter;

// Limiter meters (nanovg): Input L/R with the Threshold arrow, the orange gain-reduction meter with
// its value, Output L/R with the ceiling line. Drag in the Input meters: Threshold; in the Output
// meters: Output; double-click there: back to the default.
class LimiterView : public FxView {
public:
    explicit LimiterView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    Limiter* target() const;
    float yOf(float db) const;  // dB (0 .. -kRange) -> view y
    float dbAt(float y) const;
    int zoneAt(float x) const;  // 0 input, 1 output, -1 neither

    int chain_ = -1, index_ = -1;
    Limiter* fx_ = nullptr;
    int drag_ = -1; // the zone being dragged
    std::string sig_;
    float w_ = 0, h_ = 0;
    float inX_ = 0, inW_ = 0, grX_ = 0, grW_ = 0, outX_ = 0, outW_ = 0; // layout from the last Draw
};

} // namespace daw
