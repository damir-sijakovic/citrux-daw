#pragma once
#include "ui/FxView.h"
#include <cstdint>

namespace daw {

class NoteCircle;

// Note Circle view (nanovg): the keyboard rings, the drawing turning over them, the keys that
// sound lit. Tools (buttons on top): Brush, Line, Box, Disc (filled shapes), Erase; - / + the brush
// size (or the wheel); Random; Clear. Left drag draws with the tool, right drag erases with the
// brush. What is drawn sticks to the turning disc.
class NoteCircleView : public FxView {
public:
    explicit NoteCircleView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    enum Tool { kBrush, kLine, kBox, kDisc, kErase, kToolCount };
    NoteCircle* target() const;
    int buttonAt(float x, float y) const; // 0..kToolCount-1 tools, then minus, plus, random, clear; -1 none
    // a shape into the drawing: every cell whose center (on screen now) passes the test
    template <class F> void paint(bool on, F inside);
    void stamp(float x, float y, bool on); // the brush at a screen point

    int chain_ = -1, index_ = -1;
    NoteCircle* fx_ = nullptr;
    float w_ = 0, h_ = 0, cx_ = 0, cy_ = 0, R_ = 1;
    int tool_ = kBrush;
    float brush_ = 10; // px
    bool down_ = false, erasing_ = false;
    float ax_ = 0, ay_ = 0, mx_ = 0, my_ = 0, lastX_ = 0, lastY_ = 0;
    uint64_t sig_ = 0;
};

} // namespace daw
