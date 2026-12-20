#include "audio/ScaleFx.h"
#include "NoteNames.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace daw {

namespace {

const char* const* const kNames = kPitchNames;

// the scales: which pitch classes (from the root) belong, bit i = pitch class i
struct ScaleDef { const char* name; uint16_t bits; };
const ScaleDef kScales[16] = {
    {"Chromatic", 0xfff},
    {"Major", 0b101010110101},           // 0 2 4 5 7 9 11
    {"Minor", 0b010110101101},           // 0 2 3 5 7 8 10
    {"Harmonic minor", 0b100110101101},  // 0 2 3 5 7 8 11
    {"Melodic minor", 0b101010101101},   // 0 2 3 5 7 9 11
    {"Dorian", 0b011010101101},          // 0 2 3 5 7 9 10
    {"Phrygian", 0b010110101011},        // 0 1 3 5 7 8 10
    {"Lydian", 0b101011010101},          // 0 2 4 6 7 9 11
    {"Mixolydian", 0b011010110101},      // 0 2 4 5 7 9 10
    {"Locrian", 0b010101101011},         // 0 1 3 5 6 8 10
    {"Major pentatonic", 0b001010010101},// 0 2 4 7 9
    {"Minor pentatonic", 0b010010101001},// 0 3 5 7 10
    {"Blues", 0b010011101001},           // 0 3 5 6 7 10
    {"Whole tone", 0b010101010101},      // 0 2 4 6 8 10
    {"Diminished", 0b101101101101},      // 0 2 3 5 6 8 9 11 (whole-half)
    {"Phrygian dominant", 0b010110110011}, // 0 1 4 5 7 8 10
};

std::vector<const char*> names(int n, bool notes)
{
    static std::vector<std::string> store[2];
    std::vector<const char*> out;
    std::vector<std::string>& s = store[notes ? 1 : 0];
    if (s.empty())
        for (int i = 0; i < n; ++i) s.push_back(notes ? std::string(kNames[i % 12]) + std::to_string(i / 12 - 1) + " (" + std::to_string(i) + ")" : std::string(kNames[i]));
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}

} // namespace

const std::vector<ParamInfo>& ScaleFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<const char*> scales;
        for (const auto& s : kScales) scales.push_back(s.name);
        scales.push_back("Custom (the grid)");
        std::vector<ParamInfo> v = {
            {"Root", K::Choice, 0, 11, 0, "", names(12, false)},
            {"Scale", K::Choice, 0, 16, 1, "", scales},
            {"Snap", K::Choice, 0, 2, 0, "", {"Nearest", "Up", "Down"}},
            {"Transpose", K::Linear, -24, 24, 0, "st"},
            {"Fold", K::Toggle, 0, 1, 0},
            {"Lowest", K::Choice, 0, 127, 0, "", names(128, true)},
            {"Range", K::Linear, 0, 128, 128, "st"},
        };
        static const char* const maps[12] = {"Map 1", "Map 2", "Map 3", "Map 4", "Map 5", "Map 6", "Map 7", "Map 8", "Map 9", "Map 10", "Map 11", "Map 12"};
        for (int i = 0; i < 12; ++i) {
            ParamInfo m{maps[i], K::Linear, 0, 11, float(i), ""};
            m.inView = true; // the grid
            v.push_back(m);
        }
        return v;
    }();
    return ps;
}

const std::vector<FxPreset>& ScaleFx::Presets() const
{
    static const std::vector<FxPreset> pr = {
        {"C major", {{kRoot, 0}, {kScale, 1}}},
        {"A minor", {{kRoot, 9}, {kScale, 2}}},
        {"E Phrygian", {{kRoot, 4}, {kScale, 6}}},
        {"D Dorian", {{kRoot, 2}, {kScale, 5}}},
        {"C minor pentatonic", {{kRoot, 0}, {kScale, 11}}},
        {"A blues", {{kRoot, 9}, {kScale, 12}}},
        {"C major, fifth up", {{kRoot, 0}, {kScale, 1}, {kTranspose, 7}}},
        {"Whole tone dream", {{kRoot, 0}, {kScale, 13}}},
    };
    return pr;
}

bool ScaleFx::InScale(int scale, int pc)
{
    if (scale < 0 || scale >= 16) return true;
    return (kScales[scale].bits >> ((pc % 12 + 12) % 12)) & 1;
}

void ScaleFx::Mapping(int out[12]) const
{
    const int scale = std::clamp(int(Get(kScale)), 0, int(kCustom));
    if (scale == kCustom) {
        for (int i = 0; i < 12; ++i) out[i] = std::clamp(int(std::lround(Get(kMap0 + i))), 0, 11);
        return;
    }
    const int snap = int(Get(kSnap));
    for (int i = 0; i < 12; ++i) {
        int best = i;
        if (!InScale(scale, i)) {
            int up = 1, down = 1;
            while (!InScale(scale, i + up) && up < 12) ++up;
            while (!InScale(scale, i - down) && down < 12) ++down;
            best = snap == 1 ? i + up : snap == 2 ? i - down : (up < down ? i + up : i - down); // a tie goes down
        }
        out[i] = best; // may be -1 or 12: one step over the octave edge (kept as a move, not wrapped)
    }
}

void ScaleFx::SetMap(int input, int output)
{
    if (input < 0 || input > 11 || output < 0 || output > 11) return;
    if (int(Get(kScale)) != kCustom) { // from the scale it showed
        int m[12];
        Mapping(m);
        for (int i = 0; i < 12; ++i) Set(kMap0 + i, float((m[i] % 12 + 12) % 12));
        Set(kScale, float(kCustom));
    }
    Set(kMap0 + input, float(output));
}

std::string ScaleFx::Status() const
{
    const int s = std::clamp(int(Get(kScale)), 0, int(kCustom));
    std::string st = std::string(kNames[std::clamp(int(Get(kRoot)), 0, 11)]) + " " + (s == kCustom ? "Custom" : kScales[s].name);
    const int t = int(std::lround(Get(kTranspose)));
    if (t) st += (t > 0 ? " +" : " ") + std::to_string(t);
    return st;
}

void ScaleFx::NotesReset()
{
    for (int& k : keyOut_) k = -1;
    for (int& c : count_) c = 0;
}

int ScaleFx::mapped(int key) const
{
    const int lowest = int(Get(kLowest)), range = int(std::lround(Get(kRange)));
    if (key < lowest || key > lowest + range) return key; // outside the range: as it is
    int m[12];
    Mapping(m);
    const int root = std::clamp(int(Get(kRoot)), 0, 11);
    const int rel = ((key - root) % 12 + 12) % 12; // pitch class from the root
    int out = key - rel + m[rel] + int(std::lround(Get(kTranspose)));
    if (Get(kFold) >= .5f) // no move farther than half an octave
        while (std::abs(out - key) > 6) out += out > key ? -12 : 12;
    if (out < 0 || out > 127) out = key;
    return out;
}

void ScaleFx::Notes(const NoteBuf& in, NoteBuf& out, int, const FxContext&)
{
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        if (e.key < 0 || e.key > 127) { out.push(e); continue; }
        if (!e.on) {
            const int k = keyOut_[e.key] >= 0 ? keyOut_[e.key] : mapped(e.key);
            keyOut_[e.key] = -1;
            if (count_[k] > 0 && --count_[k] > 0) continue; // another held key still plays it
            NoteEv o = e;
            o.key = k;
            out.push(o);
            continue;
        }
        if (keyOut_[e.key] >= 0) { // the key again without a note-off: its note first
            const int k = keyOut_[e.key];
            if (count_[k] > 0 && --count_[k] == 0) out.push({false, k, 0});
        }
        const int k = mapped(e.key);
        NoteEv o = e;
        o.key = k;
        if (o.from >= 0) o.from = mapped(o.from); // a glide lands in the scale too
        // already sounding (another held key snapped to it): restart it rather than stack a second
        // copy; the instrument (a SoundFont) stops one copy per note-off, and only one comes at the end
        if (count_[k] > 0) out.push({false, k, 0});
        keyOut_[e.key] = k;
        ++count_[k];
        lastIn.store(e.key, std::memory_order_relaxed);
        lastOut.store(k, std::memory_order_relaxed);
        out.push(o);
    }
}

std::unique_ptr<Effect> MakeScaleFx() { return std::make_unique<ScaleFx>(); }

} // namespace daw
