#pragma once
#include "ui/NvgView.h"
#include <memory>
#include <string>

namespace daw {

struct Wavetable;

// The frames of one wavetable oscillator of the selected channel (attribute osc="0" / "1"),
// drawn as a 3D stack with nanovg; the frame at the oscillator's position is highlighted.
class WavetableView : public NvgView {
public:
    explicit WavetableView(const Rml::String& tag) : NvgView(tag) {}

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;

private:
    std::string sig_;
    std::shared_ptr<const Wavetable> table_;
};

} // namespace daw
