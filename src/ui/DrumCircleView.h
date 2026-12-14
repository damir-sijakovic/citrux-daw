#pragma once
#include "ui/FxView.h"
#include <cstdint>

namespace daw {

class DrumCircle;

// Drum Circle view (nanovg): the top row has Steps 8 / 16 / 32, shift < >, Random and Clear.
// Under it is one button per ring with its note (the wheel or a vertical drag changes it, Shift: an
// octave). Then the circle: rings (the first outermost) by steps, clockwise from the top. Left click
// / drag marks or clears cells, right click accents them. The playhead sweeps round with the steps.
class DrumCircleView : public FxView {
public:
    explicit DrumCircleView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    DrumCircle* target() const;
    int topButtonAt(float x, float y) const;  // 0-2 steps, 3 <, 4 >, 5 random, 6 clear; -1 none
    int noteButtonAt(float x, float y) const; // the ring, -1 none
    bool cellAt(float x, float y, int& ring, int& step) const;
    void changeNote(int ring, int by);

    int chain_ = -1, index_ = -1;
    DrumCircle* fx_ = nullptr;
    float w_ = 0, cx_ = 0, cy_ = 0, R_ = 1;
    int paintValue_ = -1;          // a left drag sets cells to this (-1: not dragging)
    int noteDrag_ = -1;            // the ring whose note is being dragged
    float dragY_ = 0;
    int hoverRing_ = -1, hoverStep_ = -1, hoverNote_ = -1;
    uint64_t sig_ = 0;
};

} // namespace daw
