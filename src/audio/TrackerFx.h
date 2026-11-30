#pragma once
// Tracker: a note effect, one tracker column (up to 64 rows) started by a key, like Pattern: a key
// starts it from row 00, another key restarts it (Transpose: the key moves it, C-4 = as written;
// Fixed: the notes as written). Releasing every key stops it (Latch: it runs until the next key).
// Each row: Note (C-4, === note off, empty: the note goes on), Vol (00-40 hex: the velocity;
// empty: Velocity), FX (a command and its hex parameter, in ProTracker's spirit, for MIDI):
//   0xy arpeggio (note, +x, +y semitones, a tick each)   1xx / 2xx slide up / down (xx/16 st a tick)
//   3xx slide to the row's note (no new attack)           4xy vibrato (speed x, depth y/8 st)
//   Cxx velocity    Bxx jump to row xx    Dxx restart at row xx    Fxx speed (01-1F ticks a row)
//   E1x / E2x fine slide up / down (x/16 st)   E6x loop (E60 start, E6x x times)   E9x retrigger
//   every x ticks   ECx note off after x ticks   EDx the row's note x ticks late
// Time: ticks of 1/24 beat at the song tempo; Speed ticks a row (6: four rows a beat). Pitch
// effects bend the channel (the engine's note-effect bend, +-24 semitones).
// Rows are parameters (two packed values each), so songs and presets keep them.
#include "audio/Effects.h"
#include <algorithm>
#include <atomic>

namespace daw {

class TrackerFx : public Effect {
public:
    static constexpr int kMaxRows = 64;
    enum { kRows, kSpeed, kVelocity, kMode, kLatch, kLoop, kFirstRow };
    static constexpr int kFirstFx = kFirstRow + kMaxRows;
    static constexpr int kCount = kFirstFx + kMaxRows;
    enum { kTranspose, kFixed };
    static constexpr int kEmpty = 0, kOff = 129; // note values; 1..128 = MIDI key 0..127

    struct Row {
        int note = kEmpty; // 0 empty, 1..128 key + 1, 129 note off
        int vol = -1;      // -1 empty, 0..64
        int cmd = 0, prm = 0; // 0 / 00: none
        bool hasFx() const { return cmd || prm; }
    };

    TrackerFx();
    const char* TypeId() const override { return "tracker"; }
    const char* Name() const override { return "Tracker"; }
    bool IsNoteFx() const override { return true; }
    const char* ViewTag() const override { return "fxtracker"; }
    const std::vector<ParamInfo>& Params() const override;
    const std::vector<FxPreset>& Presets() const override;
    std::string Status() const override;
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;

    int Rows() const { return std::clamp(int(Get(kRows)), 1, kMaxRows); }
    Row GetRow(int i) const;
    void SetRow(int i, const Row& r);
    // the view's edits (UI thread)
    void Clear();
    void InsertRow(int at); // the rows from `at` one down (the last falls off)
    void DeleteRow(int at); // the rows after `at` one up

    std::atomic<int> playing{-1}; // the row sounding now (-1: stopped), for the view

private:
    void startRow(NoteBuf& out);
    void tickFx(NoteBuf& out);
    void trigger(NoteBuf& out, const Row& r);
    void noteOff(NoteBuf& out);
    void sendBend(NoteBuf& out);
    void stop(NoteBuf& out);
    int keyOf(int note) const;

    int rate_ = 48000;
    int down_ = 0, root_ = 60;
    bool running_ = false;
    int row_ = 0, tick_ = 0, speed_ = 6;
    double clock_ = 0;          // samples until the next tick
    int sounding_ = -1, vel_ = 100;
    Row cur_;                   // the row being played
    int nextRow_ = -1;          // Bxx / Dxx / E6x: where the next row is
    int loopStart_ = 0, loopLeft_ = -1;
    float pitch_ = 0;           // the slides (semitones from the sounding key)
    float porta_ = 0, portaSpeed_ = 0; // 3xx: the target, its speed (st a tick)
    int vibSpeed_ = 0, vibDepth_ = 0, vibPos_ = 0;
    float arp_ = 0, vib_ = 0;   // this tick's arpeggio / vibrato offsets
    float sent_ = 0;            // the bend last sent
};

std::unique_ptr<Effect> MakeTrackerFx();

} // namespace daw
