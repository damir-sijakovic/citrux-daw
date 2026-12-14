#include "audio/NoteDelay.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {

namespace {
const char* const kDivNames[] = {"1/64", "1/32", "1/32 T", "1/16", "1/16 T", "1/16 D", "1/8", "1/8 T",
                                 "1/8 D", "1/4", "1/4 T", "1/4 D", "1/2", "1 bar"};
constexpr double kDivBeats[] = {1.0 / 16, 1.0 / 8, 1.0 / 12, 1.0 / 4, 1.0 / 6, 3.0 / 8, .5, 1.0 / 3,
                                .75, 1, 2.0 / 3, 1.5, 2, 4};
constexpr int kDivs = int(sizeof kDivBeats / sizeof kDivBeats[0]);
}

NoteDelay::NoteDelay() { ResetParams(); }

const std::vector<ParamInfo>& NoteDelay::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v = {
            {"Sync", K::Choice, 0, 1, 0, "", {"Time (ms)", "Tempo"}},
            {"Time", K::Linear, 0, 2000, 20, "ms"},
            {"Division", K::Choice, 0, kDivs - 1, 3, "", std::vector<const char*>(kDivNames, kDivNames + kDivs)},
        };
        v[kTime].disabledBy = kSync; // (greyed while Tempo)
        return v;
    }();
    return ps;
}

const std::vector<FxPreset>& NoteDelay::Presets() const
{
    static const std::vector<FxPreset> pr = {
        {"Laid back (15 ms)", {{kSync, 0}, {kTime, 15}}},
        {"Behind (30 ms)", {{kSync, 0}, {kTime, 30}}},
        {"Lazy (60 ms)", {{kSync, 0}, {kTime, 60}}},
        {"1/32 late", {{kSync, 1}, {kDivision, 1}}},
        {"1/16 late", {{kSync, 1}, {kDivision, 3}}},
        {"1/8 late (offbeat)", {{kSync, 1}, {kDivision, 6}}},
    };
    return pr;
}

void NoteDelay::Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx)
{
    double d;
    if (Get(kSync) >= .5f) d = kDivBeats[std::clamp(int(std::lround(Get(kDivision))), 0, kDivs - 1)] * 60.0 / std::max(ctx.bpm, 1.0) * rate_;
    else d = std::max(0.f, Get(kTime)) / 1000.0 * rate_;
    if (n_ > 0) d = std::max(d, q_[n_ - 1].due); // (a shorter time: never ahead of what waits, an off before its on)
    for (int i = 0; i < in.size(); ++i)
        if (n_ < kQueue) q_[n_++] = {d, in[i]};
    // out, in the order they came, when due (rounded to the nearest block); the rest wait on
    int w = 0;
    for (int i = 0; i < n_; ++i) {
        if (q_[i].due < frames * .5) out.push(q_[i].e);
        else { q_[w] = q_[i]; q_[w].due -= frames; ++w; }
    }
    n_ = w;
}

std::string NoteDelay::Status() const
{
    char b[32];
    if (Get(kSync) >= .5f) std::snprintf(b, sizeof b, "%s late", kDivNames[std::clamp(int(std::lround(Get(kDivision))), 0, kDivs - 1)]);
    else std::snprintf(b, sizeof b, "%.0f ms late", double(Get(kTime)));
    return b;
}

std::unique_ptr<Effect> MakeNoteDelay() { return std::make_unique<NoteDelay>(); }

} // namespace daw
