#pragma once
#include "ui/FxView.h"
#include <string>

namespace daw {

class Effect;

// The Steps modulator's values (nanovg): a bar per step (8 / 16), the step playing lit. Click or
// drag across the bars to draw them; right-click sets a bar to 0.
class StepsView : public FxView {
public:
    explicit StepsView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    Effect* target() const;
    void drawAt(float x, float y, bool zero);

    int chain_ = -1, index_ = -1;
    Effect* fx_ = nullptr;
    std::string sig_;
    float w_ = 0, h_ = 0;
    bool dragging_ = false, zero_ = false;
};

} // namespace daw
