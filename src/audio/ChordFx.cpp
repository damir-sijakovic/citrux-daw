// Chord: a note effect; every note also plays up to six more, each Shift (-36..+36 semitones; 0 =
// off) with an amount: in Velocity mode its velocity (% of the played one), in Chance mode how often
// it sounds. Strum: the notes start one after another, upward from the lowest, Strum apart; Tension
// curves the spacing (+: faster and faster, -: slower), Crescendo the velocities along the strum
// (+: louder upward, -: softer). Letting go of the key ends all its notes (strummed ones still to come
// are dropped). Notes that two chords share are counted, so one chord does not cut the other's off.
// Glide (Legato: while the last chord still sounds; Always): a chord slides from the one before: each
// new note from a note of it (Pairing: by position, lowest to lowest...; or the nearest), Glide time
// (or synced to the tempo); a note both share keeps sounding. Notes within 30 ms are one chord (hands
// are not exact). The synths that glide per voice slide (HexWave, Mono, Acid, Oldtimer, Wavetable,
// SoundFont); others just change chord.
#include "audio/Effects.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace daw {

namespace {

class ChordFx : public Effect {
public:
    static constexpr int kShifts = 6;
    enum { kFirstShift, kFirstAmount = kFirstShift + kShifts, kStrum = kFirstAmount + kShifts, kTension, kCrescendo, kMode,
           kGlide, kGlideTime, kGlideSync, kPairing, kCount };
    enum { kVelocityMode, kChanceMode };
    enum { kGlideOff, kGlideLegato, kGlideAlways };
    enum { kByPosition, kNearest };

    const char* TypeId() const override { return "chord"; }
    const char* Name() const override { return "Chord"; }
    bool IsNoteFx() const override { return true; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = [] {
            static const char* const shiftNames[kShifts] = {"Shift 1", "Shift 2", "Shift 3", "Shift 4", "Shift 5", "Shift 6"};
            static const char* const amountNames[kShifts] = {"Amount 1", "Amount 2", "Amount 3", "Amount 4", "Amount 5", "Amount 6"};
            std::vector<ParamInfo> v;
            for (int i = 0; i < kShifts; ++i) v.push_back({shiftNames[i], K::Linear, -36, 36, 0, "st"});
            for (int i = 0; i < kShifts; ++i) v.push_back({amountNames[i], K::Linear, 0, 100, 100, "%"});
            v.push_back({"Strum", K::Linear, 0, 400, 0, "ms"});
            v.push_back({"Tension", K::Linear, -100, 100, 0, "%"});
            v.push_back({"Crescendo", K::Linear, -100, 100, 0, "%"});
            v.push_back({"Mode", K::Choice, 0, 1, 0, "", {"Velocity", "Chance"}});
            v.push_back({"Glide", K::Choice, 0, 2, 0, "", {"Off", "Legato", "Always"}});
            v.push_back({"Glide time", K::Log, 5, 2000, 120, "ms", {}, kGlideSync}); // (greyed while synced)
            v.push_back({"Glide sync", K::Choice, 0, 6, 0, "", {"Off (ms)", "1/32", "1/16", "1/8", "1/4", "1/2", "1 bar"}});
            v.push_back({"Pairing", K::Choice, 0, 1, 0, "", {"By position", "Nearest"}});
            return v;
        }();
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        auto chord = [](std::initializer_list<int> shifts, std::vector<std::pair<int, float>> extra = {}) {
            std::vector<std::pair<int, float>> v;
            int i = 0;
            for (int s : shifts) v.push_back({kFirstShift + i++, float(s)});
            for (auto& e : extra) v.push_back(e);
            return v;
        };
        static const std::vector<FxPreset> pr = {
            {"Major triad", chord({4, 7})},
            {"Minor triad", chord({3, 7})},
            {"Major 7th", chord({4, 7, 11})},
            {"Minor 7th", chord({3, 7, 10})},
            {"Dominant 7th", chord({4, 7, 10})},
            {"Sus4", chord({5, 7})},
            {"Sus2", chord({2, 7})},
            {"Power chord", chord({7, 12})},
            {"Octaves", chord({-12, 12})},
            {"Strummed guitar (major)", chord({4, 7, 12, 16, 19}, {{kStrum, 28}, {kTension, 20}, {kCrescendo, -25}})},
            {"Slow harp roll (minor 9)", chord({3, 7, 10, 14, 19}, {{kStrum, 90}, {kTension, -30}, {kCrescendo, 30}})},
            {"Wide pad", chord({-12, 7, 12, 16, 19}, {{kFirstAmount, 70}, {kFirstAmount + 2, 80}, {kFirstAmount + 4, 60}})},
            {"Sometimes octave / fifth", chord({12, 7}, {{kMode, kChanceMode}, {kFirstAmount, 40}, {kFirstAmount + 1, 25}})},
            {"Liquid chords (minor 7, glide)", chord({3, 7, 10}, {{kGlide, kGlideAlways}, {kGlideTime, 220}})},
            {"Future bass slide (major 9)", chord({4, 7, 11, 14}, {{kGlide, kGlideLegato}, {kGlideTime, 140}, {kFirstShift + 4, -12}})},
            {"Glide only (play your own chords)", {{kGlide, kGlideAlways}, {kGlideTime, 180}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        int n = 0;
        for (int i = 0; i < kShifts; ++i) n += int(std::lround(Get(kFirstShift + i))) != 0;
        return std::to_string(n + 1) + " notes per key";
    }
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override
    {
        std::fill(std::begin(count_), std::end(count_), 0);
        for (auto& g : groups_) g.n = 0;
        nPend_ = 0;
        nCur_ = nBase_ = 0;
        chordAt_ = -1e9;
    }

    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override
    {
        bpm_ = ctx.bpm;
        clock_ += frames;
        // the strummed notes whose time has come
        for (int i = 0; i < nPend_;) {
            Pend& p = pend_[i];
            p.wait -= frames;
            if (p.wait <= 0) {
                start(out, p.key, p.vel, p.glideFrom);
                Group& g = groups_[p.from];
                if (g.n < kMaxGroup) g.key[g.n++] = uint8_t(p.key);
                pend_[i] = pend_[--nPend_];
            } else ++i;
        }
        for (int i = 0; i < in.size(); ++i) {
            const NoteEv& e = in[i];
            if (e.bend) { out.push(e); continue; }
            const int k = std::clamp(e.key, 0, 127);
            if (e.on) noteOn(out, k, e.vel);
            else noteOff(out, k);
        }
    }

private:
    static constexpr int kMaxGroup = kShifts + 1, kMaxPend = 128;
    struct Group { uint8_t key[kMaxGroup]; int n = 0; }; // the notes a played key sounds
    struct Pend { int key, vel, from; double wait; int glideFrom; }; // a strummed note to come

    float glideMs() const
    {
        static const double kBeats[] = {0, .125, .25, .5, 1, 2, 4};
        const int s = std::clamp(int(Get(kGlideSync)), 0, 6);
        return s ? float(kBeats[s] * 60000.0 / std::max(1.0, bpm_)) : Get(kGlideTime);
    }
    void start(NoteBuf& out, int key, int vel, int from = -1)
    {
        if (from == key && count_[key] > 0) { ++count_[key]; return; } // a note both chords share: it keeps sounding
        if (count_[key] > 0) out.push({false, key, 0}); // already sounding (another chord): again
        ++count_[key];
        if (from >= 0 && from != key) out.push({true, key, std::clamp(vel, 1, 127), from, glideMs()}); // slides from `from`
        else out.push({true, key, std::clamp(vel, 1, 127)});
    }
    // where a note of the chord now glides from (-1: no glide): a note of the chord before
    int glideFrom(int key, int rank, int count)
    {
        if (nBase_ == 0) return -1;
        if (int(Get(kPairing)) == kNearest) {
            int best = base_[0];
            for (int i = 1; i < nBase_; ++i)
                if (std::abs(base_[i] - key) < std::abs(best - key)) best = base_[i];
            return best;
        }
        // by position: lowest to lowest ... top to top (other sizes: spread over them)
        const int i = count > 1 ? int(std::lround(double(rank) * (nBase_ - 1) / (count - 1))) : 0;
        return base_[std::clamp(i, 0, nBase_ - 1)];
    }
    void stop(NoteBuf& out, int key)
    {
        if (count_[key] <= 0) return;
        if (--count_[key] == 0) out.push({false, key, 0});
    }

    void noteOn(NoteBuf& out, int k, int vel)
    {
        noteOff(out, k); // (the same key again: its last chord first)
        // the notes: the played one, then every shift that sounds (no doubles), low to high
        struct N { int key; float amount; };
        N notes[kMaxGroup];
        int n = 0;
        notes[n++] = {k, 1.f};
        const bool chance = int(Get(kMode)) == kChanceMode;
        for (int i = 0; i < kShifts; ++i) {
            const int s = int(std::lround(Get(kFirstShift + i)));
            if (s == 0) continue;
            const int key = k + s;
            if (key < 0 || key > 127) continue;
            if (std::any_of(notes, notes + n, [&](const N& x) { return x.key == key; })) continue;
            const float a = Get(kFirstAmount + i) / 100.f;
            if (chance) {
                seed_ = seed_ * 1664525u + 1013904223u;
                if (float(seed_ >> 8) / 16777216.f >= a) continue; // not this time
                notes[n++] = {key, 1.f};
            } else if (a > 0) notes[n++] = {key, a};
        }
        for (int i = 1; i < n; ++i) // low to high (a few notes: insertion)
            for (int j = i; j > 0 && notes[j].key < notes[j - 1].key; --j) std::swap(notes[j], notes[j - 1]);
        // glide: a new chord (30 ms after the last one began) slides from the chord before it
        const int glide = int(Get(kGlide));
        if (clock_ - chordAt_ > .03 * rate_ || nCur_ == 0) {
            nBase_ = 0;
            bool sounding = false;
            for (int i = 0; i < nCur_; ++i) {
                base_[nBase_++] = cur_[i];
                sounding |= count_[cur_[i]] > 0;
            }
            glideNow_ = glide == kGlideAlways || (glide == kGlideLegato && sounding);
            nCur_ = 0;
            chordAt_ = clock_;
        }
        for (int i = 0; i < n; ++i)
            if (nCur_ < kMaxCur) cur_[nCur_++] = notes[i].key;
        std::sort(cur_, cur_ + nCur_);
        // strum: the spacing curved by Tension, velocities along it by Crescendo
        const double strum = Get(kStrum) / 1000.0 * rate_;
        const double ex = std::exp2(-double(Get(kTension)) / 50.0); // + : faster and faster (x^<1)
        const float cres = Get(kCrescendo) / 100.f;
        Group& g = groups_[k];
        g.n = 0;
        for (int i = 0; i < n; ++i) {
            const float t = n > 1 ? float(i) / float(n - 1) : 0.f;
            const float gain = cres >= 0 ? 1 - cres * (1 - t) : 1 + cres * t;
            const int v = int(std::lround(float(vel) * notes[i].amount * std::max(.05f, gain)));
            const double at = n > 1 ? strum * (n - 1) * std::pow(double(t), ex) : 0;
            int from = -1;
            if (glideNow_ && glide != kGlideOff) { // its rank in the chord so far
                const int rank = int(std::lower_bound(cur_, cur_ + nCur_, notes[i].key) - cur_);
                from = glideFrom(notes[i].key, rank, nCur_);
            }
            if (at < 1 || nPend_ >= kMaxPend) {
                start(out, notes[i].key, v, from);
                if (g.n < kMaxGroup) g.key[g.n++] = uint8_t(notes[i].key);
            } else pend_[nPend_++] = {notes[i].key, v, k, at, from};
        }
    }

    void noteOff(NoteBuf& out, int k)
    {
        Group& g = groups_[k];
        for (int i = 0; i < g.n; ++i) stop(out, g.key[i]);
        g.n = 0;
        for (int i = 0; i < nPend_;) // its strummed notes still to come: not any more
            if (pend_[i].from == k) pend_[i] = pend_[--nPend_];
            else ++i;
    }

    static constexpr int kMaxCur = 32;
    int rate_ = 48000;
    double bpm_ = 120, clock_ = 0, chordAt_ = -1e9; // samples; when the chord now began
    int cur_[kMaxCur] = {}, nCur_ = 0;  // the chord now (its keys, sorted)
    int base_[kMaxCur] = {}, nBase_ = 0; // the chord before: what this one glides from
    bool glideNow_ = false;
    int count_[128] = {};
    Group groups_[128];
    Pend pend_[kMaxPend];
    int nPend_ = 0;
    uint32_t seed_ = 0x6a09e667u;
};

} // namespace

std::unique_ptr<Effect> MakeChordFx() { return std::make_unique<ChordFx>(); }

} // namespace daw
