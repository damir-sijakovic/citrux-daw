#include "ui/IconView.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>

namespace daw {
using namespace theme;

void IconView::Tick(double)
{
    const int on = GetParentNode() && GetParentNode()->IsClassSet("on") ? 1 : 0;
    if (on != lastOn_) { lastOn_ = on; MarkDirty(); }
}

void IconView::Draw(NVGcontext* vg, float w, float h)
{
    const Rml::String kind = GetAttribute<Rml::String>("kind", "");
    const bool on = lastOn_ == 1;
    const NVGcolor fg = on ? led() : text2();
    const NVGcolor outline = on ? points() : text2();

    // 16x16 design grid, centered
    const float s = std::min(w, h) / 16.f;
    nvgSave(vg);
    nvgTranslate(vg, (w - 16 * s) / 2, (h - 16 * s) / 2);
    nvgScale(vg, s, s);
    nvgStrokeWidth(vg, 1.f);

    auto rect = [vg](float x, float y, float rw, float rh) { nvgRect(vg, x, y, rw, rh); };
    auto frame = [&](float x, float y, float fw, float fh) {
        nvgBeginPath(vg); nvgRect(vg, x + .5f, y + .5f, fw - 1, fh - 1); nvgStrokeColor(vg, outline); nvgStroke(vg);
    };
    auto fill = [&] { nvgFillColor(vg, fg); nvgFill(vg); };

    // soft shadow pass would need a layer; a 1px offset copy is enough here
    if (kind == "play") {
        nvgBeginPath(vg); nvgMoveTo(vg, 4, 2); nvgLineTo(vg, 4, 14); nvgLineTo(vg, 13, 8); nvgClosePath(vg); fill();
    } else if (kind == "pause") {
        nvgBeginPath(vg); rect(4, 3, 3, 10); rect(9, 3, 3, 10); fill();
    } else if (kind == "stop") {
        nvgBeginPath(vg); rect(3.5f, 3.5f, 9, 9); fill();
    } else if (kind == "sidebar") {
        frame(1, 2, 14, 12);
        nvgBeginPath(vg); rect(2, 3, 5, 10); fill();
    } else if (kind == "playlist") {
        frame(1, 2, 14, 12);
        nvgBeginPath(vg); rect(3, 4, 5, 2); rect(9, 4, 4, 2); rect(5, 7, 6, 2); rect(3, 10, 3, 2); rect(8, 10, 5, 2); fill();
    } else if (kind == "pianoroll") {
        frame(1, 2, 14, 12);
        nvgBeginPath(vg); nvgMoveTo(vg, 5.5f, 2); nvgLineTo(vg, 5.5f, 14); nvgStrokeColor(vg, outline); nvgStroke(vg);
        nvgBeginPath(vg); rect(2, 4, 2, 1.6f); rect(2, 7.2f, 2, 1.6f); rect(2, 10.4f, 2, 1.6f);
        rect(7, 4, 3, 1.6f); rect(10.5f, 7.2f, 3, 1.6f); rect(8, 10.4f, 2.5f, 1.6f); fill();
    } else if (kind == "mixer") {
        nvgBeginPath(vg);
        for (float x : {4.5f, 8.5f, 12.5f}) { nvgMoveTo(vg, x, 2); nvgLineTo(vg, x, 14); }
        nvgStrokeColor(vg, outline); nvgStroke(vg);
        nvgBeginPath(vg); rect(3, 8, 3, 2.2f); rect(7, 4, 3, 2.2f); rect(11, 10, 3, 2.2f); fill();
    } else if (kind == "sf2") { // folder with a note
        nvgBeginPath(vg); nvgMoveTo(vg, 1.5f, 3.5f); nvgLineTo(vg, 6, 3.5f); nvgLineTo(vg, 7.5f, 5); nvgLineTo(vg, 14.5f, 5);
        nvgLineTo(vg, 14.5f, 13.5f); nvgLineTo(vg, 1.5f, 13.5f); nvgClosePath(vg); nvgStrokeColor(vg, outline); nvgStroke(vg);
        nvgBeginPath(vg); nvgEllipse(vg, 7, 11, 1.8f, 1.3f); rect(8.2f, 6.5f, 1, 4.5f); rect(8.2f, 6.5f, 3, 1); fill();
    } else if (kind == "rec") {
        nvgBeginPath(vg); nvgCircle(vg, 8, 8, 4.5f); nvgFillColor(vg, on ? rgb(255, 90, 70) : rgb(200, 90, 80)); nvgFill(vg);
    } else if (kind == "file") { // a page with a folded corner and notes on it (drag me)
        nvgBeginPath(vg); nvgMoveTo(vg, 3.5f, 1.5f); nvgLineTo(vg, 10, 1.5f); nvgLineTo(vg, 12.5f, 4); nvgLineTo(vg, 12.5f, 14.5f);
        nvgLineTo(vg, 3.5f, 14.5f); nvgClosePath(vg); nvgStrokeColor(vg, outline); nvgStroke(vg);
        nvgBeginPath(vg); rect(5, 6, 3, 1.4f); rect(7, 8.5f, 4, 1.4f); rect(5.5f, 11, 2.5f, 1.4f); fill();
    } else if (kind == "clips") { // audio clips: a waveform in a box
        frame(1, 3, 14, 10);
        nvgBeginPath(vg);
        const float hts[] = {1.5f, 3.5f, 2.f, 4.5f, 3.f, 1.5f, 4.f, 2.5f, 1.f};
        for (int k = 0; k < 9; ++k) { const float x = 3.5f + k * 1.15f; rect(x, 8 - hts[k], .8f, 2 * hts[k]); }
        fill();
    } else if (kind == "channels") { // rack rows
        frame(1, 2, 14, 12);
        nvgBeginPath(vg); rect(3, 4, 2, 2); rect(6, 4, 7, 2); rect(3, 7, 2, 2); rect(6, 7, 7, 2); rect(3, 10, 2, 2); rect(6, 10, 7, 2); fill();
    } else if (kind == "keyboard") {
        frame(1, 4, 14, 9);
        nvgBeginPath(vg); rect(3.5f, 4.5f, 1.6f, 5); rect(6.5f, 4.5f, 1.6f, 5); rect(10.5f, 4.5f, 1.6f, 5); fill();
    } else if (kind == "instrument") { // a key with a wave above it
        frame(1, 2, 14, 12);
        nvgBeginPath(vg); nvgMoveTo(vg, 3, 6.5f);
        for (int i = 1; i <= 10; ++i) nvgLineTo(vg, 3 + i, 6.5f - 2.5f * std::sin(i * .9f));
        nvgStrokeColor(vg, fg); nvgStrokeWidth(vg, 1.2f); nvgStroke(vg);
        nvgBeginPath(vg); rect(3, 9, 3, 3.5f); rect(7, 9, 3, 3.5f); rect(11, 9, 2, 3.5f); fill();
    } else if (kind == "fx") { // insert chain: three boxes on a signal line
        nvgBeginPath(vg); nvgMoveTo(vg, 1, 8); nvgLineTo(vg, 15, 8); nvgStrokeColor(vg, outline); nvgStroke(vg);
        nvgBeginPath(vg); rect(2.5f, 4, 3, 8); rect(6.5f, 5.5f, 3, 5); rect(10.5f, 3, 3, 10); fill();
    } else if (kind == "draw") {
        nvgBeginPath(vg); nvgMoveTo(vg, 3, 13); nvgLineTo(vg, 3.6f, 10.4f); nvgLineTo(vg, 11, 3); nvgLineTo(vg, 13, 5);
        nvgLineTo(vg, 5.6f, 12.4f); nvgClosePath(vg); fill();
    } else if (kind == "erase") {
        nvgBeginPath(vg); nvgMoveTo(vg, 5, 13); nvgLineTo(vg, 2, 10); nvgLineTo(vg, 9, 3); nvgLineTo(vg, 13, 7);
        nvgLineTo(vg, 7, 13); nvgClosePath(vg); fill();
    } else if (kind == "auto") { // automation: a curve through points over a baseline
        nvgBeginPath(vg); nvgMoveTo(vg, 1.5f, 13.5f); nvgLineTo(vg, 14.5f, 13.5f); nvgStrokeColor(vg, outline); nvgStroke(vg);
        nvgBeginPath(vg); nvgMoveTo(vg, 2, 11); nvgLineTo(vg, 6, 4); nvgLineTo(vg, 10, 9); nvgLineTo(vg, 14, 3);
        nvgStrokeColor(vg, fg); nvgStrokeWidth(vg, 1.4f); nvgStroke(vg);
        nvgBeginPath(vg); nvgCircle(vg, 6, 4, 1.6f); nvgCircle(vg, 10, 9, 1.6f); fill();
    } else if (kind == "metro") { // metronome: a tapering body with a swinging pendulum
        nvgBeginPath(vg); nvgMoveTo(vg, 6, 2.5f); nvgLineTo(vg, 10, 2.5f); nvgLineTo(vg, 13, 13.5f); nvgLineTo(vg, 3, 13.5f); nvgClosePath(vg);
        nvgStrokeColor(vg, outline); nvgStroke(vg);
        nvgBeginPath(vg); rect(3, 11, 10, 2.5f); fill();
        nvgBeginPath(vg); nvgMoveTo(vg, 8, 11); nvgLineTo(vg, 11.5f, 3.5f); nvgStrokeColor(vg, fg); nvgStrokeWidth(vg, 1.4f); nvgStroke(vg);
        nvgBeginPath(vg); nvgCircle(vg, 10.2f, 6.3f, 1.3f); fill();
    } else if (kind == "mute") {
        nvgBeginPath(vg); nvgMoveTo(vg, 2, 6); nvgLineTo(vg, 5, 6); nvgLineTo(vg, 8.5f, 2.5f); nvgLineTo(vg, 8.5f, 13.5f);
        nvgLineTo(vg, 5, 10); nvgLineTo(vg, 2, 10); nvgClosePath(vg); fill();
        nvgBeginPath(vg); nvgMoveTo(vg, 10.5f, 5.5f); nvgLineTo(vg, 14, 10.5f); nvgMoveTo(vg, 14, 5.5f); nvgLineTo(vg, 10.5f, 10.5f);
        nvgStrokeColor(vg, fg); nvgStrokeWidth(vg, 1.4f); nvgStroke(vg);
    }
    nvgRestore(vg);
}

} // namespace daw
