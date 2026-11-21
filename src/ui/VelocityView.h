#pragma once
#include "ui/FxView.h"
#include <string>

namespace daw {

class VelocityFx;

// Velocity's curve: incoming velocity left to right, outgoing bottom to top (1..127); the input
// outside Lowest / Range shaded, Random as a grey band around the curve, a light that flashes
// when Gate drops a note.
class VelocityView : public FxView {
public:
    explicit VelocityView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;

private:
    VelocityFx* target() const;
    int chain_ = -1, index_ = -1;
    VelocityFx* fx_ = nullptr;
    std::string sig_;
};

} // namespace daw
