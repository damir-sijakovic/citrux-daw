#pragma once
#include "audio/StepSeqFx.h"
#include "ui/FxView.h"
#include <cstdint>

namespace daw {

// Step Sequencer view (nanovg): a row per lane, the lowest at the bottom: Key, Rate, Steps (drag up /
// down or the wheel; double-click: the default), the steps (click: on / off, right-click: soft;
// dragging paints), Velocity and Swing (drag / wheel / double-click), then rotate left / right,
// Flip (reverse), the dice (random steps) and Clear (no steps).
class StepSeqView : public FxView {
public:
    explicit StepSeqView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    enum Field { kKey, kRate, kSteps, kGrid, kVel, kSwing, kLeft, kRight, kFlip, kDice, kClear, kFields };
    struct Hit { int row = -1, field = -1, step = -1; };
    struct Geo { float x[kFields], w[kFields], rowH, lineH, cell, top; int line[kFields]; bool two; }; // two: two lines a lane
    Geo geo() const;
    Hit hitAt(float x, float y) const;
    StepSeqFx* target() const;
    void edit(int row, int field, float amount); // a value moved by amount (units of the field)
    void press(int row, int field);              // a button

    int chain_ = -1, index_ = -1;
    StepSeqFx* fx_ = nullptr;
    float w_ = 0, h_ = 0;
    bool two_ = false; // the layout now: two lines a lane (taller)
    uint64_t sig_ = 0;
    // a drag: painting steps (paint_ >= 0) or moving a value
    int dragRow_ = -1, dragField_ = -1, paint_ = -1;
    float dragY_ = 0, dragAcc_ = 0;
    uint32_t seed_ = 0x9E3779B9u;
};

} // namespace daw
