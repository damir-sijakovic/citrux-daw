#pragma once
// Velocity: a note effect that remaps velocities. Incoming velocities in Lowest .. Lowest + Range
// go onto Out Low .. Out Hi through a curve: Drive (+ toward loud, - toward soft) and Compand
// (+ expands toward the extremes, - compresses toward the middle); Random shifts each note by up to
// that much (inside the output range). Operation: note-on velocity, release velocity, or both.
// Mode for velocities outside the input range: Clip (into it), Gate (the note is dropped, with
// its note-off; the view flashes), Fixed (every note gets Out Hi).
#include "audio/Effects.h"
#include <atomic>

namespace daw {

class VelocityFx : public Effect {
public:
    enum { kOperation, kMode, kDrive, kCompand, kRandom, kOutHi, kOutLow, kRange, kLowest, kCount };
    enum { kVelocity, kRelease, kBoth };
    enum { kClip, kGate, kFixed };

    VelocityFx() { NotesReset(); }
    const char* TypeId() const override { return "velocity"; }
    const char* Name() const override { return "Velocity"; }
    bool IsNoteFx() const override { return true; }
    const char* ViewTag() const override { return "fxvelocity"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    std::string Status() const override;
    void Prepare(int) override { NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;

    // the curve without Random: input velocity (1..127) -> output velocity (float); -1 = gated
    float Curve(int velocity) const;
    bool BlockedRecently() const;

private:
    int map(int velocity); // with Random; -1 = gated
    float random();        // -1..1
    bool blocked_[128];    // a key whose note-on was gated: its note-off goes too
    uint32_t seed_ = 0x51ed270bu;
    std::atomic<uint64_t> block_{0}, blockedAt_{0};
};

std::unique_ptr<Effect> MakeVelocityFx();

} // namespace daw
