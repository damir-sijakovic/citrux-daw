#pragma once
#include "ui/FxView.h"
#include <string>
#include <vector>

namespace daw {

class Effect;

// Spectral Bender display (nanovg): the "spectral convolution matrix", the kernel drawn across
// the 1024 bands (Width bands wide), its height by Depth, a dip for negative Depth (sharpening).
class SpectralView : public FxView {
public:
    explicit SpectralView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;

private:
    Effect* target() const;
    int chain_ = -1, index_ = -1;
    Effect* fx_ = nullptr;
    std::string sig_;
    std::vector<float> kernel_;
};

} // namespace daw
