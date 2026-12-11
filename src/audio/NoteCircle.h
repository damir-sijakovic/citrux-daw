#pragma once
// Note Circle (note effect, a generator): keyboards bent into rings, one octave per ring (the
// innermost the lowest), and a disc you draw shapes on that turns over them like a record, in time
// with the song (one turn per 1/2 .. 16 bars, either way round). A key plays while a shape covers
// it: shapes sweeping across the keys make arpeggios, rolls and held chords.
//   Rings 2-6, Lowest (the inner ring's octave), Turn (the time of one turn), Direction, Offset (the
//   disc's angle), Trigger (Song plays / Key held: runs while a key is down, transposed from C4 /
//   Always), Quantize (notes start and end only on the grid, or Off: the moment a shape arrives),
//   Velocity, Max notes (at once: the most covered keys win).
// The drawing is a polar grid (kAngles around x kRadii out, the rings' area), saved with the song
// (Effect::Data). The audio thread reads it lock-free (one 64-bit word per angle).
#include "audio/Effects.h"
#include <algorithm>
#include <atomic>
#include <cstdint>

namespace daw {

class NoteCircle : public Effect {
public:
    static constexpr int kAngles = 720, kRadii = 64, kMaxRings = 6, kMaxKeys = kMaxRings * 12;
    static constexpr float kInner = .26f; // the rings start at this part of the disc's radius
    enum { kRings, kLowest, kTurn, kDirection, kOffset, kTrigger, kQuantize, kVelocity, kMaxNotes, kCount };
    enum { kTrigSong, kTrigKey, kTrigAlways };

    NoteCircle();
    const char* TypeId() const override { return "notecircle"; }
    const char* Name() const override { return "Note Circle"; }
    const std::vector<ParamInfo>& Params() const override;
    const char* ViewTag() const override { return "fxnotecircle"; }
    bool IsNoteFx() const override { return true; }
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;
    std::string Status() const override;
    std::string Data() const override;
    void SetData(const std::string& s) override;

    // the drawing (UI thread writes, audio thread reads): bit r of Cell(a) = radius cell r at angle a
    uint64_t Cell(int a) const { return cells_[a].load(std::memory_order_relaxed); }
    void SetCell(int a, uint64_t bits) { cells_[a].store(bits, std::memory_order_relaxed); }
    void Clear();
    void Randomize();

    // the key a cell of the (unturned) keyboard belongs to: ring * 12 + semitone, -1 = none
    static int KeyAt(int rings, float angle01, float radius01); // radius01: 0 = inner edge, 1 = outer
    static bool IsBlack(int semitone);
    int FirstKey() const { return 12 * (1 + std::clamp(int(Get(kLowest)), 0, 6)); } // C0 = 12

    std::atomic<float> shownTurn{0};    // the disc's angle now (turns, 0..1), for the view
    std::atomic<bool> sounding[kMaxKeys]; // keys playing, for the view

private:
    void buildOwners(int rings);
    void releaseAll(NoteBuf& out);

    int rate_ = 48000;
    std::atomic<uint64_t> cells_[kAngles];
    int8_t owner_[kAngles][kRadii]; // KeyAt for the current ring count (audio thread)
    int ownerRings_ = -1;
    int on_[kMaxKeys];   // the note each key started (-1: none)
    int held_ = 0, root_ = 60;
    double keyClock_ = 0; // beats since a key was pressed (Key held)
    double freeClock_ = 0; // beats while stopped (Always)
    long lastStep_ = -1;
};

std::unique_ptr<Effect> MakeNoteCircle();

} // namespace daw
