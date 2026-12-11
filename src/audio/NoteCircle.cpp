#include "audio/NoteCircle.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>

namespace daw {

namespace {
const char* const kTurns[] = {"1/2 bar", "1 bar", "2 bars", "4 bars", "8 bars", "16 bars"};
constexpr double kTurnBeats[] = {2, 4, 8, 16, 32, 64};
const char* const kOctaves[] = {"C1", "C2", "C3", "C4", "C5", "C6", "C7"};
const char* const kGrids[] = {"Off", "1/32", "1/16", "1/8", "1/4"};
constexpr double kGridBeats[] = {0, .125, .25, .5, 1};
constexpr float kTwoPi = 6.28318530718f;
} // namespace

NoteCircle::NoteCircle()
{
    for (auto& c : cells_) c.store(0);
    for (auto& s : sounding) s.store(false);
    ResetParams();
    NotesReset();
}

const std::vector<ParamInfo>& NoteCircle::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Rings", K::Linear, 2, kMaxRings, 4, ""},
        {"Lowest", K::Choice, 0, 6, 1, "", std::vector<const char*>(kOctaves, kOctaves + 7)},
        {"Turn", K::Choice, 0, 5, 2, "", std::vector<const char*>(kTurns, kTurns + 6)},
        {"Direction", K::Choice, 0, 1, 0, "", {"Clockwise", "Counter-clockwise"}},
        {"Offset", K::Linear, 0, 360, 0, "°"},
        {"Trigger", K::Choice, 0, 2, 0, "", {"Song plays", "Key held", "Always"}},
        {"Quantize", K::Choice, 0, 4, 2, "", std::vector<const char*>(kGrids, kGrids + 5)},
        {"Velocity", K::Linear, 1, 127, 100, ""},
        {"Max notes", K::Linear, 1, 16, 8, ""},
    };
    return ps;
}

bool NoteCircle::IsBlack(int s) { return s == 1 || s == 3 || s == 6 || s == 8 || s == 10; }

// a ring is a piano keyboard bent round: 7 white keys around, the 5 black keys in its outer part
int NoteCircle::KeyAt(int rings, float angle01, float radius01)
{
    if (radius01 < 0 || radius01 >= 1) return -1;
    const float rr = radius01 * float(rings);
    const int ring = std::min(rings - 1, int(rr));
    const float depth = rr - float(ring); // 0 inner edge of the ring .. 1 outer
    if (depth < .04f || depth > .96f) return -1; // the gaps between the rings
    static const int kWhite[7] = {0, 2, 4, 5, 7, 9, 11};
    static const int kBlackAfter[7] = {1, 3, -1, 6, 8, 10, -1}; // the black key after each white one
    const float w = angle01 * 7, frac = w - std::floor(w);
    const int white = int(w) % 7;
    if (depth > .42f) { // the black keys' part: near a boundary between two white keys
        if (frac > .7f && kBlackAfter[white] >= 0) return ring * 12 + kBlackAfter[white];
        const int before = (white + 6) % 7;
        if (frac < .3f && kBlackAfter[before] >= 0) return ring * 12 + kBlackAfter[before];
    }
    return ring * 12 + kWhite[white];
}

void NoteCircle::buildOwners(int rings)
{
    ownerRings_ = rings;
    for (int a = 0; a < kAngles; ++a)
        for (int r = 0; r < kRadii; ++r)
            owner_[a][r] = int8_t(KeyAt(rings, (a + .5f) / kAngles, (r + .5f) / kRadii));
}

void NoteCircle::NotesReset()
{
    for (int& k : on_) k = -1;
    for (auto& s : sounding) s.store(false, std::memory_order_relaxed);
    held_ = 0;
    keyClock_ = freeClock_ = 0;
    lastStep_ = -1;
}

void NoteCircle::releaseAll(NoteBuf& out)
{
    for (int k = 0; k < kMaxKeys; ++k)
        if (on_[k] >= 0) { out.push({false, on_[k], 0}); on_[k] = -1; sounding[k].store(false, std::memory_order_relaxed); }
    lastStep_ = -1;
}

void NoteCircle::Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx)
{
    const int trig = std::clamp(int(Get(kTrigger)), 0, 2);
    // the keys: in Key held mode they start the disc and transpose it; otherwise they pass through
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        if (trig != kTrigKey) { out.push(e); continue; }
        if (e.on) { if (held_++ == 0) keyClock_ = 0; root_ = e.key; }
        else held_ = std::max(0, held_ - 1);
    }
    const double beats = frames / (rate_ * 60.0 / std::max(ctx.bpm, 1.0));
    double pos; // beats into the disc's time
    bool running;
    switch (trig) {
    case kTrigKey: running = held_ > 0; pos = keyClock_; keyClock_ += beats; break;
    case kTrigAlways: running = true; pos = ctx.playing ? ctx.beat : freeClock_; freeClock_ = pos + beats; break;
    default: running = ctx.playing; pos = ctx.beat; break;
    }
    const double turnBeats = kTurnBeats[std::clamp(int(Get(kTurn)), 0, 5)];
    const double dir = Get(kDirection) >= .5f ? -1 : 1;
    double turn = std::fmod(dir * pos / turnBeats + Get(kOffset) / 360.0, 1.0);
    if (turn < 0) turn += 1;
    shownTurn.store(float(turn), std::memory_order_relaxed);
    if (!running) { releaseAll(out); return; }
    // the grid: the keys are looked at once per step (Off: every block)
    const double grid = kGridBeats[std::clamp(int(Get(kQuantize)), 0, 4)];
    if (grid > 0) {
        const long step = long(std::floor(pos / grid + 1e-9));
        if (step == lastStep_) return;
        lastStep_ = step;
        double t = std::fmod(dir * (double(step) * grid) / turnBeats + Get(kOffset) / 360.0, 1.0); // the disc at the step's start
        turn = t < 0 ? t + 1 : t;
    }
    const int rings = std::clamp(int(std::lround(Get(kRings))), 2, kMaxRings);
    if (rings != ownerRings_) buildOwners(rings);
    // how much of each key the drawing covers now: screen angle a shows the drawing's angle a - turn
    int cover[kMaxKeys] = {};
    const int shift = int(std::lround(turn * kAngles)) % kAngles;
    for (int a = 0; a < kAngles; ++a) {
        uint64_t m = cells_[(a - shift + kAngles) % kAngles].load(std::memory_order_relaxed);
        while (m) {
            const int r = __builtin_ctzll(m);
            m &= m - 1;
            const int k = owner_[a][r];
            if (k >= 0) ++cover[k];
        }
    }
    // the most covered keys, up to Max notes (a key needs a little of itself covered)
    const int maxNotes = std::clamp(int(std::lround(Get(kMaxNotes))), 1, 16);
    bool want[kMaxKeys] = {};
    for (int n = 0; n < maxNotes; ++n) {
        int best = -1;
        for (int k = 0; k < rings * 12; ++k)
            if (!want[k] && cover[k] >= 3 && (best < 0 || cover[k] > cover[best])) best = k;
        if (best < 0) break;
        want[best] = true;
    }
    const int transpose = trig == kTrigKey ? root_ - 60 : 0;
    const int vel = std::clamp(int(Get(kVelocity)), 1, 127);
    for (int k = 0; k < kMaxKeys; ++k) {
        if (on_[k] >= 0 && !want[k]) { out.push({false, on_[k], 0}); on_[k] = -1; }
        else if (on_[k] < 0 && want[k]) {
            const int key = FirstKey() + k + transpose;
            if (key < 0 || key > 127) continue;
            on_[k] = key;
            out.push({true, key, vel});
        }
        sounding[k].store(on_[k] >= 0, std::memory_order_relaxed);
    }
}

std::string NoteCircle::Status() const
{
    int n = 0;
    for (const auto& s : sounding) n += s.load(std::memory_order_relaxed);
    return std::to_string(n) + (n == 1 ? " note" : " notes");
}

void NoteCircle::Clear()
{
    for (auto& c : cells_) c.store(0, std::memory_order_relaxed);
}

// a few random shapes: blobs, arcs along a ring, spokes across the rings
void NoteCircle::Randomize()
{
    std::random_device rd;
    std::mt19937 g(rd() ^ unsigned(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::uniform_real_distribution<float> u(0, 1);
    uint64_t grid[kAngles] = {};
    auto stampDisc = [&](float x, float y, float rad) { // in the disc's unit coordinates (radius 1)
        for (int a = 0; a < kAngles; ++a) {
            const float th = (a + .5f) / kAngles * kTwoPi;
            for (int r = 0; r < kRadii; ++r) {
                const float rr = kInner + (1 - kInner) * (r + .5f) / kRadii;
                const float px = rr * std::sin(th), py = -rr * std::cos(th);
                if ((px - x) * (px - x) + (py - y) * (py - y) <= rad * rad) grid[a] |= uint64_t(1) << r;
            }
        }
    };
    const int shapes = 3 + int(u(g) * 5);
    for (int s = 0; s < shapes; ++s) {
        const float kind = u(g);
        if (kind < .45f) { // a blob
            const float th = u(g) * kTwoPi, rr = kInner + (1 - kInner) * u(g);
            stampDisc(rr * std::sin(th), -rr * std::cos(th), .05f + .1f * u(g));
        } else if (kind < .8f) { // an arc along a ring
            const float r0 = u(g), len = .05f + .25f * u(g), a0 = u(g);
            const int rlo = std::clamp(int(r0 * kRadii), 0, kRadii - 1), rhi = std::min(kRadii - 1, rlo + 2 + int(u(g) * 5));
            uint64_t mask = 0;
            for (int r = rlo; r <= rhi; ++r) mask |= uint64_t(1) << r;
            for (int a = int(a0 * kAngles); a < int((a0 + len) * kAngles); ++a) grid[a % kAngles] |= mask;
        } else { // a spoke across the rings
            const int a0 = int(u(g) * kAngles), w = 4 + int(u(g) * 14);
            const int rlo = int(u(g) * kRadii * .5f), rhi = std::min(kRadii - 1, rlo + 10 + int(u(g) * kRadii * .5f));
            uint64_t mask = 0;
            for (int r = rlo; r <= rhi; ++r) mask |= uint64_t(1) << r;
            for (int a = a0; a < a0 + w; ++a) grid[a % kAngles] |= mask;
        }
    }
    for (int a = 0; a < kAngles; ++a) cells_[a].store(grid[a], std::memory_order_relaxed);
}

// the drawing as text: run lengths of the bits (angle by angle, radius cell 0 first), alternately
// empty / drawn, base 36, '.' between them
std::string NoteCircle::Data() const
{
    std::string o;
    bool cur = false;
    long run = 0;
    auto flush = [&] {
        char b[16];
        int n = 0;
        long v = run;
        do { const int d = int(v % 36); b[n++] = char(d < 10 ? '0' + d : 'a' + d - 10); v /= 36; } while (v);
        if (!o.empty()) o += '.';
        while (n) o += b[--n];
    };
    for (int a = 0; a < kAngles; ++a) {
        const uint64_t m = cells_[a].load(std::memory_order_relaxed);
        for (int r = 0; r < kRadii; ++r) {
            const bool bit = (m >> r) & 1;
            if (bit != cur) { flush(); cur = bit; run = 0; }
            ++run;
        }
    }
    if (cur) flush(); // (a trailing empty run is implied)
    return o == "0" || o.empty() ? std::string() : o;
}

void NoteCircle::SetData(const std::string& s)
{
    uint64_t grid[kAngles] = {};
    long pos = 0;
    bool cur = false;
    size_t i = 0;
    while (i <= s.size() && !s.empty()) {
        const size_t j = std::min(s.find('.', i), s.size());
        const long run = std::strtol(s.substr(i, j - i).c_str(), nullptr, 36);
        if (cur)
            for (long p = pos; p < pos + run && p < long(kAngles) * kRadii; ++p) grid[p / kRadii] |= uint64_t(1) << (p % kRadii);
        pos += run;
        cur = !cur;
        i = j + 1;
    }
    for (int a = 0; a < kAngles; ++a) cells_[a].store(grid[a], std::memory_order_relaxed);
}

std::unique_ptr<Effect> MakeNoteCircle() { return std::make_unique<NoteCircle>(); }

} // namespace daw
