#pragma once
// Step Sequencer (note effect): eight lanes, each a key played on its own grid of 1-16 steps at
// its own rate (1/32 .. a bar, triplets too), so lanes of different lengths run against each other
// (polyrhythms). A step is off, on, or soft (half the lane's velocity). Per lane: Key, Rate, Steps,
// Velocity, Swing (every second step later, or earlier when negative). The view edits it all;
// the lanes rotate, flip (reverse) and randomize there.
//   Trigger: Song plays (the lanes count from the song's start) or Always (its own clock while the
//   song is stopped). Gate: how long a note holds, % of its lane's step. Keys played pass on.
// Threads: the UI edits the lanes under a lock; the audio thread only tries it.
#include "audio/Effects.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

namespace daw {

class StepSeqFx : public Effect {
public:
    enum { kTrigger, kGate, kCount };
    enum { kTrigSong, kTrigAlways };
    static constexpr int kLanes = 8, kMaxSteps = 16, kRates = 9;
    struct Lane {
        int key = 36, rate = 2, steps = 16; // rate: an index into the rates (2 = 1/16)
        float vel = 80, swing = 0;          // %; swing -50..50 (% of a step)
        uint8_t cell[kMaxSteps] = {};       // 0 off, 1 on, 2 soft
    };
    using Lanes = std::array<Lane, kLanes>;
    static const char* RateName(int rate); // "1/16", "1/8T", "BAR"
    static double RateBeats(int rate);
    static Lane DefaultLane(int i);        // lane i of a new Step Sequencer

    StepSeqFx();
    const char* TypeId() const override { return "stepseq"; }
    const char* Name() const override { return "Step Sequencer"; }
    const std::vector<ParamInfo>& Params() const override;
    const char* ViewTag() const override { return "fxstepseq"; }
    bool IsNoteFx() const override { return true; }
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;
    std::string Status() const override;
    std::string Data() const override;
    void SetData(const std::string& s) override;

    // UI thread
    Lanes GetLanes() const;
    void SetLanes(const Lanes& lanes); // clamped
    std::atomic<double> shownPos{-1};  // the clock in beats (-1: not running), for the view's playheads
    std::atomic<int> revision{0};      // bumped by every SetLanes

private:
    void releaseAll(NoteBuf& out);

    int rate_ = 48000;
    mutable std::mutex mu_;
    Lanes lanes_;
    int offKey_[kLanes];  // the key each lane holds (-1 none) ...
    double offAt_[kLanes]; // ... until this beat
    double freeClock_ = 0, lastEnd_ = -1;
};

std::unique_ptr<Effect> MakeStepSeqFx();

} // namespace daw
