#pragma once
#include "ui/FxView.h"
#include <RmlUi/Core/Input.h>
#include <string>
#include <vector>

namespace daw {

class TrackerFx;

// Tracker's column (nanovg) in the Effects window: ROW NOTE VOL FX, a row per line, every 4th
// shaded, the row playing lit. The rows scroll inside the view (the wheel, its scrollbar on the
// right); the toolbar, the column titles and the help beside them stay put. A click puts the cursor on a cell. EDIT (or a double-click) switches edit
// mode: the PC keys type into the column instead of playing:
//   note column: the piano keys (the Keyboard's octave; PgUp / PgDn), ` or 1 = note off (===)
//   VOL / FX: hex digits 0-9 A-F; Del clears the cell, Ins inserts a row, Backspace deletes it,
//   arrows move (Shift: 4 rows), Home / End, Esc leaves edit mode. Space still plays.
// While it runs and you are not editing, the box follows the row playing.
class TrackerView : public FxView {
public:
    explicit TrackerView(const Rml::String& tag) : FxView(tag) {}
    ~TrackerView() override;
    void SetTarget(int chain, int index) override;

    // the PC keys while a tracker is being edited (main.cpp): true = used.
    // noteOffset: the key's semitone on the piano layout (-1: not a piano key)
    static bool Editing() { return editing_ != nullptr; }
    static bool EditKey(Rml::Input::KeyIdentifier key, int modifiers, int noteOffset);

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    TrackerFx* target() const;
    bool key(Rml::Input::KeyIdentifier key, int modifiers, int noteOffset);
    void setEdit(bool on);
    void moveTo(int row, int col);
    void ensureVisible(int row);
    float maxScroll() const;   // units
    void scrollTo(float units);
    int buttonAt(float x, float y) const;
    int colAt(float x) const;

    enum { kBtnEdit, kBtnClear, kBtnIns, kBtnDel, kBtnRowsDn, kBtnRowsUp, kBtnSpdDn, kBtnSpdUp };
    struct Btn { float x, y, w, h; int id; std::string label; };
    std::vector<Btn> btns_;
    int chain_ = -1, index_ = -1;
    TrackerFx* fx_ = nullptr;
    std::string sig_;
    int hover_ = -1, lastPlay_ = -1;
    float u_ = 1;              // units -> pixels
    float scroll_ = 0;         // the rows' scroll offset (units)
    float W_ = 400, H_ = 280, top_ = 38; // the view in units; where the rows start
    bool dragBar_ = false;     // the scrollbar's thumb being dragged
    float dragY_ = 0, dragScroll_ = 0;
    // the cursor and edit mode outlive the view (the Effects window rebuilds it)
    static const TrackerFx* curFx_;
    static int curRow_, curCol_; // col: 0 note, 1-2 vol digits, 3-5 fx digits
    static TrackerView* editing_;
};

} // namespace daw
