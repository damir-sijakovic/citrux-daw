#pragma once
#include "ui/NvgView.h"
#include <algorithm>
#include <string>

namespace daw {

// Automation editor (the Automation window): the selected lane over the song's bars, the other
// lanes faint, the playhead. Click empty space: a point (snapped to the playlist snap; Shift:
// free); drag a point; right-click a point: delete it; wheel or the scrollbar: scroll; Ctrl+wheel: zoom.
class AutomationView : public NvgView {
public:
    explicit AutomationView(const Rml::String& tag) : NvgView(tag) {}

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    static constexpr float kRulerH = 18, kPad = 6, kScrollH = 10;
    float xOf(double beat) const { return float(beat * ppb_) - scrollX_; }
    double beatAt(float x) const { return std::max(0.0, double(x + scrollX_) / ppb_); }
    float yOf(float v) const { return kRulerH + kPad + (1 - v) * (h_ - kRulerH - 2 * kPad - kScrollH); }
    float contentW() const;  // the song (and every lane's last point) plus 8 bars, in px
    void clampScroll();
    float valueAt(float y) const;
    int pointAt(float x, float y) const; // index in the selected lane, -1 = none

    float ppb_ = 12, scrollX_ = 0, w_ = 0, h_ = 0;
    int drag_ = -1, hover_ = -1;
    bool scrolling_ = false;  // dragging the scrollbar
    float scrollM0_ = 0, scroll0_ = 0;
    float hoverX_ = -1, hoverY_ = -1;
    std::string sig_;
};

} // namespace daw
