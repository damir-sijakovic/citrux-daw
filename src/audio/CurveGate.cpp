#include "audio/CurveGate.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {

const char* const kSpeeds[] = {"Free", "1/16", "1/8", "1/4", "1/2", "1 bar", "2 bars", "4 bars"};
constexpr double kSpeedBeats[] = {0, .25, .5, 1, 2, 4, 8, 16};
constexpr int kSpeedCount = 8;

// points for a preset: (x, y, bend) triples
using Pts = std::vector<CurveGate::Point>;

// a step pattern ("1101..."): on steps at full level, off steps silent, runs merged
Pts steps(const char* pattern)
{
    Pts p;
    const int n = int(std::char_traits<char>::length(pattern));
    bool any = false;
    for (int i = 0; i < n; ++i) any |= pattern[i] == '1';
    if (!any) return {{0, 0, 0}, {.5f, 0, 0}};
    for (int i = 0; i < n;) {
        const bool on = pattern[i] == '1';
        int j = i;
        while (j < n && (pattern[j] == '1') == on) ++j;
        const float a = float(i) / n, b = float(j) / n;
        p.push_back({a, on ? 1.f : 0.f, 0});
        p.push_back({b - .002f, on ? 1.f : 0.f, 0}); // hold to the end of the run, then step
        i = j;
    }
    return p;
}

std::vector<std::pair<int, float>> values(int speed, const Pts& p, float depth = 100, float smooth = 15)
{
    std::vector<std::pair<int, float>> v = {{CurveGate::kSpeed, float(speed)}, {CurveGate::kDepth, depth}, {CurveGate::kSmooth, smooth},
                                            {CurveGate::kCountParam, float(p.size())}};
    for (size_t i = 0; i < p.size(); ++i) {
        v.push_back({CurveGate::X(int(i)), p[i].x});
        v.push_back({CurveGate::Y(int(i)), p[i].y});
        v.push_back({CurveGate::Bend(int(i)), p[i].bend});
    }
    return v;
}

// the default: a sidechain-style pump (dip at the beat, quick recovery, hold)
const Pts kPump = {{0, 0, .6f}, {.45f, 1, 0}, {.97f, 1, 0}};

} // namespace

const std::vector<ParamInfo>& CurveGate::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v = {
            {"Speed", K::Choice, 0, kSpeedCount - 1, 3, "", std::vector<const char*>(kSpeeds, kSpeeds + kSpeedCount)},
            {"Rate", K::Log, .05f, 20, 2, "Hz", {}, kSpeed},
            {"Depth", K::Linear, 0, 100, 100, "%"},
            {"Smooth", K::Linear, 0, 100, 15, "%"},
            {"Offset", K::Linear, 0, 100, 0, "%"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
        };
        ParamInfo count{"Points", K::Linear, 1, float(kMaxPoints), float(kPump.size()), ""};
        count.inView = true;
        v.push_back(count);
        static char names[kMaxPoints][3][24];
        for (int p = 0; p < kMaxPoints; ++p) {
            std::snprintf(names[p][0], 24, "Point %d x", p + 1);
            std::snprintf(names[p][1], 24, "Point %d y", p + 1);
            std::snprintf(names[p][2], 24, "Point %d bend", p + 1);
            const bool def = p < int(kPump.size());
            ParamInfo x{names[p][0], K::Linear, 0, 1, def ? kPump[size_t(p)].x : 0, ""};
            ParamInfo y{names[p][1], K::Linear, 0, 1, def ? kPump[size_t(p)].y : 1, ""};
            ParamInfo b{names[p][2], K::Linear, -1, 1, def ? kPump[size_t(p)].bend : 0, ""};
            x.inView = y.inView = b.inView = true;
            v.push_back(x);
            v.push_back(y);
            v.push_back(b);
        }
        return v;
    }();
    return ps;
}

const std::vector<FxPreset>& CurveGate::Presets() const
{
    // speed index: 1 1/16, 2 1/8, 3 1/4, 4 1/2, 5 1 bar, 6 2 bars, 7 4 bars
    static const std::vector<FxPreset> pr = {
        {"Pump 1/4", values(3, kPump)},
        {"Pump 1/8", values(2, kPump)},
        {"Hard pump 1/4", values(3, {{0, 0, .2f}, {.3f, 1, 0}, {.97f, 1, 0}})},
        {"Soft pump 1/4", values(3, {{0, .35f, .7f}, {.6f, 1, 0}, {.97f, 1, 0}})},
        {"Gate 1/8", values(2, steps("10"))},
        {"Gate 1/16", values(1, steps("10"))},
        {"Trance gate A", values(5, steps("1101101011011010"))},
        {"Trance gate B", values(5, steps("1110111011101110"))},
        {"Trance gate C", values(5, steps("1011011010110110"))},
        {"Stutter", values(4, steps("10101111"))},
        {"Ramp up 1 bar", values(5, {{0, 0, 0}, {.98f, 1, 0}})},
        {"Ramp down 1 bar", values(5, {{0, 1, 0}, {.98f, 0, 0}})},
        {"Triangle 1/2", values(4, {{0, 0, 0}, {.5f, 1, 0}})},
        {"Slow swell 2 bars", values(6, {{0, .1f, -.5f}, {.9f, 1, 0}, {.97f, 1, 0}})},
    };
    return pr;
}

float CurveGate::Eval(const Point* pts, int n, float phase)
{
    if (n <= 0) return 1;
    if (n == 1) return pts[0].y;
    // the segment holding phase: point i to point i+1 (the last one runs to the first, one cycle on)
    int i = n - 1;
    for (int k = 0; k < n; ++k)
        if (pts[k].x <= phase) i = k;
    float x0 = pts[i].x, x1, y1;
    if (phase < pts[0].x) { i = n - 1; x0 = pts[i].x - 1; } // before the first point: still the wrapping segment
    if (i + 1 < n) { x1 = pts[i + 1].x; y1 = pts[i + 1].y; }
    else { x1 = pts[0].x + 1; y1 = pts[0].y; }
    const float y0 = pts[i].y, span = x1 - x0;
    float t = span > 1e-6f ? std::clamp((phase - x0) / span, 0.f, 1.f) : 1.f;
    const float b = pts[i].bend;
    if (b > 0) t = 1 - std::pow(1 - t, 1 + b * 4); // fast start, slow end
    else if (b < 0) t = std::pow(t, 1 - b * 4);     // slow start, fast end
    return y0 + (y1 - y0) * t;
}

int CurveGate::Points(Point* out) const
{
    const int n = std::clamp(int(std::lround(Get(kCountParam))), 1, kMaxPoints);
    for (int p = 0; p < n; ++p) out[p] = {Get(X(p)), Get(Y(p)), Get(Bend(p))};
    std::stable_sort(out, out + n, [](const Point& a, const Point& b) { return a.x < b.x; });
    return n;
}

void CurveGate::Prepare(int rate)
{
    rate_ = float(rate);
    phase_ = 0;
    gain_ = 1;
}

std::string CurveGate::Status() const
{
    const int s = std::clamp(int(Get(kSpeed)), 0, kSpeedCount - 1);
    char b[32];
    if (s == 0) std::snprintf(b, sizeof b, "%.2f Hz", Get(kRate));
    else std::snprintf(b, sizeof b, "%s", kSpeeds[s]);
    return b;
}

void CurveGate::Process(float* lr, int frames, const FxContext& ctx)
{
    Point pts[kMaxPoints];
    const int n = Points(pts);
    const int s = std::clamp(int(Get(kSpeed)), 0, kSpeedCount - 1);
    const double bpm = std::max(ctx.bpm, 1.0);
    const double inc = s == 0 ? Get(kRate) / rate_ : bpm / 60.0 / rate_ / kSpeedBeats[s];
    const double offset = Get(kOffset) / 100.0;
    if (s != 0 && ctx.playing) phase_ = std::fmod(ctx.beat / kSpeedBeats[s] + offset, 1.0); // locked to the song
    const float depth = Get(kDepth) / 100.f, mix = Get(kMix) / 100.f;
    const float smoothMs = Get(kSmooth) / 100.f * 15.f; // up to 15 ms
    const float sc = smoothMs <= .01f ? 1.f : 1.f - std::exp(-1.f / (smoothMs / 1000.f * rate_));
    for (int i = 0; i < frames; ++i) {
        const float y = Eval(pts, n, float(phase_));
        const float target = 1.f - depth * (1.f - y);
        gain_ += (target - gain_) * sc;
        const float g = 1.f - mix + mix * gain_;
        lr[2 * i] *= g;
        lr[2 * i + 1] *= g;
        phase_ += inc;
        if (phase_ >= 1) phase_ -= std::floor(phase_);
    }
    shownPhase.store(float(phase_), std::memory_order_relaxed);
}

std::unique_ptr<Effect> MakeCurveGate() { return std::make_unique<CurveGate>(); }

} // namespace daw
