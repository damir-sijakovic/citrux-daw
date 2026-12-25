#pragma once
// Pattern: a note effect, a 16 / 32-step bass-line sequencer. A key starts it from step 1, another key
// restarts it there (Transpose: the key is the root, step note C = that key; Fixed: the steps play
// their own notes from Base). Releasing every key stops it at once (Latch: it keeps running until
// the next key, Stop or Panic). Each step: Note (C .. B, C hi), Octave (down / - / up), Accent
// (Accent velocity instead of Velocity), Slide (the note glides into the next one, no new attack:
// the instrument gets the glide as from Note Glide), Time (note, tie = the previous note goes on,
// rest). Rate and Swing follow the song tempo; Gate: how much of its step a note sounds. Sync (Key
// held, while the song plays): step 1 starts on the song's step grid (a key a little late: at once),
// and every step after it lands on the grid, instead of counting from the key.
// The steps are parameters too (one packed value each), so songs and presets keep them.
#include "audio/Effects.h"
#include <atomic>

namespace daw {

class PatternFx : public Effect {
public:
    enum { kLength, kRate, kSwing, kGate, kVelocity, kAccent, kSlideTime, kMode, kBase, kLatch, kFirstStep };
    static constexpr int kSteps = 32;
    static constexpr int kTrigger = kFirstStep + kSteps; // (after the steps: older songs keep Key held)
    static constexpr int kSync = kTrigger + 1;           // Key held: the steps on the song's grid while it plays
    static constexpr int kCount = kSync + 1;
    enum { kTrigKey, kTrigSong, kTrigAlways };
    enum { kTranspose, kFixed };
    enum Time { kNote, kTie, kRest };

    struct Step {
        int note = 0;    // 0..12 (12: C hi)
        int octave = 1;  // 0 down, 1, 2 up
        bool accent = false, slide = false;
        int time = kNote;
    };
    static Step Decode(float v);
    static float Encode(const Step& s);

    PatternFx();
    const char* TypeId() const override { return "pattern"; }
    const char* Name() const override { return "Pattern"; }
    bool IsNoteFx() const override { return true; }
    const char* ViewTag() const override { return "fxpattern"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    std::string Status() const override;
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void ApplyPreset(size_t i) override; // (keeps the Trigger: presets are patterns, not how they start)
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;

    int Length() const { return int(Get(kLength)) ? 32 : 16; }
    Step GetStep(int i) const { return Decode(Get(kFirstStep + i)); }
    void SetStep(int i, const Step& s) { Set(kFirstStep + i, Encode(s)); }
    // the view's buttons (UI thread)
    void Clear();
    void Randomize();
    void Shift(int dir); // the pattern (its length) one step left / right, wrapping

    std::atomic<int> playing{-1}; // the step sounding now (-1: stopped), for the view

private:
    void playStep(NoteBuf& out, double stepSamples);
    void notesTimed(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx, int trig);
    void notesSynced(NoteBuf& out, int frames, const FxContext& ctx);
    void release(NoteBuf& out);
    int keyOf(const Step& s) const;

    int rate_ = 48000;
    int down_ = 0;           // keys held
    int root_ = 60;          // the last key pressed (middle C before any)
    bool running_ = false;
    int step_ = 0;           // the next step to play
    double clock_ = 0;       // samples until the next step (Key held)
    double lastEnd_ = -1;    // Song plays / Always: the beat the last block ended on (a jump: notes end)
    double freeClock_ = 0;   // Always: beats while the song is stopped
    long syncK_ = -1;        // Sync: the grid step (counted from the song's start) that plays step 1 (-1: not yet placed)
    int sounding_ = -1;      // the key sounding
    double offIn_ = -1;      // samples until its note-off (-1: held into the next step)
    bool slideNext_ = false; // the sounding note glides into the next step
};

std::unique_ptr<Effect> MakePatternFx();

} // namespace daw
