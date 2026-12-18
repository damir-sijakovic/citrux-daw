#pragma once
#include "ui/NvgView.h"
#include <string>
#include <vector>

namespace daw {

// The Spectral instrument's picture (the selected channel's), painted like in a paint program:
// left to right is time, bottom to top pitch (the bottom row = the note played), brightness
// loudness. Left-drag paints with the tool, right-drag erases with it; the playing notes show as
// moving lines. Ctrl+Z / Ctrl+Shift+Z over the canvas: undo / redo.
class SpectralCanvas : public NvgView {
public:
    explicit SpectralCanvas(const Rml::String& tag) : NvgView(tag) {}
    ~SpectralCanvas() override;

    enum Tool { Brush, Line, Harmonics, Spray, Smudge };
    struct Tools {
        int tool = Brush;
        int size = 8;          // the brush's width in picture pixels
        int softness = 1;      // 0 hard, 1 soft, 2 very soft
        int strength = 100;    // how bright it paints (%)
    };
    static Tools& Settings();
    // undo / redo of the picture, per channel (call PushUndo before any change to it)
    static void PushUndo(int ch);
    static bool Undo(int ch);
    static bool Redo(int ch);
    static bool Hovered(); // the mouse is over a canvas (Ctrl+Z goes to it)
    // a picture file (PNG, JPG, BMP, ...) into the channel's picture: its brightness, its top the highest pitch
    static bool LoadPicture(int ch, const std::string& path, std::string& error);

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    void toPicture(float x, float y, float& px, float& py) const;
    void stamp(float px, float py, bool erase);                 // the tool at one point
    void strokeTo(float px, float py, bool erase);              // stamps from the last point
    std::string sig_;
    int image_ = 0;
    NVGcontext* vg_ = nullptr;
    unsigned shownRev_ = ~0u;
    int shownCh_ = -1;
    std::vector<unsigned char> rgba_;
    bool painting_ = false, erasing_ = false;
    float lastX_ = 0, lastY_ = 0;   // picture coordinates of the last stamp
    float downX_ = 0, downY_ = 0;   // Line: where it started
    float mouseX_ = -1, mouseY_ = -1; // the brush outline (view coordinates; -1: outside)
    unsigned seed_ = 12345;
};

} // namespace daw
