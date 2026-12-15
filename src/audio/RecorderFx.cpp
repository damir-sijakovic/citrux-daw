#include "audio/RecorderFx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {

namespace {
const char* const kLengths[] = {"Free", "1 bar", "2 bars", "4 bars", "8 bars", "16 bars"};
constexpr double kLengthBeats[] = {0, 4, 8, 16, 32, 64};
const char* const kGrids[] = {"Off", "1/32", "1/16", "1/8", "1/4"};
constexpr double kGridBeats[] = {0, .125, .25, .5, 1};
}

RecorderFx::RecorderFx() { ResetParams(); }

const std::vector<ParamInfo>& RecorderFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Start", K::Choice, 0, 2, 1, "", {"Now", "First note", "With the song"}},
        {"Length", K::Choice, 0, 5, 0, "", std::vector<const char*>(kLengths, kLengths + 6)},
        {"Quantize", K::Choice, 0, 4, 0, "", std::vector<const char*>(kGrids, kGrids + 5)},
    };
    return ps;
}

double RecorderFx::QuantizeBeats() const { return kGridBeats[std::clamp(int(std::lround(Get(kQuantize))), 0, 4)]; }

void RecorderFx::NotesReset()
{
    // (a chain change or panic: the recording stays; notes being held end here)
    if (state_.load(std::memory_order_relaxed) == kRecording) closeHeld(clock_ - origin_);
    std::fill(std::begin(held_), std::end(held_), false);
}

void RecorderFx::append(double beat, bool on, int key, int vel)
{
    const int n = count_.load(std::memory_order_relaxed);
    if (n >= kMaxEvents) return;
    ev_[n] = {std::max(0.0, beat), on, uint8_t(key), uint8_t(vel)};
    count_.store(n + 1, std::memory_order_release);
}

void RecorderFx::closeHeld(double beat)
{
    for (int k = 0; k < 128; ++k)
        if (held_[k]) { append(beat, false, k, 0); held_[k] = false; }
}

void RecorderFx::Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx)
{
    const int start = std::clamp(int(std::lround(Get(kStart))), 0, 2);
    const double blockBeats = frames * std::max(ctx.bpm, 1.0) / (60.0 * rate_);
    const double now = start == kStartSong ? ctx.beat : clock_; // this block's start, on the clock in use
    int st = state_.load(std::memory_order_relaxed);
    switch (cmd_.exchange(0, std::memory_order_relaxed)) {
    case 1: // Rec: a new recording
        count_.store(0, std::memory_order_release);
        std::fill(std::begin(held_), std::end(held_), false);
        st = start == kStartNow ? kRecording : kArmed;
        origin_ = now;
        break;
    case 2: // Stop
        if (st == kRecording) closeHeld(now - origin_);
        st = kIdle;
        break;
    case 3: // Clear
        if (st == kRecording) st = kArmed;
        count_.store(0, std::memory_order_release);
        std::fill(std::begin(held_), std::end(held_), false);
        break;
    default: break;
    }
    // With the song: armed until the song plays (from the bar it is in); stops when it stops
    if (start == kStartSong) {
        if (st == kArmed && ctx.playing) { st = kRecording; origin_ = std::floor(ctx.beat / 4 + 1e-9) * 4; }
        else if (st == kRecording && !ctx.playing) { closeHeld(now - origin_); st = kIdle; }
    }
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        out.push(e);
        if (e.bend || e.key < 0 || e.key > 127) continue;
        const bool on = e.on && e.vel > 0;
        if (st == kArmed && on && start == kStartFirstNote) { st = kRecording; origin_ = now; }
        if (st != kRecording) continue;
        if (on) {
            if (held_[e.key]) append(now - origin_, false, e.key, 0); // (the key again: the last one ends)
            append(now - origin_, true, e.key, std::clamp(e.vel, 1, 127));
            held_[e.key] = true;
        } else if (held_[e.key]) {
            append(now - origin_, false, e.key, 0);
            held_[e.key] = false;
        }
    }
    // a set Length: stops by itself
    const double len = kLengthBeats[std::clamp(int(std::lround(Get(kLength))), 0, 5)];
    if (st == kRecording && len > 0 && now + blockBeats - origin_ >= len) { closeHeld(len); st = kIdle; }
    if (st == kRecording) shownPos_.store(now + blockBeats - origin_, std::memory_order_relaxed);
    clock_ += blockBeats;
    state_.store(st, std::memory_order_relaxed);
}

std::vector<RecorderFx::RecNote> RecorderFx::Recorded() const
{
    const int n = count_.load(std::memory_order_acquire);
    std::vector<RecNote> v(ev_, ev_ + n);
    // notes still held: they end at the position now
    bool on[128] = {};
    for (const auto& e : v) on[e.key] = e.on;
    const double end = Position();
    for (int k = 0; k < 128; ++k)
        if (on[k]) v.push_back({std::max(end, 0.0), false, uint8_t(k), 0});
    return v;
}

std::string RecorderFx::Status() const
{
    const int s = GetState(), n = EventCount() / 2;
    char b[48];
    if (s == kRecording) std::snprintf(b, sizeof b, "REC %.1f bars", Position() / 4);
    else if (s == kArmed) std::snprintf(b, sizeof b, "waiting");
    else std::snprintf(b, sizeof b, "%d notes", n);
    return b;
}

std::unique_ptr<Effect> MakeRecorderFx() { return std::make_unique<RecorderFx>(); }

} // namespace daw
