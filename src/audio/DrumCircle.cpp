#include "audio/DrumCircle.h"
#include "audio/DrumSynth.h"
#include <algorithm>
#include <chrono>
#include <random>
#include <string>

namespace daw {

namespace {

constexpr double kRateBeats[] = {.5, 1.0 / 3, .25, 1.0 / 6, .125};
constexpr int kStepChoices[] = {8, 16, 32};
constexpr int kDefaultNotes[DrumCircle::kRings] = {36, 39, 38, 42, 46, 51}; // GM: kick, clap, snare, closed / open hat, ride

// "C-4" = 60 (as the Tracker), with the General MIDI drum name where there is one
std::vector<const char*> noteNames()
{
    static std::vector<std::string> s;
    if (s.empty()) {
        static const char* const kN[12] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};
        for (int k = 0; k < 128; ++k) {
            std::string t = std::string(kN[k % 12]) + (k < 12 ? "_" : std::to_string(k / 12 - 1));
            if (const char* g = DrumPadParams::GmName(k)) t += std::string(" ") + g;
            s.push_back(t);
        }
    }
    std::vector<const char*> out;
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}

std::vector<const char*> stepNames()
{
    static std::vector<std::string> s;
    if (s.empty())
        for (int i = 1; i <= DrumCircle::kMaxSteps; ++i) s.push_back("Step " + std::to_string(i));
    std::vector<const char*> out;
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}

// a preset from one line per ring ('x' a hit, 'X' accented, anything else empty), outer ring first
FxPreset beat(const char* name, std::vector<const char*> rings, std::vector<std::pair<int, float>> extra = {})
{
    FxPreset p{name, {}};
    size_t len = 0;
    for (auto* r : rings) len = std::max(len, std::char_traits<char>::length(r));
    p.values.push_back({DrumCircle::kSteps, len > 16 ? 2.f : len > 8 ? 1.f : 0.f});
    for (auto& e : extra) p.values.push_back(e);
    for (int s = 0; s < DrumCircle::kMaxSteps; ++s) {
        int v = 0;
        for (size_t r = 0; r < rings.size() && r < size_t(DrumCircle::kRings); ++r) {
            const size_t n = std::char_traits<char>::length(rings[r]);
            const char c = size_t(s) < n ? rings[r][s] : '.';
            if (c == 'x') v |= 1 << r;
            if (c == 'X') v |= (1 << r) | (1 << (6 + r));
        }
        p.values.push_back({DrumCircle::kFirstStep + s, float(v)});
    }
    return p;
}

} // namespace

DrumCircle::DrumCircle()
{
    for (auto& h : hit) h.store(false);
    ResetParams();
    NotesReset();
}

const std::vector<ParamInfo>& DrumCircle::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v = {
            {"Steps", K::Choice, 0, 2, 1, "", {"8", "16", "32"}},
            {"Rate", K::Choice, 0, 4, 2, "", {"1/8", "1/8 T", "1/16", "1/16 T", "1/32"}},
            {"Swing", K::Linear, 0, 75, 0, "%"},
            {"Gate", K::Linear, 5, 100, 50, "%"},
            {"Velocity", K::Linear, 1, 127, 100, ""},
            {"Accent vel.", K::Linear, 1, 127, 127, ""},
            {"Trigger", K::Choice, 0, 1, 0, "", {"Song plays", "Key held"}},
        };
        static const char* const kRingNames[kRings] = {"Ring 1", "Ring 2", "Ring 3", "Ring 4", "Ring 5", "Ring 6"};
        const auto notes = noteNames();
        for (int r = 0; r < kRings; ++r) {
            ParamInfo p{kRingNames[r], K::Choice, 0, 127, float(kDefaultNotes[r]), "", notes};
            p.inView = true; // the note buttons
            v.push_back(p);
        }
        const auto names = stepNames();
        for (int i = 0; i < kMaxSteps; ++i) {
            ParamInfo p{names[size_t(i)], K::Linear, 0, 4095, 0, ""};
            p.inView = true; // the circle
            v.push_back(p);
        }
        return v;
    }();
    return ps;
}

// rings: kick, clap, snare, closed hat, open hat, ride (the default notes)
const std::vector<FxPreset>& DrumCircle::Presets() const
{
    static const std::vector<FxPreset> pr = {
        beat("Init (empty)", {"................"}),
        beat("Four on the floor", {"X...x...X...x...", "....x.......x...", "", "..x...x...x...x."}),
        beat("Techno basic", {"X...x...X...x...", "....x.......x...", "", "x.x.x.x.x.x.x.x.", "..x...x...x...x."}),
        beat("Rolling hats", {"X...x...X...x...", "....x.......x...", "", "xxXxxxXxxxXxxxXx", "", "x...x...x...x..."}),
        beat("Minimal", {"X..x..x.X...x...", "", "......x.......x.", "..x...x...x...x."}),
        beat("Broken beat", {"X.....x...x.....", "", "....X.......X..x", "x.xxx.x.x.xxx.x.", "......x.......x."}),
        beat("Electro", {"X......x..x.....", "", "....X.......X...", "x.x.x.x.x.x.x.x."}, {{kSwing, 20}}),
        beat("Hard techno (32)", {"X...x...X...x...X...x...X..xx.x.", "....x.......x.......x.......x...", "",
                                  "..x...x...x...x...x...x...x...x.", "..x...x...x...x...x...x...x.x.x.",
                                  "x.x.x.x.x.x.x.x.x.x.x.x.x.x.x.x."}),
        beat("Breakbeat", {"X.x.......x.....", "", "....X..x.x..X...", "x.x.x.x.x.x.x.x."}, {{kSwing, 15}}),
        beat("Eight step pulse", {"X...x...", "....x...", "", "..x...x."}),
    };
    return pr;
}

int DrumCircle::Steps() const { return kStepChoices[std::clamp(int(std::lround(Get(kSteps))), 0, 2)]; }

int DrumCircle::CellAt(int ring, int step) const
{
    const int v = std::clamp(int(std::lround(Get(kFirstStep + step))), 0, 4095);
    return !((v >> ring) & 1) ? 0 : ((v >> (6 + ring)) & 1) ? 2 : 1;
}

void DrumCircle::SetCellAt(int ring, int step, int c)
{
    int v = std::clamp(int(std::lround(Get(kFirstStep + step))), 0, 4095);
    v &= ~((1 << ring) | (1 << (6 + ring)));
    if (c >= 1) v |= 1 << ring;
    if (c >= 2) v |= 1 << (6 + ring);
    Set(kFirstStep + step, float(v));
}

void DrumCircle::Clear()
{
    for (int s = 0; s < kMaxSteps; ++s) Set(kFirstStep + s, 0);
}

void DrumCircle::Shift(int by)
{
    const int n = Steps();
    float v[kMaxSteps];
    for (int s = 0; s < n; ++s) v[s] = Get(kFirstStep + s);
    for (int s = 0; s < n; ++s) Set(kFirstStep + ((s + by) % n + n) % n, v[s]);
}

// a fresh groove every click: each ring gets a role by its place (the default notes: kick, clap,
// snare, closed hat, open hat, ride), the rings change their notes not
void DrumCircle::Randomize()
{
    std::mt19937 g(std::random_device{}() ^ unsigned(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::uniform_real_distribution<float> u(0, 1);
    const int n = Steps();
    int cells[kRings][kMaxSteps] = {};
    auto on = [&](int r, int s, bool acc) { cells[r][s % n] = acc ? 2 : 1; };
    // kick: four on the floor, sometimes broken, sometimes an extra hit
    const float kickStyle = u(g);
    for (int s = 0; s < n; ++s) {
        if (kickStyle < .6f ? s % 4 == 0 : (s % 4 == 0 && u(g) < .75f) || (s % 2 == 0 && u(g) < .2f)) on(0, s, s % 8 == 0);
        else if (s % 4 == 3 && u(g) < .12f) on(0, s, false);
    }
    if (!cells[0][0]) on(0, 0, true);
    // clap / snare: the backbeat, one of them leads
    const int lead = u(g) < .5f ? 1 : 2;
    for (int s = 4; s < n; s += 8) on(lead, s, u(g) < .3f);
    for (int s = 0; s < n; ++s)
        if (!cells[lead][s] && u(g) < .07f) on(lead, s, false);
    const int other = 3 - lead;
    if (u(g) < .5f) for (int s = 0; s < n; ++s) if (s % 8 == 4 + 2 * (u(g) < .5f) && u(g) < .4f) on(other, s, false);
    // closed hat: offbeats, eighths or sixteenths, accents somewhere
    const float hatStyle = u(g), hatAcc = u(g) * .5f;
    for (int s = 0; s < n; ++s) {
        const bool play = hatStyle < .35f ? s % 4 == 2 : hatStyle < .7f ? s % 2 == 0 : u(g) < .85f;
        if (play) on(3, s, u(g) < hatAcc);
    }
    // open hat: some offbeats
    for (int s = 2; s < n; s += 4)
        if (u(g) < .35f && !cells[3][s]) on(4, s, false);
        else if (u(g) < .2f) { on(4, s, false); cells[3][s] = 0; }
    // ride: sparse, or quarters
    if (u(g) < .4f) for (int s = 0; s < n; s += 4) on(5, s + (u(g) < .5f ? 0 : 2), false);
    for (int s = 0; s < kMaxSteps; ++s) {
        int v = 0;
        for (int r = 0; r < kRings; ++r) {
            if (s < n && cells[r][s]) v |= 1 << r;
            if (s < n && cells[r][s] == 2) v |= 1 << (6 + r);
        }
        Set(kFirstStep + s, float(v));
    }
}

void DrumCircle::NotesReset()
{
    for (int r = 0; r < kRings; ++r) { on_[r] = -1; offAt_[r] = 0; hit[r].store(false, std::memory_order_relaxed); }
    held_ = 0;
    keyClock_ = 0;
    last_ = -1;
    running_ = false;
    shownPos.store(-1, std::memory_order_relaxed);
}

void DrumCircle::release(NoteBuf& out, int r)
{
    if (on_[r] >= 0) out.push({false, on_[r], 0});
    on_[r] = -1;
}

void DrumCircle::releaseAll(NoteBuf& out)
{
    for (int r = 0; r < kRings; ++r) release(out, r);
}

void DrumCircle::Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx)
{
    const int trig = std::clamp(int(std::lround(Get(kTrigger))), 0, 1);
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        if (trig != kTrigKey) { out.push(e); continue; } // Song plays: the keys still play the instrument
        if (e.on) {
            if (held_++ == 0) { releaseAll(out); keyClock_ = 0; last_ = -1; }
        } else held_ = std::max(0, held_ - 1);
    }
    const double blockBeats = frames * std::max(ctx.bpm, 1.0) / (60.0 * rate_);
    double pos;
    bool running;
    if (trig == kTrigKey) { running = held_ > 0; pos = keyClock_; if (running) keyClock_ += blockBeats; }
    else { running = ctx.playing; pos = ctx.beat; }
    if (!running) {
        releaseAll(out);
        last_ = -1;
        shownPos.store(-1, std::memory_order_relaxed);
        for (auto& h : hit) h.store(false, std::memory_order_relaxed);
        return;
    }
    if (last_ >= 0 && std::fabs(pos - last_) > 1e-6) releaseAll(out); // the song jumped (a loop, a seek)
    const double end = pos + blockBeats, eps = 1e-9;
    const int n = Steps();
    const double len = kRateBeats[std::clamp(int(std::lround(Get(kRate))), 0, 4)];
    const double sw = Get(kSwing) / 100.0 * .5; // long-short pairs
    auto start = [&](long k) { return double(k / 2) * 2 * len + (k & 1 ? len * (1 + sw) : 0); };
    const double gate = Get(kGate) / 100.0;
    const int vel = std::clamp(int(Get(kVelocity)), 1, 127), acc = std::clamp(int(Get(kAccent)), 1, 127);
    for (long k = std::max(0L, long(std::floor(pos / len)) - 1); start(k) < end - eps; ++k) {
        const double t = start(k);
        if (t < pos - eps) continue;
        for (int r = 0; r < kRings; ++r)
            if (on_[r] >= 0 && offAt_[r] <= t + eps) release(out, r);
        const int s = int(k % n);
        const double stepLen = (k & 1) ? len * (1 - sw) : len * (1 + sw);
        for (int r = 0; r < kRings; ++r) {
            const int c = CellAt(r, s);
            if (!c) continue;
            release(out, r);
            const int key = std::clamp(Note(r), 0, 127);
            out.push({true, key, c == 2 ? acc : vel});
            on_[r] = key;
            offAt_[r] = t + std::max(gate * stepLen, 1e-4);
        }
    }
    for (int r = 0; r < kRings; ++r) {
        if (on_[r] >= 0 && offAt_[r] < end - eps) release(out, r);
        hit[r].store(on_[r] >= 0, std::memory_order_relaxed);
    }
    last_ = end;
    shownPos.store(float(std::fmod(pos / len, double(n))), std::memory_order_relaxed);
}

std::string DrumCircle::Status() const
{
    const float p = shownPos.load(std::memory_order_relaxed);
    return p < 0 ? std::to_string(Steps()) + " steps" : "step " + std::to_string(int(p) + 1) + "/" + std::to_string(Steps());
}

std::unique_ptr<Effect> MakeDrumCircle() { return std::make_unique<DrumCircle>(); }

} // namespace daw
