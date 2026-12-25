#pragma once
#include "audio/PlayerFx.h"
#include "audio/RecorderFx.h"
#include <string>
#include "ui/FxView.h"
#include <cstdint>
#include <vector>

namespace daw {

// The Player's notes from a MIDI file (all its notes, from its start), or from a Recorder's recording
// (its note-ons paired with their offs; the starts on the Recorder's Quantize grid when set).
bool LoadPlayerMidi(PlayerFx& fx, const std::string& path, std::string& error);
int RecordingToPlayer(PlayerFx& fx, const std::vector<RecorderFx::RecNote>& ev, double quantize);
// The Player view an element is in (the one under the mouse; nullptr: none), for drops.
class PlayerView;
PlayerView* PlayerViewAt(Rml::Element* hover);

// Player view (nanovg): CLEAR, QUANTIZE (the starts onto the Quantize grid), DRAG TO PIANO ROLL (the
// clip becomes notes in the pattern shown, where it is dropped), and the clip as a small piano roll on
// a 1/16 grid. Click: a new note (drag to make it longer); drag a note to move it, its right edge to make it longer or shorter;
// right-click: delete. A MIDI file or a Recorder's handle dropped on it replaces the notes.
class PlayerView : public FxView {
public:
    explicit PlayerView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;
    PlayerFx* Target() const;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    struct Geo { float x, y, w, h, kh, ppb; int lo, hi; double span; }; // the roll: px per beat, keys lo..hi
    Geo geo() const;
    int noteAt(const std::vector<PlayerFx::Note>& ns, float x, float y, bool& edge) const;

    int chain_ = -1, index_ = -1;
    PlayerFx* fx_ = nullptr;
    float w_ = 0, h_ = 0;
    uint64_t sig_ = 0;
    int lo_ = 48, hi_ = 72;   // the keys shown (kept still while dragging)
    double span_ = 4;         // the beats shown
    // a drag: a working copy of the notes (its order kept), the note, how
    enum class Drag { None, Move, Resize } drag_ = Drag::None;
    std::vector<PlayerFx::Note> work_;
    int dragIndex_ = -1;
    PlayerFx::Note orig_{};
    float mx0_ = 0, my0_ = 0;
    double lastLen_ = .25;
};

} // namespace daw
