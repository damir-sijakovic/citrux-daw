#pragma once
// Pitch: a note effect that transposes notes by Pitch: semitones (Scale: Chromatic) or scale
// degrees (any other Scale, from Root; a note outside the scale first goes to the scale note below).
// The view's - / + step Pitch by Step width. Lowest / Range: the notes allowed out; Mode for the
// others: Block (dropped; the header says BLOCKED), Fold (by octaves into the range) or Limit
// (to the lowest / highest note). A note-off ends the note its key started.
#include "audio/Effects.h"
#include <atomic>

namespace daw {

class PitchFx : public Effect {
public:
    enum { kPitch, kStep, kRoot, kScale, kLowest, kRange, kMode, kCount };
    enum { kBlock, kFold, kLimit };

    PitchFx() { NotesReset(); }
    const char* TypeId() const override { return "pitch"; }
    const char* Name() const override { return "Pitch"; }
    bool IsNoteFx() const override { return true; }
    const char* ViewTag() const override { return "fxpitch"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    std::string Status() const override;
    void Prepare(int) override { NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;

    bool Degrees() const { return int(Get(kScale)) != 0; } // transposing by scale degrees
    int Amount() const;                                    // Pitch, rounded (and limited to +-30 in degrees)
    void Step(int dir);                                    // the view's - / +
    std::string PitchText() const;                         // "-7 st", "+2 deg"

private:
    int transpose(int key) const; // -1: blocked
    int keyOut_[128];
    int count_[128];
    std::atomic<uint64_t> block_{0}, blockedAt_{0}; // the block counter now / when a note was blocked
};

std::unique_ptr<Effect> MakePitchFx();

} // namespace daw
