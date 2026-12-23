#pragma once
#include "ui/NvgView.h"
#include <string>
#include <vector>

namespace daw {

// Wavetable 2: a drawn table's 32 harmonic bars (attribute osc="0" / "1" / "2": oscillator A / B / C of the
// selected channel). Two sets: the first frame (Start) and the last (End); the table morphs from
// one to the other along Position. Drag across the bars to draw, right-click sets a bar to 0. The
// table is rebuilt a few times a second while drawing.
class Wt2BarsView : public NvgView {
public:
    explicit Wt2BarsView(const Rml::String& tag) : NvgView(tag) {}
    static int& EditSet(int osc) { static int s[3] = {0, 0, 0}; return s[osc < 0 || osc > 2 ? 0 : osc]; } // 0 Start, 1 End
    // the selected channel's drawn table of osc changed by f (both sets: [0] start, [1] end); false if it isn't drawn
    static bool Edit(int osc, void (*f)(std::vector<int>* sets, int editSet));

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    int osc() const;
    void paint(float x, float y, bool zero);
    std::string sig_, pending_; // pending_: a table id still to assign (drawing)
    std::vector<int> sets_[2];  // what is drawn (from the table id, or the strokes not yet assigned)
    double sinceApply_ = 0;
    bool painting_ = false;
};

} // namespace daw
