// note effects: Arpeggiator, Note Glide, Note Random (split out of Effects.cpp; registered there in EffectTypes).
#include "audio/Effects.h"
#include "audio/FxUtil.h"
#include "NoteNames.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace daw {

using namespace fx;

namespace {

/* ------------------------------------------------------------ note effects */

// Arpeggiator: plays the held notes one after another (or as a chord) at a tempo-synced rate.
// While the song plays the steps sit on the beat grid; when stopped it runs from the first key.
// Gate 100 % ties the notes (the next one starts before the previous ends), so a Note Glide
// after it slides between them.
class Arpeggiator : public Effect {
public:
    enum { kRate, kPattern, kOctaves, kGate, kSwing, kVelMode, kVelocity, kLatch };
    enum Pattern { Up, Down, UpDown, DownUp, Random, AsPlayed, Chord };

    const char* TypeId() const override { return "arp"; }
    const char* Name() const override { return "Arpeggiator"; }
    bool IsNoteFx() const override { return true; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Rate", K::Choice, 0, 5, 3, "", {"1/4", "1/8", "1/8 T", "1/16", "1/16 T", "1/32"}},
            {"Pattern", K::Choice, 0, 6, 0, "", {"Up", "Down", "Up-Down", "Down-Up", "Random", "As played", "Chord"}},
            {"Octaves", K::Choice, 0, 3, 0, "", {"1", "2", "3", "4"}},
            {"Gate", K::Linear, 10, 100, 60, "%"},
            {"Swing", K::Linear, 0, 75, 0, "%"},
            {"Velocity", K::Choice, 0, 1, 0, "", {"As played", "Fixed"}},
            {"Fixed vel.", K::Linear, 1, 127, 100, ""},
            {"Latch", K::Toggle, 0, 1, 0},
        };
        return ps;
    }
    void Prepare(int rate) override { rate_ = rate; NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override { nHeld_ = down_ = nSound_ = 0; step_ = 0; running_ = false; clock_ = 0; offIn_ = -1; }

    void Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx) override
    {
        const bool latch = Get(kLatch) >= .5f;
        for (int i = 0; i < in.size(); ++i) {
            const NoteEv& e = in[i];
            if (e.on) {
                if (latch && down_ == 0) nHeld_ = 0; // latched: a new chord replaces the old one
                ++down_;
                if (find(e.key) < 0 && nHeld_ < kMaxHeld) held_[nHeld_++] = {e.key, e.vel, ++order_};
            } else {
                down_ = std::max(0, down_ - 1);
                if (!latch) remove(e.key);
            }
        }
        if (!latch && down_ == 0) nHeld_ = 0;
        if (nHeld_ == 0) { // nothing to play
            releaseAll(out);
            running_ = false;
            step_ = 0;
            return;
        }
        static const double kStep[6] = {1, .5, 1.0 / 3, .25, 1.0 / 6, .125}; // beats
        const double step = kStep[std::clamp(int(Get(kRate)), 0, 5)];
        const double spb = rate_ * 60.0 / std::max(ctx.bpm, 1.0); // samples per beat
        const double swing = Get(kSwing) / 100.0 * .5;           // odd steps come later by this share of a step
        // a running note ends at its gate time (unless tied: gate 100 %)
        if (offIn_ >= 0) {
            offIn_ -= frames;
            if (offIn_ < 0) releaseAll(out);
        }
        bool fire = false;
        if (!running_) { running_ = true; fire = true; clock_ = 0; } // start at once
        else if (ctx.playing) { // step boundaries on the song grid
            const double a = ctx.beat, b = a + frames / spb;
            const long k0 = long(std::floor(a / step)) - 1;
            for (long k = k0; k <= k0 + 3; ++k) {
                const double t = k * step + ((k & 1) ? swing * step : 0);
                if (t >= a && t < b) fire = true;
            }
        } else { // free clock
            clock_ += frames;
            const double len = step * spb * ((step_ & 1) ? 1 + 2 * swing : 1 - 2 * swing) ; // long-short pairs
            if (clock_ >= std::max(len, 1.0)) { clock_ -= len; fire = true; }
        }
        if (!fire) return;
        playStep(out, step * spb);
    }

private:
    static constexpr int kMaxHeld = 32;
    struct Held { int key, vel; unsigned order; };

    int find(int key) const
    {
        for (int i = 0; i < nHeld_; ++i)
            if (held_[i].key == key) return i;
        return -1;
    }
    void remove(int key)
    {
        const int i = find(key);
        if (i < 0) return;
        for (int k = i; k + 1 < nHeld_; ++k) held_[k] = held_[k + 1];
        --nHeld_;
    }
    void releaseAll(NoteBuf& out)
    {
        for (int i = 0; i < nSound_; ++i) out.push({false, sound_[i], 0});
        nSound_ = 0;
        offIn_ = -1;
    }
    void playStep(NoteBuf& out, double stepSamples)
    {
        const int pattern = std::clamp(int(Get(kPattern)), 0, 6), octaves = std::clamp(int(Get(kOctaves)), 0, 3) + 1;
        const bool fixedVel = Get(kVelMode) >= .5f;
        const int fixed = int(Get(kVelocity));
        // the notes of one cycle: by pitch (or in the order played), repeated per octave
        Held sorted[kMaxHeld];
        std::copy(held_, held_ + nHeld_, sorted);
        if (pattern == AsPlayed) std::sort(sorted, sorted + nHeld_, [](const Held& a, const Held& b) { return a.order < b.order; });
        else std::sort(sorted, sorted + nHeld_, [](const Held& a, const Held& b) { return a.key < b.key; });
        Held seq[kMaxHeld * 4];
        int n = 0;
        for (int o = 0; o < octaves; ++o)
            for (int i = 0; i < nHeld_; ++i)
                if (sorted[i].key + 12 * o <= 127) seq[n++] = {sorted[i].key + 12 * o, sorted[i].vel, 0};
        if (n == 0) return;
        int next[kMaxHeld];
        int count = 0;
        if (pattern == Chord) { // the whole chord, moving up an octave each step
            const int o = int(step_ % unsigned(octaves));
            for (int i = 0; i < nHeld_ && count < kMaxHeld; ++i)
                if (sorted[i].key + 12 * o <= 127) next[count++] = i;
            for (int i = 0; i < count; ++i) next[i] = next[i] + o * nHeld_; // index into seq
        } else {
            int idx;
            const unsigned s = step_;
            const int period = std::max(1, 2 * n - 2);
            switch (pattern) {
            case Down: idx = n - 1 - int(s % unsigned(n)); break;
            case UpDown: { const int p = int(s % unsigned(period)); idx = n == 1 ? 0 : p < n ? p : period - p; break; }
            case DownUp: { const int p = int(s % unsigned(period)); idx = n == 1 ? 0 : n - 1 - (p < n ? p : period - p); break; }
            case Random: rng_ = rng_ * 1664525u + 1013904223u; idx = int((rng_ >> 8) % unsigned(n)); break;
            default: idx = int(s % unsigned(n)); break; // Up, As played
            }
            next[count++] = idx;
        }
        ++step_;
        const bool tie = Get(kGate) >= 99.5f;
        if (!tie) releaseAll(out); // gate < 100 %: the previous note is over (normally already)
        int old[kMaxHeld], nOld = 0;
        if (tie) { std::copy(sound_, sound_ + nSound_, old); nOld = nSound_; }
        nSound_ = 0;
        for (int i = 0; i < count; ++i) {
            const Held& h = seq[std::min(next[i], n - 1)];
            out.push({true, h.key, fixedVel ? fixed : h.vel});
            sound_[nSound_++] = h.key;
        }
        for (int i = 0; i < nOld; ++i) { // tied: the old note ends after the new one started
            bool still = false;
            for (int k = 0; k < nSound_; ++k) still |= sound_[k] == old[i];
            if (!still) out.push({false, old[i], 0});
        }
        offIn_ = tie ? -1 : Get(kGate) / 100.0 * stepSamples;
    }

    int rate_ = 48000;
    Held held_[kMaxHeld];
    int nHeld_ = 0, down_ = 0;
    unsigned order_ = 0, step_ = 0, rng_ = 12345;
    int sound_[kMaxHeld];
    int nSound_ = 0;
    bool running_ = false;
    double clock_ = 0, offIn_ = -1;
};

// Note Glide: makes the channel monophonic and slides the pitch from note to note. Legato: only
// when the new note starts while the previous is still held; Always: from the last note played.
// Releasing the newest key slides back to the one still held (mono-synth style).
class NoteGlide : public Effect {
public:
    enum { kTime, kSync, kMode };

    const char* TypeId() const override { return "glide"; }
    const char* Name() const override { return "Note Glide"; }
    bool IsNoteFx() const override { return true; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"Time", K::Log, 5, 2000, 120, "ms", {}, kSync},
            {"Sync", K::Choice, 0, 4, 0, "", {"Off", "1/32", "1/16", "1/8", "1/4"}},
            {"Mode", K::Choice, 0, 1, 0, "", {"Legato", "Always"}},
        };
        return ps;
    }
    void Prepare(int) override { NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override { n_ = 0; sounding_ = -1; last_ = -1; }

    void Notes(const NoteBuf& in, NoteBuf& out, int, const FxContext& ctx) override
    {
        static const double kBeats[5] = {0, .125, .25, .5, 1};
        const int sync = std::clamp(int(Get(kSync)), 0, 4);
        const float ms = sync ? float(kBeats[sync] * 60000.0 / std::max(ctx.bpm, 1.0)) : Get(kTime);
        const bool always = Get(kMode) >= .5f;
        for (int i = 0; i < in.size(); ++i) {
            const NoteEv& e = in[i];
            if (e.on) {
                remove(e.key);
                if (n_ < kMax) stack_[n_++] = {e.key, e.vel};
                NoteEv o = e;
                if (sounding_ >= 0) { o.from = sounding_; o.glideMs = ms; }        // legato slide
                else if (always && last_ >= 0) { o.from = last_; o.glideMs = ms; } // slide from the last note
                out.push(o);
                sounding_ = last_ = e.key;
            } else {
                remove(e.key);
                if (e.key != sounding_) continue; // a key that was glided away from: nothing sounds there
                if (n_ > 0) { // back to the newest key still held
                    const Key k = stack_[n_ - 1];
                    out.push({true, k.key, k.vel, sounding_, ms});
                    sounding_ = last_ = k.key;
                } else {
                    out.push({false, e.key, 0});
                    sounding_ = -1;
                }
            }
        }
    }

private:
    static constexpr int kMax = 32;
    struct Key { int key, vel; };
    void remove(int key)
    {
        for (int i = 0; i < n_; ++i)
            if (stack_[i].key == key) { for (int k = i; k + 1 < n_; ++k) stack_[k] = stack_[k + 1]; --n_; return; }
    }
    Key stack_[kMax];
    int n_ = 0, sounding_ = -1, last_ = -1;
};

/* ------------------------------------------------------------ note random */

// Note Random: each note has a Chance of moving by a random step (1..Choices) times Interval
// semitones; Mode Random picks the step at random, Alt goes through the steps in order. Sign:
// up (Add), down (Sub) or either (Bi; in Alt mode it alternates). A note-off ends the note its
// key started, wherever it went. The header shows the last move.
class NoteRandom : public Effect {
public:
    enum { kChance, kChoices, kInterval, kMode, kSign };

    NoteRandom() { NotesReset(); }
    const char* TypeId() const override { return "noterandom"; }
    const char* Name() const override { return "Note Random"; }
    bool IsNoteFx() const override { return true; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<const char*> counts = [] {
            static std::vector<std::string> n;
            std::vector<const char*> out;
            for (int i = 1; i <= 24; ++i) n.push_back(std::to_string(i));
            for (const auto& s : n) out.push_back(s.c_str());
            return out;
        }();
        static const std::vector<const char*> steps = [] {
            static std::vector<std::string> n;
            std::vector<const char*> out;
            for (int i = 1; i <= 24; ++i) n.push_back(std::to_string(i) + (i == 12 ? " st (octave)" : i == 7 ? " st (fifth)" : " st"));
            for (const auto& s : n) out.push_back(s.c_str());
            return out;
        }();
        static const std::vector<ParamInfo> ps = {
            {"Chance", K::Linear, 0, 100, 50, "%"},
            {"Choices", K::Choice, 0, 23, 0, "", counts},
            {"Interval", K::Choice, 0, 23, 11, "", steps},
            {"Mode", K::Choice, 0, 1, 0, "", {"Random", "Alt"}},
            {"Sign", K::Choice, 0, 2, 0, "", {"Add", "Sub", "Bi"}},
        };
        return ps;
    }
    const std::vector<FxPreset>& Presets() const override
    {
        static const std::vector<FxPreset> pr = {
            {"Octave up sometimes", {{kChance, 30}, {kChoices, 0}, {kInterval, 11}, {kSign, 0}}},
            {"Octave jumps both ways", {{kChance, 40}, {kChoices, 0}, {kInterval, 11}, {kSign, 2}}},
            {"Fifths and octaves", {{kChance, 50}, {kChoices, 1}, {kInterval, 6}, {kSign, 0}}},
            {"Wide random (2 octaves)", {{kChance, 70}, {kChoices, 23}, {kInterval, 0}, {kSign, 2}}},
            {"Alternating octave", {{kChance, 100}, {kChoices, 0}, {kInterval, 11}, {kMode, 1}, {kSign, 2}}},
            {"Climbing steps", {{kChance, 100}, {kChoices, 3}, {kInterval, 1}, {kMode, 1}, {kSign, 0}}},
            {"Subtle humanize (semitones)", {{kChance, 15}, {kChoices, 1}, {kInterval, 0}, {kSign, 2}}},
        };
        return pr;
    }
    std::string Status() const override
    {
        const int m = last_.load(std::memory_order_relaxed);
        return m > 0 ? "+" + std::to_string(m) : m < 0 ? "\xe2\x88\x92" + std::to_string(-m) : std::string("0");
    }
    void Prepare(int) override { NotesReset(); }
    void Process(float*, int, const FxContext&) override {}
    void NotesReset() override
    {
        for (int& k : map_) k = -1;
        step_ = 0;
        flip_ = false;
        last_ = 0;
    }

    void Notes(const NoteBuf& in, NoteBuf& out, int, const FxContext&) override
    {
        const float chance = Get(kChance) / 100.f;
        const int choices = int(Get(kChoices)) + 1, interval = int(Get(kInterval)) + 1;
        const bool alt = Get(kMode) >= .5f;
        const int sign = int(Get(kSign));
        for (int i = 0; i < in.size(); ++i) {
            const NoteEv& e = in[i];
            if (e.key < 0 || e.key > 127) { out.push(e); continue; }
            if (!e.on) { // the note this key started
                NoteEv o = e;
                if (map_[e.key] >= 0) o.key = map_[e.key];
                map_[e.key] = -1;
                out.push(o);
                continue;
            }
            if (map_[e.key] >= 0) out.push({false, map_[e.key], 0}); // the key again: its last note ends first
            int move = 0;
            if (random() < chance) {
                int k;
                if (alt) { k = step_ % choices + 1; ++step_; }
                else k = 1 + int(random() * float(choices)) % choices;
                int s = sign == 0 ? 1 : sign == 1 ? -1 : 0;
                if (s == 0) {
                    if (alt) { s = flip_ ? -1 : 1; flip_ = !flip_; }
                    else s = random() < .5f ? 1 : -1;
                }
                move = s * k * interval;
                if (e.key + move < 0 || e.key + move > 127) move = 0; // off the keyboard: stays
            }
            NoteEv o = e;
            o.key = e.key + move;
            o.from = o.from >= 0 ? o.from + move : -1; // a glide comes with it
            map_[e.key] = o.key;
            last_.store(move, std::memory_order_relaxed);
            out.push(o);
        }
    }

private:
    float random()
    {
        seed_ = seed_ * 1664525u + 1013904223u;
        return float(seed_ >> 8) / 16777216.f; // 0..1
    }
    int map_[128];
    int step_ = 0;
    bool flip_ = false;
    uint32_t seed_ = 0x9e3779b9u;
    std::atomic<int> last_{0};
};


} // namespace

std::unique_ptr<Effect> MakeArpeggiator() { return std::make_unique<Arpeggiator>(); }
std::unique_ptr<Effect> MakeNoteGlide() { return std::make_unique<NoteGlide>(); }
std::unique_ptr<Effect> MakeNoteRandom() { return std::make_unique<NoteRandom>(); }

} // namespace daw
