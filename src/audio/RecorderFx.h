#pragma once
// Recorder (note effect): records the notes that reach it, passing them on unchanged. Put it after
// a generator (Drum Circle, Note Circle, Pattern, Arpeggiator ...) to keep what it played, or first
// to record what you play. Drag its handle onto the piano roll: the recording becomes notes in the
// pattern, where you drop it.
//   Start: Now (from the Rec click) / First note (the first note at beat 0) / With the song (while
//   the song plays; times from the bar it started in, so the groove keeps its place in the bar),
//   Length (Free, or stops by itself after 1-16 bars), Quantize (the starts, when dropped).
// Threads: the audio thread appends; the UI reads the events below the published count.
#include "audio/Effects.h"
#include <atomic>
#include <cstdint>
#include <vector>

namespace daw {

class RecorderFx : public Effect {
public:
    enum { kStart, kLength, kQuantize, kCount };
    enum { kStartNow, kStartFirstNote, kStartSong };
    enum State { kIdle, kArmed, kRecording };
    struct RecNote { double beat; bool on; uint8_t key, vel; };
    static constexpr int kMaxEvents = 16384;

    RecorderFx();
    const char* TypeId() const override { return "recorder"; }
    const char* Name() const override { return "Recorder"; }
    const std::vector<ParamInfo>& Params() const override;
    const char* ViewTag() const override { return "fxrecorder"; }
    bool IsNoteFx() const override { return true; }
    void Prepare(int rate) override { rate_ = rate; }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override;
    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override;
    std::string Status() const override;

    // UI thread
    void Record() { cmd_.store(1, std::memory_order_relaxed); }
    void Stop() { cmd_.store(2, std::memory_order_relaxed); }
    void Clear() { cmd_.store(3, std::memory_order_relaxed); }
    int GetState() const { return state_.load(std::memory_order_relaxed); }
    double Position() const { return shownPos_.load(std::memory_order_relaxed); } // beats into the recording
    int EventCount() const { return count_.load(std::memory_order_acquire); }
    std::vector<RecNote> Recorded() const; // a copy, held notes closed at the position now
    double QuantizeBeats() const;      // 0: off

private:
    void append(double beat, bool on, int key, int vel);
    void closeHeld(double beat);

    int rate_ = 48000;
    RecNote ev_[kMaxEvents];
    std::atomic<int> count_{0};
    std::atomic<int> cmd_{0}, state_{kIdle};
    std::atomic<double> shownPos_{0};
    double clock_ = 0, origin_ = 0; // beats: the recorder's own clock, and where beat 0 of the recording is
    bool held_[128] = {};
};

std::unique_ptr<Effect> MakeRecorderFx();

} // namespace daw
