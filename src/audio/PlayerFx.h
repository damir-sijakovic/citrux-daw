#pragma once
// Player (note effect): plays a clip of notes, looped, from a small piano roll in its view. Drop a
// MIDI file on it (from the browser or the file manager), drag a Recorder's handle onto it, or use a
// Recorder's "Open in: Player"; click in the roll to add notes, drag them, right-click to delete.
//   Trigger: Song plays (the clip loops with the song, from its start; keys pass on to the
//   instrument), Key held (from the first key, transposed from C4, until every key is up) or Always
//   (its own clock while the song is stopped). Length: Auto (whole bars to the last note's end) or
//   1-32 bars. Transpose: semitones. Quantize: the grid the view's QUANTIZE button puts the note
//   starts on (1/32 .. 1/4).
// Threads: the UI edits the notes under a lock; the audio thread only tries it (an edit in progress:
// that block plays nothing new, the sounding notes go on).
#include "audio/Effects.h"
#include <atomic>
#include <mutex>
#include <vector>

namespace daw {

class PlayerFx : public Effect {
public:
    enum { kTrigger, kLength, kTranspose, kQuantize, kCount };
    enum { kTrigSong, kTrigKey, kTrigAlways };
    struct Note { double start, length; int key, vel; };
    static constexpr int kMaxNotes = 8192;

    PlayerFx();
    const char* TypeId() const override { return "player"; }
    const char* Name() const override { return "Player"; }
    const std::vector<ParamInfo>& Params() const override;
    const char* ViewTag() const override { return "fxplayer"; }
    bool IsNoteFx() const override { return true; }
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;
    std::string Status() const override;
    std::string Data() const override;
    void SetData(const std::string& s) override;

    // UI thread
    std::vector<Note> GetNotes() const;
    void SetNotes(std::vector<Note> notes); // sorted here; at most kMaxNotes
    double LoopBeats() const;               // the clip's length now (Length, or Auto)
    int QuantizeNotes();                    // the starts onto the Quantize grid; returns how many moved
    std::atomic<double> shownPos{-1};       // beats into the clip (-1: not playing), for the view
    std::atomic<int> revision{0};           // bumped by every SetNotes (the view redraws)

private:
    void releaseAll(NoteBuf& out);
    double autoBeats() const; // (lock held)

    int rate_ = 48000;
    mutable std::mutex mu_;
    std::vector<Note> notes_;
    std::atomic<double> autoLen_{4};
    double off_[128];     // the beat (on the clock in use) each output key ends; < 0: not sounding
    int held_ = 0, root_ = 60;
    double keyClock_ = 0, freeClock_ = 0;
    double lastEnd_ = -1; // the clock where the last block ended (a jump: notes end)
};

std::unique_ptr<Effect> MakePlayerFx();

} // namespace daw
