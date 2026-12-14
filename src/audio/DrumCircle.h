#pragma once
// Drum Circle (note effect, a generator): a step sequencer drawn as a circle. Each ring is one note
// (a drum: the outer ring is the first), each sector a step, clockwise from the top. A marked cell
// plays its ring's note (any key 0-127, for any instrument; the defaults are General MIDI drum keys) when
// the playhead passes. Made for quick techno drums.
//   Steps 8 / 16 / 32, Rate (1/8 .. 1/32, triplets), Swing, Gate, Velocity, Accent vel. (a cell can
//   be accented), Trigger (Song plays: follows the song position / Key held: runs from step 1 while a
//   key is down), Ring 1-6 (each ring's note).
// The cells are parameters (one per step: bit r = ring r on, bit 6 + r = ring r accented), so presets
// and the song keep them.
#include "audio/Effects.h"
#include <atomic>
#include <cmath>

namespace daw {

class DrumCircle : public Effect {
public:
    static constexpr int kRings = 6, kMaxSteps = 32;
    enum { kSteps, kRate, kSwing, kGate, kVelocity, kAccent, kTrigger, kFirstNote, kFirstStep = kFirstNote + kRings,
           kCount = kFirstStep + kMaxSteps };
    enum { kTrigSong, kTrigKey };

    DrumCircle();
    const char* TypeId() const override { return "drumcircle"; }
    const char* Name() const override { return "Drum Circle"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    const char* ViewTag() const override { return "fxdrumcircle"; }
    bool IsNoteFx() const override { return true; }
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;
    std::string Status() const override;

    int Steps() const;
    int Note(int ring) const { return int(std::lround(Get(kFirstNote + ring))); }
    // a cell: 0 off, 1 on, 2 accented
    int CellAt(int ring, int step) const;
    void SetCellAt(int ring, int step, int v);
    void Clear();
    void Randomize();
    void Shift(int by); // every ring's steps round by `by`

    std::atomic<float> shownPos{-1}; // the playhead in steps (-1: stopped), for the view
    std::atomic<bool> hit[kRings];   // rings sounding, for the view

private:
    void release(NoteBuf& out, int ring);
    void releaseAll(NoteBuf& out);

    int rate_ = 48000;
    int on_[kRings];        // the note each ring is holding (-1: none)
    double offAt_[kRings];  // when it ends (beats, in the clock below)
    int held_ = 0;
    double keyClock_ = 0;   // beats since the first key went down (Key held)
    double last_ = -1;      // the clock at the end of the last block (a jump resets the notes)
    bool running_ = false;
};

std::unique_ptr<Effect> MakeDrumCircle();

} // namespace daw
