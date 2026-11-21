#pragma once
#include "ui/FxView.h"
#include <string>
#include <vector>

namespace daw {

class PatternFx;

// Pattern's grid (nanovg), like a bass-line sheet: 16 steps across (8 when the view is narrow;
// 32 steps: more pages), rows Note, Octave, Accent, Slide, Time; every 4th step shaded, the step
// playing lit. Buttons on top (a second row when narrow): the pages, Clear, Random, shift < >.
//   Note: drag up / down or the wheel; Octave and Time: click cycles (right-click: backwards);
//   Accent and Slide: click toggles, dragging across paints the same value.
class PatternView : public FxView {
public:
    explicit PatternView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    enum Row { kRowNote, kRowOct, kRowAccent, kRowSlide, kRowTime, kRows };
    PatternFx* target() const;
    bool cellAt(float x, float y, int& step, int& row) const; // step 0..31 (with the page)
    int buttonAt(float x, float y) const;                    // -1: none
    void layout(float w, int length);                        // the buttons and the steps per page

    enum { kBtnClear = 100, kBtnRandom, kBtnLeft, kBtnRight }; // page buttons: 0..3
    struct Btn { float x, y, w, h; int id; std::string label; };
    std::vector<Btn> btns_;
    int perPage_ = 16;
    int chain_ = -1, index_ = -1;
    PatternFx* fx_ = nullptr;
    std::string sig_;
    int page_ = 0, hover_ = -1;
    // layout (from the last Draw)
    float w_ = 0, x0_ = 0, y0_ = 0, cw_ = 10, rh_ = 10, barH_ = 20;
    // a drag in progress
    int dragRow_ = -1, dragStep_ = -1, dragNote_ = 0;
    float dragY_ = 0;
    bool paint_ = false; // Accent / Slide: the value being painted
};

} // namespace daw
