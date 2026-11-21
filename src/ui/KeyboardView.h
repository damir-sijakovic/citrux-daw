#pragma once
#include "ui/NvgView.h"
#include <array>
#include <cstdint>

namespace daw {

// Piano keyboard (C1..C8). Plays the selected channel with the mouse and shows every
// note held on that channel (mouse, computer keyboard or MIDI input).
class KeyboardView : public NvgView {
public:
    explicit KeyboardView(const Rml::String& tag) : NvgView(tag) {}

    static constexpr int kLo = 24, kHi = 108; // C1 .. C8

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    struct KeyRect { float x, y, w, h; bool black; };
    KeyRect keyRect(int note, float w, float h) const;
    int noteAt(Rml::Vector2f p, int* velocity) const;
    void press(int note, int vel);
    void release();

    std::array<uint8_t, 128> shown_{};
    int lastChannel_ = -1, lastOctave_ = -1;
    int mouseNote_ = -1, mouseChannel_ = 0;
    static constexpr float kTopH = 18; // the PC KEYS strip
};

} // namespace daw
