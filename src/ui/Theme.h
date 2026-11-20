#pragma once
// Skale-derived palette and drawing helpers for nanovg views.
// Colors sampled from skale.sks (Colors/*.tga) and the BGrounds panels.
#include "Song.h"
#include "ui/ColorScheme.h"
#include "ui/Nvg.h"
#include <cstdint>

namespace daw::theme {

// every color the views draw goes through the color scheme (Settings > Colors)
inline NVGcolor rgb(int r, int g, int b, int a = 255)
{
    MapColor(r, g, b);
    return nvgRGBA(uint8_t(r), uint8_t(g), uint8_t(b), uint8_t(a));
}
inline NVGcolor col(Color c, int a = 255) { return rgb(c.r, c.g, c.b, a); }

inline const NVGcolor metal()    { return rgb(75, 91, 96); }
inline const NVGcolor metalLo()  { return rgb(54, 67, 73); }
inline const NVGcolor screen()   { return rgb(18, 21, 23); }
inline const NVGcolor grid()     { return rgb(30, 40, 35); }
inline const NVGcolor gridBar()  { return rgb(58, 77, 64); }
inline const NVGcolor text()     { return rgb(255, 255, 255); }
inline const NVGcolor text2()    { return rgb(217, 217, 217); }
inline const NVGcolor text3()    { return rgb(155, 164, 174); }
inline const NVGcolor points()   { return rgb(183, 222, 167); }
inline const NVGcolor led()      { return rgb(92, 255, 60); }
inline const NVGcolor ledOff()   { return rgb(36, 64, 31); }

constexpr const char* kLabelFont = "label"; // bold sans
constexpr const char* kMonoFont = "mono";   // screen font

// Beveled metal panel (light top-left edge, dark bottom-right edge).
inline void metalPanel(NVGcontext* vg, float x, float y, float w, float h)
{
    nvgBeginPath(vg);
    nvgRect(vg, x, y, w, h);
    nvgFillPaint(vg, nvgLinearGradient(vg, x, y, x, y + h, metal(), metalLo()));
    nvgFill(vg);
    nvgBeginPath(vg);
    nvgMoveTo(vg, x + .5f, y + h - .5f); nvgLineTo(vg, x + .5f, y + .5f); nvgLineTo(vg, x + w - .5f, y + .5f);
    nvgStrokeColor(vg, rgb(255, 255, 255, 56)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    nvgBeginPath(vg);
    nvgMoveTo(vg, x + w - .5f, y + .5f); nvgLineTo(vg, x + w - .5f, y + h - .5f); nvgLineTo(vg, x + .5f, y + h - .5f);
    nvgStrokeColor(vg, rgb(0, 0, 0, 165)); nvgStroke(vg);
}

inline void ledDot(NVGcontext* vg, float cx, float cy, float r, bool on)
{
    if (on) {
        nvgBeginPath(vg); nvgCircle(vg, cx, cy, r + 4);
        nvgFillPaint(vg, nvgRadialGradient(vg, cx, cy, r, r + 4, rgb(92, 255, 60, 110), rgb(92, 255, 60, 0)));
        nvgFill(vg);
    }
    nvgBeginPath(vg); nvgCircle(vg, cx, cy, r);
    nvgFillPaint(vg, on ? nvgRadialGradient(vg, cx - r * .3f, cy - r * .3f, 0, r, rgb(234, 255, 217), rgb(42, 160, 18))
                        : nvgRadialGradient(vg, cx - r * .3f, cy - r * .3f, 0, r, rgb(58, 90, 51), ledOff()));
    nvgFill(vg);
    nvgStrokeColor(vg, rgb(11, 15, 12)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
}

// Text with Skale's 1px dark drop shadow.
inline void shadowText(NVGcontext* vg, float x, float y, const char* s, NVGcolor c)
{
    nvgFillColor(vg, rgb(0, 0, 0, 160)); nvgText(vg, x + 1, y + 1, s, nullptr);
    nvgFillColor(vg, c); nvgText(vg, x, y, s, nullptr);
}

inline void scrollThumb(NVGcontext* vg, float x, float y, float w, float h, bool vertical)
{
    nvgBeginPath(vg); nvgRoundedRect(vg, x, y, w, h, 1);
    nvgFillPaint(vg, vertical ? nvgLinearGradient(vg, x, y, x + w, y, rgb(124, 142, 147), rgb(86, 103, 109))
                              : nvgLinearGradient(vg, x, y, x, y + h, rgb(124, 142, 147), rgb(86, 103, 109)));
    nvgFill(vg);
    nvgStrokeColor(vg, rgb(26, 32, 36)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
}

} // namespace daw::theme
