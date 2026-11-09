#pragma once
#include "ui/NvgView.h"

namespace daw {

// Small vector icon: <icon kind="play"/>. Lights green when its parent has class "on".
class IconView : public NvgView {
public:
    explicit IconView(const Rml::String& tag) : NvgView(tag) {}

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;

private:
    int lastOn_ = -1;
};

} // namespace daw
