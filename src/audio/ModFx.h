#pragma once
// Modulation effects: they make no sound and change no notes; each moves one slider of its channel
// (the instrument's, a note effect's or an effect's) once per audio block. They sit first in the
// chain, before the note effects (the engine treats them as note effects that pass the notes on,
// which also tells them when a note starts: Retrigger).
//   LFO      a wave (sine, triangle, saw up / down, square) at a Rate (Hz) or synced to the tempo
//   Random   a new random value each period: Step (jumps) or Smooth (glides)
//   Follower the loudness of a channel (this one or another): attack / release, gain, invert
//   Steps    8 / 16 values drawn as bars, one per step, synced to the tempo, with glide
// Every one: the target (hidden parameters, set by the Effects window from its Type / Slider lists)
// and Min / Max: the part of the slider's range it moves through. The slider's value from before
// is kept (Base) and put back when the target changes or the modulator goes.
// A slider is moved by one modulator or by automation, never both (the lists leave them out).
#include "audio/Effects.h"
#include <atomic>
#include <cstdint>

namespace daw {

uint32_t FxTypeHash(const char* typeId); // under a million: exact in a parameter and a song file
constexpr float kModBaseScale = 999999.f; // kTBase holds the slider position (0..1) x this (hidden values are whole)

class ModFx : public Effect {
public:
    // the shared parameters, first in every modulator
    enum { kTKind, kTIndex, kTHash, kTParam, kTBase, kMin, kMax, kFirstOwn };
    // kTKind: 0 none, else SeqLane::Kind + 1; kTIndex: the effect's place in the chain (Fx);
    // kTHash: its TypeId's hash; kTParam: the parameter; kTBase: the slider position before (0..1, x kModBaseScale)

    bool IsNoteFx() const override { return true; }
    bool IsModFx() const override { return true; }
    void Process(float*, int, const FxContext&) override {}
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;
    void NotesReset() override {}
    std::string Status() const override;

    bool HasTarget() const { return int(Get(kTKind)) > 0; }
    // the slider position (0..1) for this block, within Min..Max; the audio thread
    float Value(int frames, const FxContext& ctx, int channel);
    std::atomic<float> shown{0}; // the last value (0..1 of Min..Max), for the view / status

protected:
    static std::vector<ParamInfo> Common(std::vector<ParamInfo> own); // the shared ones, then `own`
    virtual float wave(int frames, const FxContext& ctx, int channel) = 0; // 0..1
    bool noteOn_ = false; // a note started since the last block (Retrigger)
};

std::unique_ptr<Effect> MakeLfoMod();
std::unique_ptr<Effect> MakeRandomMod();
std::unique_ptr<Effect> MakeFollowerMod();
std::unique_ptr<Effect> MakeStepsMod();

// Steps: its values, for the view
class StepsMod;
int StepsCount(const Effect* steps);       // 8 / 16 (0: not a Steps modulator)
int StepsPlaying(const Effect* steps);     // the step now (-1)
float StepsValue(const Effect* steps, int i);
void StepsSetValue(Effect* steps, int i, float v); // 0..1

} // namespace daw
