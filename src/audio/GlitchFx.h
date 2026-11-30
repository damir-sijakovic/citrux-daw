#pragma once
// Glitch: a step-sequenced glitch effect. A grid of 8 / 16 steps (1/8, 1/16 or 1/32 notes, on the song
// position while it plays, on its own clock when stopped); each lane switches an effect on for
// the steps it marks, each lane with a Chance (the step fires that often):
//   Repeat    the step's first slice (Repeat size) over and over (a stutter / roll)
//   Reverse   the step before, backwards
//   Tape stop the sound slows down to a stop over the step
//   Gate      the volume chopped (Gate rate)
//   Crush     fewer bits and a lower sample rate
//   Pitch     slices played faster / slower (Pitch semitones; with Repeat: the repeats)
//   Filter    a resonant low pass (Filter cutoff)
// The audio is kept in a 4-second buffer, so Repeat, Reverse and Tape stop read what just passed;
// every switch fades over a few ms (no clicks). Mix: how much of the glitched sound.
// The lanes' steps are parameters too (a bit mask each), so songs and presets keep them.
#include "audio/Effects.h"
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw {

class GlitchFx : public Effect {
public:
    enum Lane { kRepeat, kReverse, kTape, kGate, kCrush, kPitch, kFilter, kLanes };
    enum {
        kStepLen, kSteps, kMix, kRepeatSize, kGateRate, kCrushBits, kCrushRate, kPitchSt, kCutoff,
        kFirstChance, kFirstMask = kFirstChance + kLanes, kCount = kFirstMask + kLanes
    };
    static const char* LaneName(int lane);

    GlitchFx();
    const char* TypeId() const override { return "glitch"; }
    const char* Name() const override { return "Glitch"; }
    const char* ViewTag() const override { return "fxglitch"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    std::string Status() const override;
    void Prepare(int rate) override;
    void Process(float* lr, int frames, const FxContext& ctx) override;

    int Steps() const { return int(Get(kSteps)) ? 16 : 8; }
    bool Cell(int lane, int step) const { return (int(Get(kFirstMask + lane)) >> step) & 1; }
    void SetCell(int lane, int step, bool on);
    void Clear();
    void Randomize();

    std::atomic<int> playing{-1}; // the step now (for the view)
    std::atomic<int> fired{0};    // the lanes that fired on it (bits)

private:
    void startStep(int step, double stepLen);
    float readAt(double pos, int c) const; // the buffer, linear between samples

    int rate_ = 48000;
    std::vector<float> buf_; // stereo ring
    int64_t t_ = 0;          // samples written
    double ownBeat_ = 0;     // the clock while stopped
    int step_ = -1;
    int64_t stepStart_ = 0;  // when the step began (buffer time)
    int active_ = 0;         // lanes on in this step
    double tapePos_ = 0, tapeSpeed_ = 1;
    int64_t tapeStart_ = 0; double tapeLen_ = 1; // one stop over the run of marked steps
    float wet_ = 0;          // the glitched part's fade
    float gateEnv_ = 1;
    float held_[2] = {}; int holdN_ = 0; // crush: sample and hold
    float ic1_[2] = {}, ic2_[2] = {};    // the filter
    uint32_t seed_ = 0x2545f491u;
};

std::unique_ptr<Effect> MakeGlitchFx();

} // namespace daw
