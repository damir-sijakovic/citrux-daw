#pragma once
#include "ui/FxView.h"
#include <string>

namespace daw {

class ScaleFx;

// Scale's grid (nanovg): 12 x 12, the played pitch class left to right, the pitch class that plays
// bottom to top, both counted from the root; the mapping in orange, notes outside the scale
// darker, the last note outlined. Click or drag over cells: set the mapping (the scale becomes Custom).
class ScaleView : public FxView {
public:
    explicit ScaleView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    ScaleFx* target() const;
    bool cellAt(float x, float y, int& col, int& row) const;

    int chain_ = -1, index_ = -1;
    ScaleFx* fx_ = nullptr;
    std::string sig_;
    float x0_ = 0, y0_ = 0, cell_ = 10;
};

} // namespace daw
