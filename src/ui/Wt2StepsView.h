#pragma once
#include "ui/NvgView.h"
#include <string>

namespace daw {

// Wavetable 2's stepper: its 16 steps (-100..100 %, the selected channel's) as bars up and down from
// the middle line; the steps past Stepper steps are dimmed. Drag across to draw, right-click a step to 0.
class Wt2StepsView : public NvgView {
public:
    explicit Wt2StepsView(const Rml::String& tag) : NvgView(tag) {}

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    void paint(float x, float y, bool zero);
    std::string sig_;
    bool painting_ = false;
};

} // namespace daw
