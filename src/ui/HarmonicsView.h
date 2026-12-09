#pragma once
#include "ui/NvgView.h"
#include <string>

namespace daw {

// The Additive instrument's 16 partials as bars (the selected channel's): drag across them to draw
// their levels, right-click a bar to turn it off. Partial n sits n x above the note (Stretch moves it).
class HarmonicsView : public NvgView {
public:
    explicit HarmonicsView(const Rml::String& tag) : NvgView(tag) {}

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    void paint(float x, float y); // the bar under x to the level at y
    std::string sig_;
    bool painting_ = false;
};

} // namespace daw
