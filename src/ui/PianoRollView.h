#pragma once
#include "Quantize.h"
#include "Song.h"
#include "ui/NvgView.h"
#include <array>
#include <cstdint>
#include <vector>

namespace daw {

// Polyphonic MIDI piano roll for the current pattern, with a velocity lane.
//   left drag on empty  : new note (drag to place)     left drag on note : move (edge: resize)
//   right click / Erase : delete                       ctrl+drag         : box select
//   shift+click         : add to selection             ruler             : locate / drag the pattern end
//   wheel: scroll, shift+wheel: horizontal, ctrl+wheel: zoom
class PianoRollView : public NvgView {
public:
    explicit PianoRollView(const Rml::String& tag) : NvgView(tag) {}

    void Zoom(float factor, float anchorX = -1);
    void DeleteSelected();
    void SelectAll();
    void Quantize();         // snap starts (and ends) of the selection, or of all notes
    int Quantize(const QuantizeSettings& q); // the Quantize window: returns the notes changed
    bool UndoQuantize();     // the notes before the last Quantize(settings)
    bool CanUndoQuantize() const { return !undoNotes_.empty(); }
    int TargetCount() const; // notes Quantize works on (the selection, else the pattern)
    void Transpose(int semis);
    bool HasSelection() const { return !sel_.empty(); }
    // the clipboard (one for every pattern): copy / cut the selection; paste at the beat under the
    // mouse (on the grid) or, the mouse elsewhere, where they were; duplicate: right after the
    // selection. The new notes become the selection. Return how many notes.
    // Undo / redo (Ctrl+Z, Ctrl+Y / Ctrl+Shift+Z): the notes and length of the pattern edited,
    // kept before every edit (Checkpoint: also from outside, e.g. a MIDI drop). False: nothing to do.
    void Checkpoint();
    bool Undo();
    bool Redo();
    int Copy();
    int Cut();
    int Paste(bool overView); // overView: the mouse is over the piano roll (else: where they were)
    int Duplicate();
    int KeepSelection(); // delete the unselected notes, the selected ones to the start (first note at 0)
    int Trim();          // every note to the start (the first at 0), the pattern to whole bars around them
    int Spread();        // the selected notes (none: all) stretched in time so the last one ends at the pattern's end
    int Adapt(double* step = nullptr); // their grid guessed, the notes evenly on it, the step a musical value filling the pattern

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    static constexpr float kKeysW = 56, kRulerH = 20, kScrollW = 10, kSplitH = 5;
    struct Rect {
        float x = 0, y = 0, w = 0, h = 0;
        bool hit(Rml::Vector2f p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
    };
    struct Layout { Rect ruler, keys, grid, vscroll, split, laneHead, lane, hscroll; };

    Pattern* pattern() const;
    Layout layout() const;
    float contentW(const Pattern& p) const;
    float contentH() const { return 128 * rowH_; }
    float xOfBeat(double b) const { return kKeysW + float(b * ppb_) - scrollX_; }
    float yOfKey(int key) const { return kRulerH + (127 - key) * rowH_ - scrollY_; }
    double beatAtX(float x) const { return std::max(0.0, double(x - kKeysW + scrollX_) / ppb_); }

public:
    double BeatAtWindowX(float wx, float wy) const { return beatAtX(LocalPoint(wx, wy).x); } // a drop's beat

private:
    int keyAtY(float y) const;
    double snapped(double beat, bool floor) const;
    double snapLen() const;
    void clampScroll();
    int noteAt(const Pattern& p, Rml::Vector2f pt, bool* nearEnd) const;
    bool selected(int id) const;
    double playheadBeat(const Pattern& p) const; // -1 when not playing this pattern

    void drawRuler(NVGcontext* vg, const Pattern& p, const Rect& r);
    void drawKeys(NVGcontext* vg, const Pattern& p, const Rect& r);
    void drawGrid(NVGcontext* vg, const Pattern& p, const Rect& r);
    void drawLane(NVGcontext* vg, const Pattern& p, const Layout& L);
    void drawScrollbars(NVGcontext* vg, const Pattern& p, const Layout& L);

    void onPress(Rml::Vector2f pt, int button, bool shift, bool ctrl);
    void onDrag(Rml::Vector2f pt, bool shift);
    void onRelease();
    void audition(int key, int vel);
    void stopAudition();
    void setVelocityAt(Pattern& p, Rml::Vector2f pt, const Layout& L);

    float ppb_ = 64, rowH_ = 12;
    float scrollX_ = 0, scrollY_ = -1; // -1: center on the notes on first draw
    float laneH_ = 72;
    std::vector<int> sel_;
    int insert(const std::vector<Note>& notes, double offset); // copies of them into the pattern, selected
    double lastLen_ = 1, lastPos_ = -2;
    int lastVel_ = 100;
    int lastRev_ = -1, shownPattern_ = -1;
    int auditionKey_ = -1, auditionCh_ = 0;
    std::array<uint8_t, 128> keysShown_{};

    enum class Mode { None, Move, Resize, Erase, Select, Keys, Locate, PatLen, Vel, Split, HScroll, VScroll } mode_ = Mode::None;
    Rml::Vector2f m0_, m1_;
    struct Orig { int id; double start, length; int key; };
    std::vector<Orig> orig_;
    int anchorId_ = 0, anchorKey_ = -1;
    float scroll0_ = 0, laneH0_ = 0;
    struct Snapshot { int pattern; std::vector<Note> notes; double length; Groove groove; }; // (Commit groove: the groove comes back too)
    std::vector<Snapshot> undo_, redo_;
    static bool same(const Snapshot& s, const Pattern& p);
    std::vector<Note> undoNotes_; // Quantize window undo
    int undoPattern_ = -1;
    double undoLength_ = 0;
};

} // namespace daw
