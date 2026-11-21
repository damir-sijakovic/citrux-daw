#include "audio/VelocityFx.h"
#include <algorithm>
#include <cmath>

namespace daw {

const std::vector<ParamInfo>& VelocityFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Operation", K::Choice, 0, 2, 0, "", {"Velocity", "Release velocity", "Both"}},
        {"Mode", K::Choice, 0, 2, 0, "", {"Clip", "Gate", "Fixed"}},
        {"Drive", K::Linear, -1, 1, 0, ""},
        {"Compand", K::Linear, -1, 1, 0, ""},
        {"Random", K::Linear, 0, 64, 0, ""},
        {"Out Hi", K::Linear, 1, 127, 127, ""},
        {"Out Low", K::Linear, 1, 127, 1, ""},
        {"Range", K::Linear, 1, 127, 127, ""},
        {"Lowest", K::Linear, 1, 127, 1, ""},
    };
    return ps;
}

const std::vector<FxPreset>& VelocityFx::Presets() const
{
    static const std::vector<FxPreset> pr = {
        {"Louder (80-127)", {{kOutLow, 80}, {kOutHi, 127}}},
        {"Softer (1-70)", {{kOutLow, 1}, {kOutHi, 70}}},
        {"Fixed 100", {{kMode, kFixed}, {kOutHi, 100}}},
        {"Humanize (random 12)", {{kRandom, 12}}},
        {"Drive up", {{kDrive, .5f}}},
        {"Even out (compress)", {{kCompand, -.7f}, {kOutLow, 60}, {kOutHi, 115}}},
        {"More contrast (expand)", {{kCompand, .7f}}},
        {"Only hard hits (gate 90+)", {{kMode, kGate}, {kLowest, 90}, {kRange, 37}}},
        {"Ghost notes only (gate up to 50)", {{kMode, kGate}, {kLowest, 1}, {kRange, 49}}},
    };
    return pr;
}

void VelocityFx::NotesReset()
{
    for (bool& b : blocked_) b = false;
}

bool VelocityFx::BlockedRecently() const
{
    const uint64_t at = blockedAt_.load(std::memory_order_relaxed);
    return at && block_.load(std::memory_order_relaxed) - at < 100;
}

std::string VelocityFx::Status() const
{
    static const char* const modes[3] = {"Clip", "Gate", "Fixed"};
    std::string s = modes[std::clamp(int(Get(kMode)), 0, 2)];
    s += " " + std::to_string(int(std::lround(Get(kOutLow)))) + "-" + std::to_string(int(std::lround(Get(kOutHi))));
    if (BlockedRecently()) s += "  BLOCKED";
    return s;
}

float VelocityFx::Curve(int v) const
{
    const float lo = std::round(Get(kLowest)), hi = std::min(127.f, lo + std::round(Get(kRange)));
    const float outLo = std::round(Get(kOutLow)), outHi = std::round(Get(kOutHi));
    const int mode = int(Get(kMode));
    if (mode == kFixed) return outHi;
    if (v < lo || v > hi) {
        if (mode == kGate) return -1;
        v = int(std::clamp(float(v), lo, hi)); // Clip
    }
    float x = hi > lo ? (float(v) - lo) / (hi - lo) : 1.f;
    // Drive: toward the top (+) or the bottom (-) of the range
    const float d = Get(kDrive);
    x = std::pow(x, d >= 0 ? 1 / (1 + 3 * d) : 1 - 3 * d);
    // Compand: + toward the extremes, - toward the middle
    const float c = Get(kCompand);
    const float z = 2 * x - 1;
    const float zz = std::pow(std::fabs(z), c >= 0 ? 1 / (1 + 3 * c) : 1 - 3 * c);
    x = .5f + .5f * (z < 0 ? -zz : zz);
    return outLo + x * (outHi - outLo);
}

float VelocityFx::random()
{
    seed_ = seed_ * 1664525u + 1013904223u;
    return float(seed_ >> 8) / 8388608.f - 1.f;
}

int VelocityFx::map(int v)
{
    float y = Curve(v);
    if (y < 0) return -1;
    const float r = Get(kRandom);
    if (r > 0) { // a random shift, kept inside the output range
        const float outLo = std::round(Get(kOutLow)), outHi = std::round(Get(kOutHi));
        y = std::clamp(y + random() * r, std::min(outLo, outHi), std::max(outLo, outHi));
    }
    return std::clamp(int(std::lround(y)), 1, 127);
}

void VelocityFx::Notes(const NoteBuf& in, NoteBuf& out, int, const FxContext& ctx)
{
    block_.store(ctx.block, std::memory_order_relaxed);
    const int op = int(Get(kOperation));
    for (int i = 0; i < in.size(); ++i) {
        NoteEv e = in[i];
        const bool key = e.key >= 0 && e.key < 128;
        if (e.on) {
            if (key) blocked_[e.key] = false;
            if (op != kRelease) {
                const int v = map(std::clamp(e.vel, 1, 127));
                if (v < 0) { // Gate: dropped (and its note-off)
                    if (key) blocked_[e.key] = true;
                    blockedAt_.store(std::max<uint64_t>(ctx.block, 1), std::memory_order_relaxed);
                    continue;
                }
                e.vel = v;
            }
        } else {
            if (key && blocked_[e.key]) { blocked_[e.key] = false; continue; } // its note-on was dropped
            if (op != kVelocity && e.vel > 0) { // release velocity (never gated: a note must end)
                const int v = map(e.vel);
                if (v > 0) e.vel = v;
            }
        }
        out.push(e);
    }
}

std::unique_ptr<Effect> MakeVelocityFx() { return std::make_unique<VelocityFx>(); }

} // namespace daw
