#include "audio/WaveShaper.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace daw {

namespace {

constexpr double kPi = 3.141592653589793;
constexpr int kDelay = 16; // the oversampling filters' delay, in samples at the song's rate

using Pts = std::vector<WaveShaper::Point>;

// the default: a straight diagonal (no change)
const Pts kClean = {{0, 0, 0}, {1, 1, 0}};

std::vector<std::pair<int, float>> values(int mode, const Pts& p, float pre = 0, float post = 0, float mix = 100)
{
    std::vector<std::pair<int, float>> v = {{WaveShaper::kMode, float(mode)}, {WaveShaper::kPre, pre}, {WaveShaper::kPost, post},
                                            {WaveShaper::kMix, mix}, {WaveShaper::kCountParam, float(p.size())}};
    for (size_t i = 0; i < p.size(); ++i) {
        v.push_back({WaveShaper::X(int(i)), p[i].x});
        v.push_back({WaveShaper::Y(int(i)), p[i].y});
        v.push_back({WaveShaper::Bend(int(i)), p[i].bend});
    }
    return v;
}

// a staircase of n levels over 0..1 (unipolar): the bit-crusher's steps
Pts stairs(int n)
{
    Pts p;
    for (int i = 0; i < n; ++i) {
        const float a = float(i) / n, b = float(i + 1) / n, y = float(i) / (n - 1);
        p.push_back({a, y, 0});
        p.push_back({b - .002f, y, 0});
    }
    p.back().x = 1;
    return p;
}

} // namespace

const std::vector<ParamInfo>& WaveShaper::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v = {
            {"Mode", K::Choice, 0, 1, 0, "", {"Unipolar", "Bipolar"}},
            {"Pre", K::Linear, -24, 24, 0, "dB"},
            {"Post", K::Linear, -24, 12, 0, "dB"},
            {"Mix", K::Linear, 0, 100, 100, "%"},
            {"Oversample", K::Choice, 0, 2, 1, "", {"Off", "2x", "4x"}},
            {"Center", K::Toggle, 0, 1, 1, ""},
        };
        ParamInfo count{"Points", K::Linear, 2, float(kMaxPoints), float(kClean.size()), ""};
        count.inView = true;
        v.push_back(count);
        static char names[kMaxPoints][3][24];
        for (int p = 0; p < kMaxPoints; ++p) {
            std::snprintf(names[p][0], 24, "Point %d x", p + 1);
            std::snprintf(names[p][1], 24, "Point %d y", p + 1);
            std::snprintf(names[p][2], 24, "Point %d bend", p + 1);
            const bool def = p < int(kClean.size());
            ParamInfo x{names[p][0], K::Linear, 0, 1, def ? kClean[size_t(p)].x : 1, ""};
            ParamInfo y{names[p][1], K::Linear, 0, 1, def ? kClean[size_t(p)].y : 1, ""};
            ParamInfo b{names[p][2], K::Linear, -1, 1, 0, ""};
            x.inView = y.inView = b.inView = true;
            v.push_back(x);
            v.push_back(y);
            v.push_back(b);
        }
        return v;
    }();
    return ps;
}

const std::vector<FxPreset>& WaveShaper::Presets() const
{
    // mode 0 unipolar (x, y: 0..1 = level 0..1, mirrored), 1 bipolar (x, y: 0..1 = -1..+1)
    static const std::vector<FxPreset> pr = {
        {"Clean (straight)", values(0, kClean)},
        {"Soft saturation", values(0, {{0, 0, .6f}, {1, 1, 0}}, 6, -3)},
        {"Warm tape", values(0, {{0, 0, .3f}, {1, .9f, 0}}, 3, 0)},
        {"Hard clip", values(0, {{0, 0, 0}, {.5f, 1, 0}, {1, 1, 0}}, 0, -3)},
        {"Tube (uneven)", values(1, {{0, .1f, 0}, {.5f, .5f, .6f}, {1, .92f, 0}}, 6, -2)},
        {"Fuzz", values(0, {{0, 0, .8f}, {.25f, .9f, 0}, {1, 1, 0}}, 12, -8)},
        {"Foldback", values(0, {{0, 0, 0}, {.4f, 1, 0}, {.7f, .2f, 0}, {1, .8f, 0}}, 6, -3)},
        {"Bit steps", values(0, stairs(8))},
        {"Rectifier (octave up)", values(1, {{0, 1, 0}, {.5f, .5f, 0}, {1, 1, 0}}, 0, -3)},
        {"Half-wave", values(1, {{0, .5f, 0}, {.5f, .5f, 0}, {1, 1, 0}}, 0, 0)},
        {"Gentle edge", values(0, {{0, 0, .3f}, {1, 1, 0}}, 2, -1, 50)},
    };
    return pr;
}

float WaveShaper::Eval(const Point* pts, int n, float x)
{
    if (n <= 0) return x;
    if (x <= pts[0].x) return pts[0].y;
    if (x >= pts[n - 1].x) return pts[n - 1].y;
    int i = 0;
    for (int k = 0; k < n - 1; ++k)
        if (pts[k].x <= x) i = k;
    const float x0 = pts[i].x, x1 = pts[i + 1].x, y0 = pts[i].y, y1 = pts[i + 1].y, span = x1 - x0;
    float t = span > 1e-6f ? std::clamp((x - x0) / span, 0.f, 1.f) : 1.f;
    const float b = pts[i].bend;
    if (b > 0) t = 1 - std::pow(1 - t, 1 + b * 4); // fast start, slow end
    else if (b < 0) t = std::pow(t, 1 - b * 4);     // slow start, fast end
    return y0 + (y1 - y0) * t;
}

int WaveShaper::Points(Point* out) const
{
    const int n = std::clamp(int(std::lround(Get(kCountParam))), 2, kMaxPoints);
    for (int p = 0; p < n; ++p) out[p] = {Get(X(p)), Get(Y(p)), Get(Bend(p))};
    std::stable_sort(out, out + n, [](const Point& a, const Point& b) { return a.x < b.x; });
    return n;
}

std::string WaveShaper::Status() const
{
    char b[48];
    std::snprintf(b, sizeof b, "%s, %+.0f dB in", Get(kMode) >= .5f ? "bipolar" : "unipolar", Get(kPre));
    return b;
}

void WaveShaper::rebuild()
{
    Point pts[kMaxPoints];
    const int n = Points(pts);
    for (int i = 0; i <= kTable; ++i) table_[size_t(i)] = Eval(pts, n, float(i) / kTable);
}

// x: the driven sample. Unipolar: |x| through the curve, the sign put back; bipolar: -1..+1 across
float WaveShaper::shape(float x) const
{
    float u, sign = 1;
    if (bipolar_) u = (std::clamp(x, -1.f, 1.f) + 1) * .5f;
    else { sign = x < 0 ? -1.f : 1.f; u = std::min(std::fabs(x), 1.f); }
    const float f = u * kTable;
    const int i = std::min(int(f), kTable - 1);
    const float y = table_[size_t(i)] + (table_[size_t(i) + 1] - table_[size_t(i)]) * (f - float(i));
    return bipolar_ ? y * 2 - 1 : sign * y;
}

void WaveShaper::setOversample(int factor)
{
    factor_ = factor;
    for (int c = 0; c < 2; ++c) { histIn_[c].clear(); histOut_[c].clear(); posIn_[c] = posOut_[c] = 0; }
    fir_.clear();
    if (factor <= 1) return;
    // windowed sinc (Blackman), cutoff a little under the song's Nyquist, at the high rate
    const int taps = 16 * factor + 1, mid = taps / 2;
    const double fc = .5 / factor * .9;
    fir_.resize(size_t(taps));
    double sum = 0;
    for (int k = 0; k < taps; ++k) {
        const double t = k - mid;
        const double s = t == 0 ? 2 * fc : std::sin(2 * kPi * fc * t) / (kPi * t);
        const double w = .42 - .5 * std::cos(2 * kPi * k / (taps - 1)) + .08 * std::cos(4 * kPi * k / (taps - 1));
        fir_[size_t(k)] = float(s * w);
        sum += s * w;
    }
    for (auto& h : fir_) h = float(h / sum); // unity gain at DC
    for (int c = 0; c < 2; ++c) {
        histIn_[c].assign(size_t((taps + factor - 1) / factor), 0.f);
        histOut_[c].assign(size_t(taps), 0.f);
    }
}

void WaveShaper::Prepare(int rate)
{
    rate_ = rate;
    sig_ = -1;
    setOversample(1 << std::clamp(int(Get(kOversample)), 0, 2));
    for (int c = 0; c < 2; ++c) { dry_[c].assign(kDelay, 0.f); dcX_[c] = dcY_[c] = 0; }
    dryPos_ = 0;
    peak_ = 0;
}

void WaveShaper::Process(float* lr, int frames, const FxContext&)
{
    // the curve changed: a new table (a few thousand evaluations, only on a change)
    double sig = Get(kMode) * 7 + Get(kCountParam) * 13;
    const int n = std::clamp(int(std::lround(Get(kCountParam))), 2, kMaxPoints);
    for (int p = 0; p < n; ++p) sig += Get(X(p)) * (p * 3 + 1.1) + Get(Y(p)) * (p * 5 + 2.3) + Get(Bend(p)) * (p * 7 + 3.7);
    if (sig != sig_) {
        sig_ = sig;
        bipolar_ = Get(kMode) >= .5f;
        rebuild();
    }
    const int factor = 1 << std::clamp(int(Get(kOversample)), 0, 2);
    if (factor != factor_) setOversample(factor);
    const float pre = std::pow(10.f, Get(kPre) / 20.f), post = std::pow(10.f, Get(kPost) / 20.f);
    const float mix = Get(kMix) / 100.f;
    const bool center = Get(kCenter) >= .5f;
    const float dcR = 1.f - float(2 * kPi * 5.0 / rate_); // (5 Hz)
    const int taps = int(fir_.size());
    float peak = 0;
    for (int i = 0; i < frames; ++i) {
        for (int c = 0; c < 2; ++c) {
            const float in = lr[2 * i + c];
            const float x = in * pre;
            peak = std::max(peak, std::fabs(x));
            float y;
            if (factor_ == 1) y = shape(x);
            else {
                // up: the input history through each phase of the filter (gain x factor)
                auto& hi = histIn_[c];
                const int hn = int(hi.size());
                posIn_[c] = (posIn_[c] + 1) % hn;
                hi[size_t(posIn_[c])] = x;
                // down: the shaped samples through the filter, one out of every factor, taken at the
                // first sub-sample (the input's own instant: the delay is exactly kDelay, the dry lines up)
                auto& ho = histOut_[c];
                y = 0;
                for (int p = 0; p < factor_; ++p) {
                    float v = 0;
                    for (int j = 0, k = p; k < taps; ++j, k += factor_)
                        v += fir_[size_t(k)] * hi[size_t((posIn_[c] - j + hn) % hn)];
                    posOut_[c] = (posOut_[c] + 1) % taps;
                    ho[size_t(posOut_[c])] = shape(v * float(factor_));
                    if (p == 0)
                        for (int k = 0; k < taps; ++k) y += fir_[size_t(k)] * ho[size_t((posOut_[c] - k + taps) % taps)];
                }
            }
            if (center) { // DC blocker
                const float o = y - dcX_[c] + dcR * dcY_[c];
                dcX_[c] = y;
                dcY_[c] = o;
                y = o;
            }
            // the dry part, delayed as much as the oversampling filters delay the wet part
            float d = in;
            if (factor_ > 1) {
                d = dry_[c][size_t(dryPos_)];
                dry_[c][size_t(dryPos_)] = in;
            }
            lr[2 * i + c] = d * (1 - mix) + y * post * mix;
        }
        if (factor_ > 1) dryPos_ = (dryPos_ + 1) % kDelay;
    }
    peak_ = std::max(peak, peak_ * .8f);
    shownIn.store(peak_, std::memory_order_relaxed);
}

std::unique_ptr<Effect> MakeWaveShaper() { return std::make_unique<WaveShaper>(); }

} // namespace daw
