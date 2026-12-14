#pragma once
// Route (note effect): brings in another channel's notes, taken at a point of that channel's note
// chain, and passes them on in this one, so one sequencer (Drum Circle, Note Circle, Pattern ...) can
// play several instruments.
//   Source (a channel; never one that would make a loop: this channel, or one fed from it), Tap
//   (Chain end: what the source's instrument plays / Input: its notes before its note effects /
//   After note fx 1-8), Mode (Merge: the routed notes join this channel's own / Replace: only the
//   routed ones), Low key / High key (only the source's notes in this range), Transpose.
// The source keeps playing its own instrument; a muted source still sends (a "sequencer channel").
// The engine runs the sources' note effects first, so routed notes arrive in the same block.
#include "audio/Effects.h"
#include <algorithm>
#include <atomic>

namespace daw {

class RouteFx : public Effect {
public:
    enum { kSource, kTap, kMode, kLow, kHigh, kTranspose, kCount };
    enum { kTapEnd, kTapInput, kTapFirstFx }; // then After note fx 1..8
    enum { kMerge, kReplace };

    RouteFx();
    const char* TypeId() const override { return "route"; }
    const char* Name() const override { return "Route"; }
    const std::vector<ParamInfo>& Params() const override;
    bool IsNoteFx() const override { return true; }
    int NoteSource() const override;
    int NoteTap() const override { return std::clamp(int(Get(kTap)), 0, kNoteTaps - 1); }
    void Prepare(int) override { NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;
    std::string Status() const override;

private:
    void releaseAll(NoteBuf& out);
    int sent_[128];       // the key each routed source key is playing here (-1: none)
    int lastSrc_ = -1, lastTap_ = -1;
    int lastMode_ = 0;
    int own_[128] = {};   // this channel's own keys held (Replace drops them; a switch releases them)
};

std::unique_ptr<Effect> MakeRouteFx();

} // namespace daw
