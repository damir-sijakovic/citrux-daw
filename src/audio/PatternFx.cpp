#include "audio/PatternFx.h"
#include <algorithm>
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
        const auto names = stepNames();
        for (int i = 0; i < kSteps; ++i) {
            ParamInfo p{names[size_t(i)], K::Linear, 0, 467, Encode(Step{}), ""};
            p.inView = true; // edited in the grid
            v.push_back(p);
        }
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
    playing.store(-1);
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
        } else {
            down_ = std::max(0, down_ - 1);
            if (down_ == 0 && !latch) { // every key up: stop at once
                release(out);
                running_ = false;
            }
        }
    }
    if (!running_) { playing.store(-1); return; }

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
    auto rnd = [&] { seed_ = seed_ * 1664525u + 1013904223u; return float(seed_ >> 8) / 16777216.f; };
    static const int kNotes[] = {0, 0, 0, 3, 5, 7, 7, 10, 12}; // a minor pentatonic leaning on the root
    for (int i = 0; i < kSteps; ++i) {
        Step s;
        const float t = rnd();
        s.time = i == 0 ? kNote : t < .7f ? kNote : t < .85f ? kRest : kTie;
        s.note = kNotes[int(rnd() * 9) % 9];
        const float o = rnd();
        s.octave = o < .15f ? 0 : o < .8f ? 1 : 2;
        s.accent = rnd() < .3f;
        s.slide = rnd() < .2f;
        SetStep(i, s);
    }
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
