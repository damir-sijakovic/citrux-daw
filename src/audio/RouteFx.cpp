#include "audio/RouteFx.h"
#include "audio/Engine.h"
#include <cmath>
#include <string>

namespace daw {

namespace {
std::vector<const char*> keyNames()
{
    static std::vector<std::string> s;
    if (s.empty()) {
        static const char* const kN[12] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};
        for (int k = 0; k < 128; ++k) s.push_back(std::string(kN[k % 12]) + (k < 12 ? "_" : std::to_string(k / 12 - 1)));
    }
    std::vector<const char*> out;
    for (const auto& x : s) out.push_back(x.c_str());
    return out;
}
} // namespace

RouteFx::RouteFx()
{
    ResetParams();
    for (int& k : sent_) k = -1;
}

const std::vector<ParamInfo>& RouteFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        const auto keys = keyNames();
        return std::vector<ParamInfo>{
            {"Source", K::ChannelRef, 0, 32, 0, ""},
            {"Tap", K::Choice, 0, kNoteTaps - 1, 0, "",
             {"Chain end", "Input", "After note fx 1", "After note fx 2", "After note fx 3", "After note fx 4",
              "After note fx 5", "After note fx 6", "After note fx 7", "After note fx 8"}},
            {"Mode", K::Choice, 0, 1, 0, "", {"Merge", "Replace"}},
            {"Low key", K::Choice, 0, 127, 0, "", keys},
            {"High key", K::Choice, 0, 127, 127, "", keys},
            {"Transpose", K::Linear, -48, 48, 0, "st"},
        };
    }();
    return ps;
}

int RouteFx::NoteSource() const
{
    const int s = int(std::lround(Get(kSource)));
    return s >= 1 && s <= 32 ? s - 1 : -1;
}

void RouteFx::NotesReset()
{
    for (int& k : sent_) k = -1;
    for (int& k : own_) k = 0;
    lastSrc_ = lastTap_ = -1;
}

void RouteFx::releaseAll(NoteBuf& out)
{
    for (int& k : sent_)
        if (k >= 0) { out.push({false, k, 0}); k = -1; }
}

void RouteFx::Notes(const NoteBuf& in, NoteBuf& out, int, const FxContext& ctx)
{
    const int mode = std::clamp(int(std::lround(Get(kMode))), 0, 1);
    if (mode != lastMode_) { // to Replace: this channel's own held keys end
        if (mode == kReplace)
            for (int k = 0; k < 128; ++k)
                for (; own_[k] > 0; --own_[k]) out.push({false, k, 0});
        lastMode_ = mode;
    }
    // this channel's own notes
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        if (e.bend) { out.push(e); continue; }
        if (mode == kReplace) continue;
        if (e.key >= 0 && e.key < 128) own_[e.key] = std::max(0, own_[e.key] + (e.on ? 1 : -1));
        out.push(e);
    }
    // the routed ones
    const int src = NoteSource(), tap = NoteTap();
    if (src != lastSrc_ || tap != lastTap_) { releaseAll(out); lastSrc_ = src; lastTap_ = tap; }
    if (src < 0 || !ctx.noteTaps) return;
    const NoteBuf& r = ctx.noteTaps[src * kNoteTaps + tap];
    const int lo = int(Get(kLow)), hi = int(Get(kHigh)), tr = int(std::lround(Get(kTranspose)));
    for (int i = 0; i < r.size(); ++i) {
        const NoteEv& e = r[i];
        if (e.bend || e.key < 0 || e.key > 127) continue; // (a source's pitch bends stay there)
        if (e.on) {
            if (e.key < std::min(lo, hi) || e.key > std::max(lo, hi)) continue;
            const int key = e.key + tr;
            if (key < 0 || key > 127) continue;
            if (sent_[e.key] >= 0) out.push({false, sent_[e.key], 0});
            NoteEv o = e;
            o.key = key;
            o.from = e.from >= 0 && e.from < 128 ? sent_[e.from] : -1;
            if (e.from >= 0 && e.from < 128 && e.from != e.key) sent_[e.from] = -1; // (it slides into this one)
            sent_[e.key] = key;
            out.push(o);
        } else if (sent_[e.key] >= 0) {
            out.push({false, sent_[e.key], 0});
            sent_[e.key] = -1;
        }
    }
}

std::string RouteFx::Status() const
{
    const int src = NoteSource();
    if (src < 0) return "no source";
    Engine& eng = Audio();
    std::string s = "from CH" + std::to_string(src + 1);
    const int tap = NoteTap();
    if (tap == kTapInput) return s + " input";
    if (tap == kTapEnd) return s;
    int n = 0;
    for (int i = 0; i < eng.FxCount(src); ++i) {
        const Effect* fx = eng.Fx(src, i);
        if (!fx || !fx->IsNoteFx()) continue;
        if (n++ == tap - kTapFirstFx) return s + " " + fx->DisplayName();
    }
    return s + " (no note fx " + std::to_string(tap - kTapFirstFx + 1) + ": its end)";
}

std::unique_ptr<Effect> MakeRouteFx() { return std::make_unique<RouteFx>(); }

} // namespace daw
