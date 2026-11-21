#pragma once
#include "ui/FxView.h"
#include <string>

namespace daw {

class PitchFx;

// Pitch's view: the transposition, big, between - and + (they step it by Step width); the wheel
// over it: +-1.
class PitchView : public FxView {
public:
    explicit PitchView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    PitchFx* target() const;
    int chain_ = -1, index_ = -1;
    PitchFx* fx_ = nullptr;
    std::string sig_;
    float w_ = 0, h_ = 0;
    int hover_ = 0; // -1 the minus button, 1 the plus button
};

} // namespace daw
