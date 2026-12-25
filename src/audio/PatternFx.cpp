#include "audio/PatternFx.h"
#include <algorithm>
#include <chrono>
#include <random>
#include <cctype>
#include <cmath>
#include <string>

namespace daw {

namespace {

const char* const kNames[13] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B", "C^"};

std::vector<const char*> stepNames()
{
    static std::vector<std::string> s;
    std::vector<const char*> out;
    if (s.empty())
        for (int i = 1; i <= PatternFx::kSteps; ++i) s.push_back("Step " + std::to_string(i));
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}

// A pattern written as text, for the presets: one token per step.
//   C C# D ... B, C^ (C hi); after the name: u (octave up) d (down) a (accent) s (slide into the next)
//   - rest, ~ tie
std::vector<std::pair<int, float>> pattern(const char* text, int length = 16, std::vector<std::pair<int, float>> extra = {})
{
    std::vector<std::pair<int, float>> v = {{PatternFx::kLength, length == 32 ? 1.f : 0.f}};
    for (auto& e : extra) v.push_back(e);
    std::string t(text);
    int i = 0;
    size_t p = 0;
    while (p < t.size() && i < PatternFx::kSteps) {
        while (p < t.size() && t[p] == ' ') ++p;
        if (p >= t.size()) break;
        size_t q = t.find(' ', p);
        if (q == std::string::npos) q = t.size();
        const std::string tok = t.substr(p, q - p);
        p = q;
        PatternFx::Step s;
        if (tok == "-") s.time = PatternFx::kRest;
        else if (tok == "~") s.time = PatternFx::kTie;
        else {
            size_t k = 1;
            int note = std::string("C D EF G A B").find(tok[0]); // white keys: C=0 D=2 E=4 F=5 G=7 A=9 B=11
            if (k < tok.size() && tok[k] == '#') { ++note; ++k; }
            if (k < tok.size() && tok[k] == '^') { note = 12; ++k; }
            s.note = std::clamp(note, 0, 12);
            for (; k < tok.size(); ++k) {
                if (tok[k] == 'u') s.octave = 2;
                if (tok[k] == 'd') s.octave = 0;
                if (tok[k] == 'a') s.accent = true;
                if (tok[k] == 's') s.slide = true;
            }
        }
        v.push_back({PatternFx::kFirstStep + i, PatternFx::Encode(s)});
        ++i;
    }
    for (; i < PatternFx::kSteps; ++i) v.push_back({PatternFx::kFirstStep + i, PatternFx::Encode(PatternFx::Step{})});
    return v;
}

} // namespace

PatternFx::Step PatternFx::Decode(float v)
{
    int x = std::clamp(int(std::lround(v)), 0, 467);
    Step s;
    s.note = x % 13; x /= 13;
    s.octave = x % 3; x /= 3;
    s.accent = x % 2; x /= 2;
    s.slide = x % 2; x /= 2;
    s.time = std::min(x, 2);
    return s;
}

float PatternFx::Encode(const Step& s)
{
    return float(std::clamp(s.note, 0, 12) + 13 * (std::clamp(s.octave, 0, 2) + 3 * (int(s.accent) + 2 * (int(s.slide) + 2 * std::clamp(s.time, 0, 2)))));
}

PatternFx::PatternFx() { NotesReset(); }

const std::vector<ParamInfo>& PatternFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v = {
            {"Length", K::Choice, 0, 1, 0, "", {"16", "32"}},
            {"Rate", K::Choice, 0, 4, 2, "", {"1/8", "1/8 T", "1/16", "1/16 T", "1/32"}},
            {"Swing", K::Linear, 0, 75, 0, "%"},
            {"Gate", K::Linear, 10, 100, 55, "%"},
            {"Velocity", K::Linear, 1, 127, 90, ""},
            {"Accent vel.", K::Linear, 1, 127, 127, ""},
            {"Slide time", K::Log, 10, 500, 60, "ms"},
            {"Mode", K::Choice, 0, 1, 0, "", {"Transpose", "Fixed"}},
            {"Base", K::Choice, 0, 5, 2, "", {"C1", "C2", "C3", "C4", "C5", "C6"}},
            {"Latch", K::Toggle, 0, 1, 0},
        };
        // (the steps come next, then Trigger: its index is after them, see the header)
        const auto names = stepNames();
        for (int i = 0; i < kSteps; ++i) {
            ParamInfo p{names[size_t(i)], K::Linear, 0, 467, Encode(Step{}), ""};
            p.inView = true; // edited in the grid
            v.push_back(p);
        }
        v.push_back({"Trigger", K::Choice, 0, 2, 0, "", {"Key held", "Song plays", "Always"}});
        v.push_back({"Sync", K::Toggle, 0, 1, 0});
        return v;
    }();
    return ps;
}

const std::vector<FxPreset>& PatternFx::Presets() const
{
    static const std::vector<FxPreset> pr = {
        {"Init (C on every step)", pattern("")},
        {"Acid roll", pattern("Ca C C^s D# C ~ Gs F# Cda C Cs D#a F G ~ A#us C")},
        {"Octave bounce", pattern("Ca Cu C Cu Ca Cu C Cus Ca Cu C Cu Ca Cu Cs Cu")},
        {"Slide climber", pattern("Ca Ds D#s F Gs A#s C^a ~ Cd - C D#a - Fs G A#a G")},
        {"Offbeat stab", pattern("- Ca - C - Ca - Cs - Ca - C - D#a - Cs")},
        {"Rolling minor (32)", pattern("Ca C D#s F C ~ A#ds C Ca Cu C D#a Fs Gs F D# "
                                       "Ca C D#s F Gs ~ A#a G Fa D#s C ~ - A#da C Cs", 32)},
        {"Dark pulse", pattern("Cda Cd Cd C#ds Cda Cd - Cd Cda Cd C#ds Cd Cda - Cd Cds")},
        {"Fixed: E minor run", pattern("Ea G A Bs C^ B A G Ea ~ Ds E Gs A Bs E", 16, {{kMode, kFixed}, {kBase, 1}})},
    };
    return pr;
}

std::string PatternFx::Status() const
{
    const int p = playing.load();
    std::string s = int(Get(kMode)) == kFixed ? "Fixed" : "Transpose";
    if (p >= 0) s += "  step " + std::to_string(p + 1) + "/" + std::to_string(Length());
    return s;
}

void PatternFx::NotesReset()
{
    down_ = 0;
    running_ = false;
    step_ = 0;
    clock_ = 0;
    sounding_ = -1;
    offIn_ = -1;
    slideNext_ = false;
    lastEnd_ = -1;
    freeClock_ = 0;
    syncK_ = -1;
    playing.store(-1);
}

// (presets keep the Trigger and Sync: they are patterns, not how they start)
void PatternFx::ApplyPreset(size_t i)
{
    const float trig = Get(kTrigger), sync = Get(kSync);
    Effect::ApplyPreset(i);
    Set(kTrigger, trig);
    Set(kSync, sync);
}

int PatternFx::keyOf(const Step& s) const
{
    const int base = int(Get(kMode)) == kFixed ? 24 + 12 * std::clamp(int(Get(kBase)), 0, 5) : root_;
    return std::clamp(base + s.note + 12 * (s.octave - 1), 0, 127);
}

void PatternFx::release(NoteBuf& out)
{
    if (sounding_ >= 0) out.push({false, sounding_, 0});
    sounding_ = -1;
    offIn_ = -1;
    slideNext_ = false;
}

void PatternFx::Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx)
{
    const int trig = std::clamp(int(std::lround(Get(kTrigger))), 0, 2);
    if (trig != kTrigKey) { notesTimed(in, out, frames, ctx, trig); return; }
    const bool latch = Get(kLatch) >= .5f;
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        if (e.on) { // any key: from step 1 again (Transpose: at that key)
            ++down_;
            root_ = e.key;
            release(out);
            running_ = true;
            step_ = 0;
            clock_ = 0;
            syncK_ = -1; // (Sync: placed on the grid below)
        } else {
            down_ = std::max(0, down_ - 1);
            if (down_ == 0 && !latch) { // every key up: stop at once
                release(out);
                running_ = false;
            }
        }
    }
    if (!running_) { playing.store(-1); lastEnd_ = -1; return; }
    if (Get(kSync) >= .5f && ctx.playing) { notesSynced(out, frames, ctx); return; }
    lastEnd_ = -1;
    syncK_ = -1; // (the song stopped: from the key's own clock; Sync places it again when it plays)

    static const double kStep[5] = {.5, 1.0 / 3, .25, 1.0 / 6, .125}; // beats
    const double spb = rate_ * 60.0 / std::max(ctx.bpm, 1.0);
    const double base = kStep[std::clamp(int(Get(kRate)), 0, 4)] * spb;
    const double sw = Get(kSwing) / 100.0 * .5; // long-short pairs
    // a note ends at its gate (before a step in the same block starts)
    if (offIn_ >= 0) {
        offIn_ -= frames;
        if (offIn_ < 0) release(out);
    }
    // the steps whose time falls in this block
    for (int guard = 0; clock_ < frames && guard < 8; ++guard) {
        const double len = std::max(1.0, base * ((step_ & 1) ? 1 - sw : 1 + sw));
        playStep(out, len);
        clock_ += len;
    }
    clock_ -= frames;
}

// Song plays / Always: the steps follow the song's position (Always: its own clock while the song
// is stopped), so the pattern keeps its place in the bar. Transpose: a key sets the root (the last
// one pressed; before any, middle C); Fixed: keys pass on to the instrument.
void PatternFx::notesTimed(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx, int trig)
{
    const bool fixed = int(Get(kMode)) == kFixed;
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        if (fixed || e.bend) { out.push(e); continue; }
        if (e.on && e.vel > 0) root_ = e.key;
    }
    const double blockBeats = frames * std::max(ctx.bpm, 1.0) / (60.0 * rate_);
    double pos;
    if (trig == kTrigSong) {
        if (!ctx.playing) { release(out); lastEnd_ = -1; playing.store(-1); return; }
        pos = ctx.beat;
    } else {
        pos = ctx.playing ? ctx.beat : freeClock_;
        freeClock_ = pos + blockBeats;
    }
    if (lastEnd_ >= 0 && std::fabs(pos - lastEnd_) > 1e-6) release(out); // the song jumped (a loop, a seek)
    // a note ends at its gate (before a step in the same block starts)
    if (offIn_ >= 0) {
        offIn_ -= frames;
        if (offIn_ < 0) release(out);
    }
    static const double kStep[5] = {.5, 1.0 / 3, .25, 1.0 / 6, .125}; // beats
    const double len = kStep[std::clamp(int(Get(kRate)), 0, 4)];
    const double sw = Get(kSwing) / 100.0 * .5; // long-short pairs
    const double spb = rate_ * 60.0 / std::max(ctx.bpm, 1.0);
    auto start = [&](long k) { return double(k / 2) * 2 * len + (k & 1 ? len * (1 + sw) : 0); };
    const double end = pos + blockBeats, eps = 1e-9;
    const int n = Length();
    for (long k = std::max(0L, long(std::floor(pos / len)) - 1); start(k) < end - eps; ++k) {
        if (start(k) < pos - eps) continue;
        step_ = int(k % n);
        playStep(out, std::max(1.0, len * ((k & 1) ? 1 - sw : 1 + sw) * spb));
    }
    lastEnd_ = end;
}

// Key held + Sync while the song plays: the steps fall on the song's grid (Rate, Swing). A key
// places step 1 on the next grid step, or on the one just passed when the key came less than a
// quarter step late (it plays at once); the steps go on from there in order.
void PatternFx::notesSynced(NoteBuf& out, int frames, const FxContext& ctx)
{
    static const double kStep[5] = {.5, 1.0 / 3, .25, 1.0 / 6, .125}; // beats
    const double len = kStep[std::clamp(int(Get(kRate)), 0, 4)];
    const double sw = Get(kSwing) / 100.0 * .5; // long-short pairs
    const double spb = rate_ * 60.0 / std::max(ctx.bpm, 1.0);
    const double pos = ctx.beat, end = pos + frames / spb, eps = 1e-9;
    auto start = [&](long k) { return double(k / 2) * 2 * len + (k & 1 ? len * (1 + sw) : 0); };
    long k = std::max(0L, long(std::floor(pos / len)) - 1);
    while (start(k + 1) <= pos + eps) ++k; // k: the grid step at or before pos
    if (lastEnd_ >= 0 && std::fabs(pos - lastEnd_) > 1e-6 && syncK_ >= 0) { // the song jumped: the steps go on from here
        release(out);
        const long next = start(k) >= pos - eps ? k : k + 1;
        syncK_ = next - step_;
    }
    const bool placed = syncK_ < 0; // (placed in this block: step 1 may be a little late)
    if (placed) syncK_ = (pos - start(k) < len * .25 + eps) ? k : k + 1;
    if (offIn_ >= 0) { // a note ends at its gate (before a step in the same block starts)
        offIn_ -= frames;
        if (offIn_ < 0) release(out);
    }
    const int n = Length();
    for (long g = std::max(k, syncK_); start(g) < end - eps; ++g) {
        if (start(g) < pos - eps && !(placed && g == syncK_)) continue; // (passed, except step 1 just placed a little late)
        step_ = int(((g - syncK_) % n + n) % n);
        playStep(out, std::max(1.0, len * ((g & 1) ? 1 - sw : 1 + sw) * spb));
    }
    lastEnd_ = end;
}

void PatternFx::playStep(NoteBuf& out, double len)
{
    const int n = Length();
    if (step_ >= n) step_ = 0;
    const int s = step_;
    step_ = (s + 1) % n;
    playing.store(s);
    const Step st = GetStep(s), nx = GetStep(step_);
    // does the note go on into the next step? (a slide into a note or tie, or a tie next)
    auto holdOn = [&] { return (st.slide && nx.time != kRest) || nx.time == kTie; };
    auto gateOff = [&] {
        if (holdOn()) { offIn_ = -1; slideNext_ = st.slide; }
        else { offIn_ = Get(kGate) / 100.0 * len; slideNext_ = false; }
    };
    switch (st.time) {
    case kRest:
        release(out);
        break;
    case kTie:
        if (sounding_ < 0) break; // nothing to hold
        gateOff();
        break;
    default: {
        const int key = keyOf(st);
        const int vel = int(std::lround(st.accent ? Get(kAccent) : Get(kVelocity)));
        if (sounding_ >= 0 && slideNext_) { // a slide: no new attack
            if (key != sounding_) {
                out.push({true, key, vel, sounding_, Get(kSlideTime)});
                out.push({false, sounding_, 0}); // the old key is done (mono synths forget it)
                sounding_ = key;
            }
        } else {
            release(out);
            out.push({true, key, vel});
            sounding_ = key;
        }
        gateOff();
        break;
    }
    }
}

void PatternFx::Clear()
{
    for (int i = 0; i < kSteps; ++i) SetStep(i, Step{});
}

void PatternFx::Randomize()
{
    // a fresh seed every click (the device's randomness and the clock): never the same series twice
    std::random_device rd;
    uint64_t st = (uint64_t(rd()) << 32) ^ rd() ^ uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
    auto next = [&] { // splitmix64
        uint64_t z = (st += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    };
    auto rnd = [&] { return float(next() >> 40) / 16777216.f; }; // 0..1
    auto pick = [&](int n) { return std::min(n - 1, int(rnd() * float(n))); };
    auto range = [&](float a, float b) { return a + (b - a) * rnd(); };

    // a style for this pattern: the scale, how busy, how wide, how much accent / slide, how it is built
    struct Scale { int n; int deg[8]; };
    static const Scale kScales[] = {
        {5, {0, 3, 5, 7, 10}},          // minor pentatonic
        {5, {0, 2, 4, 7, 9}},           // major pentatonic
        {7, {0, 2, 3, 5, 7, 8, 10}},    // minor
        {7, {0, 2, 3, 5, 7, 9, 10}},    // dorian
        {7, {0, 1, 3, 5, 7, 8, 10}},    // phrygian
        {6, {0, 3, 5, 6, 7, 10}},       // blues
        {7, {0, 2, 3, 5, 7, 8, 11}},    // harmonic minor
        {7, {0, 2, 4, 5, 7, 9, 11}},    // major
        {3, {0, 7, 10}},                // root, fifth, seventh (bassline)
        {7, {0, 1, 3, 5, 6, 7, 10}},    // dark, acid
        {2, {0, 7}},                    // root and fifth only
    };
    const Scale& sc = kScales[pick(int(sizeof kScales / sizeof kScales[0]))];
    const float density = range(.4f, .95f);   // the share of steps that start a note
    const float tieShare = range(.05f, .5f);  // of the others: ties (longer notes) rather than rests
    const float accentP = range(.05f, .45f);
    const float slideP = rnd() < .3f ? 0.f : range(.05f, .4f);
    const float rootP = range(.15f, .5f);     // how often a note goes back to the root
    const float leapP = range(.05f, .5f);     // melodic: small steps through the scale, sometimes a leap
    const int octaves = pick(3);              // 0: one octave, 1: some up / down, 2: wild
    const float beatBias = range(0.f, .35f);  // notes and accents more likely on the beat
    const int structure = pick(4);            // 0 free, 1 a 4-step motif, 2 an 8-step one, 3 call and answer
    const float mutate = range(.1f, .4f);     // a repeated motif: how many of its steps change

    const int n = Length();
    int deg = 0; // the melody's position in the scale (degrees, may pass the octave)
    auto makeStep = [&](int i) {
        Step s;
        const bool onBeat = i % 4 == 0;
        const float dens = std::clamp(density + (onBeat ? beatBias : -beatBias * .5f), 0.f, 1.f);
        if (i == 0 || rnd() < dens) s.time = kNote;
        else s.time = rnd() < tieShare ? kTie : kRest;
        if (rnd() < rootP || i == 0) deg = rnd() < .2f ? sc.n : 0; // the root (sometimes the octave)
        else if (rnd() < leapP) deg = pick(sc.n + 1);
        else deg = std::clamp(deg + (rnd() < .5f ? -1 : 1) * (1 + pick(2)), 0, sc.n);
        s.note = deg >= sc.n ? 12 : sc.deg[deg];
        const float o = rnd();
        s.octave = octaves == 0 ? 1 : octaves == 1 ? (o < .12f ? 0 : o < .85f ? 1 : 2) : (o < .3f ? 0 : o < .65f ? 1 : 2);
        s.accent = rnd() < accentP + (onBeat ? beatBias * .5f : 0);
        s.slide = rnd() < slideP;
        return s;
    };

    Step steps[kSteps];
    const int motif = structure == 1 ? 4 : structure == 2 ? 8 : n / 2;
    for (int i = 0; i < n; ++i) {
        if (structure == 0 || i < motif) steps[i] = makeStep(i);
        else if (structure == 3 && i % motif >= motif / 2) steps[i] = makeStep(i); // the answer: new each time
        else steps[i] = rnd() < mutate ? makeStep(i) : steps[i % motif];          // the motif again, a little changed
    }
    steps[0].time = kNote;
    for (int i = 0; i < kSteps; ++i) SetStep(i, i < n ? steps[i] : Step{});
}

void PatternFx::Shift(int dir)
{
    const int n = Length();
    float v[kSteps];
    for (int i = 0; i < n; ++i) v[i] = Get(kFirstStep + i);
    for (int i = 0; i < n; ++i) Set(kFirstStep + ((i + dir) % n + n) % n, v[i]);
}

std::unique_ptr<Effect> MakePatternFx() { return std::make_unique<PatternFx>(); }

} // namespace daw
