#pragma once
// Note Delay (note effect): a latency. Every note (and pitch bend) comes out later by a set time,
// nothing else changes: the channel plays a little behind (a laid-back feel, lining a layer up).
//   Sync (Time in ms / Tempo: a Division of the song's beat), Time 0-2000 ms, Division 1/64 .. 1 bar
//   (triplets, dotted). A note cannot come out earlier than it is played: no negative times.
// Timing: notes start at audio block boundaries, so the delay is rounded to the nearest block
// (about 5 ms).
#include "audio/Effects.h"

namespace daw {

class NoteDelay : public Effect {
public:
    enum { kSync, kTime, kDivision, kCount };

    NoteDelay();
    const char* TypeId() const override { return "notedelay"; }
    const char* Name() const override { return "Note Delay"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    bool IsNoteFx() const override { return true; }
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override { n_ = 0; }
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;
    std::string Status() const override;

private:
    struct Pending { double due; NoteEv e; };
    static constexpr int kQueue = 2048;
    int rate_ = 48000;
    Pending q_[kQueue];
    int n_ = 0;
};

std::unique_ptr<Effect> MakeNoteDelay();

} // namespace daw
