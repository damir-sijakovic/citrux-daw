#pragma once
// Scale: a note effect that bends notes onto a scale. Root and Scale (or Custom: the 12x12 grid in
// its view, input pitch class -> output pitch class, both counted from the root), Snap (an out-of-
// scale note goes to the nearest scale note, or up, or down), Transpose, Fold (no note moves more
// than half an octave: farther ones come back by an octave), Lowest / Range (only those notes are
// changed; the others pass). Two keys that land on one note: it ends when both are released.
#include "audio/Effects.h"
#include <atomic>

namespace daw {

class ScaleFx : public Effect {
public:
    enum { kRoot, kScale, kSnap, kTranspose, kFold, kLowest, kRange, kMap0 /* .. kMap0 + 11 */, kCount = kMap0 + 12 };
    enum { kChromatic = 0, kCustom = 16 }; // Scale choices: 0 Chromatic .. 15, 16 Custom

    ScaleFx() { NotesReset(); }
    const char* TypeId() const override { return "scale"; }
    const char* Name() const override { return "Scale"; }
    bool IsNoteFx() const override { return true; }
    const char* ViewTag() const override { return "fxscale"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    std::string Status() const override; // "B Minor"
    void Prepare(int) override { NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;

    // the mapping now: out[i] = the output pitch class (0..11 from the root) of input pitch class i
    void Mapping(int out[12]) const;
    static bool InScale(int scale, int pc); // pc 0..11 from the root
    // the view: input pitch class -> output pitch class (switches to Custom, keeping the rest)
    void SetMap(int input, int output);
    std::atomic<int> lastIn{-1}, lastOut{-1}; // the last note (for the view)

private:
    int mapped(int key) const; // the output key of an input key
    int keyOut_[128];          // what each held input key plays
    int count_[128];           // how many held keys play each output key
};

std::unique_ptr<Effect> MakeScaleFx();

} // namespace daw
