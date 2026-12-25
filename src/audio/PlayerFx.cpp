#include "audio/PlayerFx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace daw {

namespace {
const char* const kLengths[] = {"Auto", "1 bar", "2 bars", "4 bars", "8 bars", "16 bars", "32 bars"};
constexpr double kLengthBeats[] = {0, 4, 8, 16, 32, 64, 128};
const char* const kGrids[] = {"1/32", "1/16", "1/8", "1/4"};
constexpr double kGridBeats[] = {.125, .25, .5, 1};
}

PlayerFx::PlayerFx()
{
    ResetParams();
    std::fill(std::begin(off_), std::end(off_), -1.0);
}

const std::vector<ParamInfo>& PlayerFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Trigger", K::Choice, 0, 2, 0, "", {"Song plays", "Key held", "Always"}},
        {"Length", K::Choice, 0, 6, 0, "", std::vector<const char*>(kLengths, kLengths + 7)},
        {"Transpose", K::Linear, -24, 24, 0, "st"},
        {"Quantize", K::Choice, 0, 3, 1, "", std::vector<const char*>(kGrids, kGrids + 4)},
    };
    return ps;
}

void PlayerFx::NotesReset()
{
    std::fill(std::begin(off_), std::end(off_), -1.0);
    held_ = 0;
    keyClock_ = freeClock_ = 0;
    lastEnd_ = -1;
    shownPos.store(-1, std::memory_order_relaxed);
}

void PlayerFx::releaseAll(NoteBuf& out)
{
    for (int k = 0; k < 128; ++k)
        if (off_[k] >= 0) { out.push({false, k, 0}); off_[k] = -1; }
}

double PlayerFx::autoBeats() const
{
    double end = 0;
    for (const Note& n : notes_) end = std::max(end, n.start + n.length);
    return std::max(4.0, std::ceil(end / 4 - 1e-6) * 4); // whole bars, at least one
}

double PlayerFx::LoopBeats() const
{
    const int i = std::clamp(int(std::lround(Get(kLength))), 0, 6);
    return i == 0 ? autoLen_.load(std::memory_order_relaxed) : kLengthBeats[i];
}

void PlayerFx::Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx)
{
    const int trig = std::clamp(int(std::lround(Get(kTrigger))), 0, 2);
    // the keys: in Key held mode they start the clip and transpose it; otherwise they pass on
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        if (trig != kTrigKey || e.bend) { out.push(e); continue; }
        if (e.on && e.vel > 0) {
            if (held_++ == 0) { releaseAll(out); keyClock_ = 0; lastEnd_ = -1; }
            root_ = e.key;
        } else held_ = std::max(0, held_ - 1);
    }
    const double beats = frames * std::max(ctx.bpm, 1.0) / (60.0 * rate_);
    double pos;
    bool running;
    switch (trig) {
    case kTrigKey: running = held_ > 0; pos = keyClock_; keyClock_ += beats; break;
    case kTrigAlways: running = true; pos = ctx.playing ? ctx.beat : freeClock_; freeClock_ = pos + beats; break;
    default: running = ctx.playing; pos = ctx.beat; break;
    }
    if (!running) { releaseAll(out); lastEnd_ = -1; shownPos.store(-1, std::memory_order_relaxed); return; }
    if (lastEnd_ >= 0 && std::fabs(pos - lastEnd_) > 1e-6) releaseAll(out); // the song jumped (a loop, a seek)
    const double end = pos + beats, eps = 1e-9;
    // notes that end in this block (before the ones that start in it)
    for (int k = 0; k < 128; ++k)
        if (off_[k] >= 0 && off_[k] < end - eps) { out.push({false, k, 0}); off_[k] = -1; }
    const double L = std::max(.25, LoopBeats());
    std::unique_lock<std::mutex> lock(mu_, std::try_to_lock);
    if (lock.owns_lock()) {
        const int tr = int(std::lround(Get(kTranspose))) + (trig == kTrigKey ? root_ - 60 : 0);
        for (long c = long(std::floor(pos / L)); double(c) * L < end - eps; ++c)
            for (const Note& n : notes_) {
                if (n.start >= L - eps) break; // (past the loop's end: not played)
                const double t = double(c) * L + n.start;
                if (t < pos - eps) continue;
                if (t >= end - eps) break;
                const int key = n.key + tr;
                if (key < 0 || key > 127) continue;
                if (off_[key] >= 0) out.push({false, key, 0}); // the same key again: a new attack
                out.push({true, key, n.vel});
                off_[key] = t + std::min(n.length, L);
            }
    }
    shownPos.store(std::fmod(pos, L), std::memory_order_relaxed);
    lastEnd_ = end;
}

std::string PlayerFx::Status() const
{
    std::lock_guard<std::mutex> lock(mu_);
    char b[64];
    std::snprintf(b, sizeof b, "%zu notes, %g bars", notes_.size(), LoopBeats() / 4);
    return b;
}

std::vector<PlayerFx::Note> PlayerFx::GetNotes() const
{
    std::lock_guard<std::mutex> lock(mu_);
    return notes_;
}

int PlayerFx::QuantizeNotes()
{
    const double q = kGridBeats[std::clamp(int(std::lround(Get(kQuantize))), 0, 3)];
    std::vector<Note> ns = GetNotes();
    int moved = 0;
    for (Note& n : ns) {
        const double s = std::max(0.0, std::round(n.start / q) * q);
        if (std::fabs(s - n.start) > 1e-9) { n.start = s; ++moved; }
    }
    if (moved) SetNotes(std::move(ns));
    return moved;
}

void PlayerFx::SetNotes(std::vector<Note> notes)
{
    for (Note& n : notes) {
        n.start = std::max(0.0, n.start);
        n.length = std::max(1.0 / 64, n.length);
        n.key = std::clamp(n.key, 0, 127);
        n.vel = std::clamp(n.vel, 1, 127);
    }
    std::stable_sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) { return a.start < b.start; });
    if (notes.size() > size_t(kMaxNotes)) notes.resize(size_t(kMaxNotes));
    std::lock_guard<std::mutex> lock(mu_);
    notes_.swap(notes); // (the old list is freed here, on the UI thread)
    autoLen_.store(autoBeats(), std::memory_order_relaxed);
    revision.fetch_add(1, std::memory_order_relaxed);
}

// the notes as text: "start,length,key,velocity" per note, ';' between them
std::string PlayerFx::Data() const
{
    std::lock_guard<std::mutex> lock(mu_);
    std::string o;
    char b[96];
    for (const Note& n : notes_) {
        std::snprintf(b, sizeof b, "%s%.6g,%.6g,%d,%d", o.empty() ? "" : ";", n.start, n.length, n.key, n.vel);
        o += b;
    }
    return o;
}

void PlayerFx::SetData(const std::string& s)
{
    std::vector<Note> notes;
    size_t i = 0;
    while (i < s.size()) {
        const size_t j = std::min(s.find(';', i), s.size());
        Note n{0, .25, 60, 100};
        if (std::sscanf(s.substr(i, j - i).c_str(), "%lf,%lf,%d,%d", &n.start, &n.length, &n.key, &n.vel) == 4) notes.push_back(n);
        i = j + 1;
    }
    SetNotes(std::move(notes));
}

std::unique_ptr<Effect> MakePlayerFx() { return std::make_unique<PlayerFx>(); }

} // namespace daw
