#pragma once
#include "ui/FxView.h"
#include <string>

namespace daw {

class Convolution;

// Convolution view (nanovg): the impulse response's shape (one or two channels), its name and
// length, and a LOAD SAMPLE button (a file dialog: the sample becomes the IR, Source "Sample file").
class ConvolutionView : public FxView {
public:
    explicit ConvolutionView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    Convolution* target() const;
    bool overButton(float x, float y) const;

    int chain_ = -1, index_ = -1;
    Convolution* fx_ = nullptr;
    std::string sig_;
    float w_ = 0, h_ = 0;
    bool hot_ = false;
};

} // namespace daw
