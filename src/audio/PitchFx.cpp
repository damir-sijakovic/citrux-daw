#include "audio/PitchFx.h"
#include "NoteNames.h"
#include "audio/ScaleFx.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace daw {

namespace {

const char* const* const kNames = kPitchNames;

std::vector<const char*> stepNames()
{
    static std::vector<std::string> s;
    std::vector<const char*> out;
    if (s.empty())
        for (int i = 1; i <= 48; ++i) s.push_back(std::to_string(i));
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}

std::vector<const char*> noteNames()
{
    static std::vector<std::string> s;
    std::vector<const char*> out;
    if (s.empty())
        for (int i = 0; i < 128; ++i) s.push_back(std::string(kNames[i % 12]) + std::to_string(i / 12 - 1) + " (" + std::to_string(i) + ")");
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}

int floorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

} // namespace

const std::vector<ParamInfo>& PitchFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        // the scales of the Scale effect, without its Custom: Chromatic = semitones
        std::vector<const char*> scales = ScaleFx().Params()[ScaleFx::kScale].choices;
        scales.pop_back();
        scales[0] = "Chromatic (semitones)";
        return std::vector<ParamInfo>{
            {"Pitch", K::Linear, -128, 128, 0, "st"},
            {"Step width", K::Choice, 0, 47, 11, "", stepNames()},
            {"Root", K::Choice, 0, 11, 0, "", std::vector<const char*>(kNames, kNames + 12)},
            {"Scale", K::Choice, 0, float(scales.size() - 1), 0, "", scales},
            {"Lowest", K::Choice, 0, 127, 0, "", noteNames()},
            {"Range", K::Linear, 0, 127, 127, "st"},
            {"Mode", K::Choice, 0, 2, 0, "", {"Block", "Fold", "Limit"}},
        };
    }();
    return ps;
}

const std::vector<FxPreset>& PitchFx::Presets() const
{
    static const std::vector<FxPreset> pr = {
        {"Octave up", {{kPitch, 12}}},
        {"Octave down", {{kPitch, -12}}},
        {"Fifth up", {{kPitch, 7}}},
        {"Two octaves down", {{kPitch, -24}}},
        {"C major: a third up (2 degrees)", {{kPitch, 2}, {kScale, 1}}},
        {"A minor: a fifth down (4 degrees)", {{kPitch, -4}, {kRoot, 9}, {kScale, 2}}},
        {"Bass range only (fold)", {{kLowest, 28}, {kRange, 24}, {kMode, 1}}},
        {"Keep in C3-C5 (limit)", {{kLowest, 48}, {kRange, 24}, {kMode, 2}}},
    };
    return pr;
}

int PitchFx::Amount() const
{
    const int p = int(std::lround(Get(kPitch)));
    return Degrees() ? std::clamp(p, -30, 30) : p;
}

void PitchFx::Step(int dir)
{
    const int step = int(Get(kStep)) + 1;
    Set(kPitch, float(Amount() + dir * step));
    if (Degrees()) Set(kPitch, float(Amount())); // degrees: +-30
}

std::string PitchFx::PitchText() const
{
    const int p = Amount();
    return (p > 0 ? "+" : "") + std::to_string(p) + (Degrees() ? " deg" : " st");
}

std::string PitchFx::Status() const
{
    std::string s = PitchText();
    if (blockedAt_.load() && block_.load() - blockedAt_.load() < 100) s += "  BLOCKED"; // for a moment
    return s;
}

void PitchFx::NotesReset()
{
    for (int& k : keyOut_) k = -1;
    for (int& c : count_) c = 0;
}

int PitchFx::transpose(int key) const
{
    int out;
    const int p = Amount();
    if (!Degrees()) out = key + p;
    else { // scale degrees from the root (a note outside the scale: the scale note below)
        const int scale = int(Get(kScale)), root = int(Get(kRoot));
        int pcs[12], n = 0;
        for (int pc = 0; pc < 12; ++pc)
            if (ScaleFx::InScale(scale, pc)) pcs[n++] = pc;
        if (n == 0) return key;
        const int rel = key - root, oct = floorDiv(rel, 12), pc = rel - oct * 12;
        int idx = 0;
        for (int i = 0; i < n; ++i)
            if (pcs[i] <= pc) idx = i;
        const int deg = oct * n + idx + p;
        const int o2 = floorDiv(deg, n);
        out = root + o2 * 12 + pcs[deg - o2 * n];
    }
    const int lo = int(Get(kLowest)), hi = std::min(127, lo + int(std::lround(Get(kRange))));
    if (out >= lo && out <= hi) return out;
    switch (int(Get(kMode))) {
    case kFold: // by octaves into the range (a range under an octave: the nearest end)
        if (hi - lo >= 11) {
            while (out < lo) out += 12;
            while (out > hi) out -= 12;
            return out;
        }
        return out < lo ? lo : hi;
    case kLimit: return std::clamp(out, lo, hi);
    default: return -1; // Block
    }
}

void PitchFx::Notes(const NoteBuf& in, NoteBuf& out, int, const FxContext& ctx)
{
    block_.store(ctx.block, std::memory_order_relaxed);
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        if (e.key < 0 || e.key > 127) { out.push(e); continue; }
        if (!e.on) {
            const int k = keyOut_[e.key];
            keyOut_[e.key] = -1;
            if (k < 0) continue; // it was blocked
            if (count_[k] > 0 && --count_[k] > 0) continue; // another held key still plays it
            NoteEv o = e;
            o.key = k;
            out.push(o);
            continue;
        }
        if (keyOut_[e.key] >= 0) { // the key again without a note-off: its note first
            const int k = keyOut_[e.key];
            if (count_[k] > 0 && --count_[k] == 0) out.push({false, k, 0});
            keyOut_[e.key] = -1;
        }
        const int k = transpose(e.key);
        if (k < 0 || k > 127) { // blocked
            blockedAt_.store(std::max<uint64_t>(ctx.block, 1), std::memory_order_relaxed);
            continue;
        }
        NoteEv o = e;
        o.key = k;
        if (o.from >= 0) { const int f = transpose(o.from); o.from = f >= 0 ? f : -1; } // a glide comes along
        if (count_[k] > 0) out.push({false, k, 0}); // already sounding: restart it (one note-off ends it)
        keyOut_[e.key] = k;
        ++count_[k];
        out.push(o);
    }
}

std::unique_ptr<Effect> MakePitchFx() { return std::make_unique<PitchFx>(); }

} // namespace daw
