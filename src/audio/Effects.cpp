#include "audio/Effects.h"
#include "audio/FxUtil.h"
#include "NoteNames.h"
#include "ui/Fft.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>

namespace daw {

using namespace fx;

/* ------------------------------------------------------------ parameters */

float ParamToNorm(const ParamInfo& p, float v)
{
    v = std::clamp(v, p.min, p.max);
    if (p.max <= p.min) return 0;
    if (p.kind == ParamInfo::Kind::Log && p.min > 0) return std::log(v / p.min) / std::log(p.max / p.min);
    return (v - p.min) / (p.max - p.min);
}

float ParamFromNorm(const ParamInfo& p, float n)
{
    n = std::clamp(n, 0.f, 1.f);
    float v = p.kind == ParamInfo::Kind::Log && p.min > 0 ? p.min * std::pow(p.max / p.min, n) : p.min + n * (p.max - p.min);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    return std::clamp(v, p.min, p.max);
}

std::string FormatParam(const ParamInfo& p, float v)
{
    char b[48];
    switch (p.kind) {
    case ParamInfo::Kind::Hidden: return std::to_string(int(v));
    case ParamInfo::Kind::SidechainRef: return v >= 1 ? "#" + std::to_string(int(v)) : "Off";
    case ParamInfo::Kind::ChannelRef: return v >= 1 ? "CH " + std::to_string(int(v)) : "None";
    case ParamInfo::Kind::Choice: {
        const int i = int(std::lround(v));
        return i >= 0 && i < int(p.choices.size()) ? p.choices[i] : "?";
    }
    case ParamInfo::Kind::Toggle: return v >= .5f ? "On" : "Off";
    default: break;
    }
    const std::string unit = p.unit;
    if (unit == "Hz" && v >= 1000) std::snprintf(b, sizeof b, "%.1f kHz", v / 1000);
    else if (unit == "ms" && v >= 1000) std::snprintf(b, sizeof b, "%.2f s", v / 1000);
    else if (unit == ":1") std::snprintf(b, sizeof b, "%.1f:1", v);
    else if (std::fabs(v) >= 100 || unit == "%") std::snprintf(b, sizeof b, "%.0f %s", v, p.unit);
    else if (std::fabs(v) >= 10) std::snprintf(b, sizeof b, "%.1f %s", v, p.unit);
    else std::snprintf(b, sizeof b, "%.2f %s", v, p.unit);
    return b;
}

void Effect::Set(int i, float v)
{
    const auto& ps = Params();
    if (i < 0 || i >= int(ps.size())) return;
    v = std::clamp(v, ps[i].min, ps[i].max);
    if (ps[i].kind != ParamInfo::Kind::Linear && ps[i].kind != ParamInfo::Kind::Log) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

void Effect::ResetParams()
{
    const auto& ps = Params();
    for (size_t i = 0; i < ps.size() && i < kMaxParams; ++i) p_[i].store(ps[i].def, std::memory_order_relaxed);
}

void Effect::ApplyPreset(size_t i)
{
    const auto& pr = Presets();
    if (i >= pr.size()) return;
    // what presets do not set stays: hidden values (a modulator's target, a Sidechain's ID), the
    // channel / sidechain picked
    const auto& ps = Params();
    std::vector<float> keep(ps.size());
    auto kept = [&](size_t k) { return ps[k].kind == ParamInfo::Kind::Hidden || ps[k].kind == ParamInfo::Kind::SidechainRef || ps[k].kind == ParamInfo::Kind::ChannelRef; };
    for (size_t k = 0; k < ps.size() && k < size_t(kMaxParams); ++k) keep[k] = Get(int(k));
    ResetParams();
    for (size_t k = 0; k < ps.size() && k < size_t(kMaxParams); ++k)
        if (kept(k)) p_[k].store(keep[k], std::memory_order_relaxed);
    for (const auto& [k, v] : pr[i].values) Set(k, v);
}

int Effect::MatchPreset() const
{
    const auto& ps = Params();
    const auto& pr = Presets();
    for (size_t i = 0; i < pr.size(); ++i) {
        bool same = true;
        for (size_t k = 0; k < ps.size() && same; ++k) {
            if (ps[k].kind == ParamInfo::Kind::Hidden || ps[k].kind == ParamInfo::Kind::SidechainRef || ps[k].kind == ParamInfo::Kind::ChannelRef) continue;
            float want = ps[k].def;
            for (const auto& [idx, v] : pr[i].values)
                if (size_t(idx) == k) want = v;
            same = std::fabs(Get(int(k)) - want) < 1e-4f * std::max(1.f, std::fabs(want));
        }
        if (same) return int(i);
    }
    return -1;
}


/* ------------------------------------------------------------ sidechain */

namespace {
struct BusSlot {
    std::atomic<float> value{0};
    std::atomic<uint64_t> block{0}; // block + 1 of the last write (0 = never)
};
BusSlot g_bus[kMaxSidechainId + 1];
} // namespace

void SidechainPublish(int id, float value, uint64_t block)
{
    if (id < 1 || id > kMaxSidechainId) return;
    g_bus[id].value.store(value, std::memory_order_relaxed);
    g_bus[id].block.store(block + 1, std::memory_order_release);
}

bool SidechainRead(int id, uint64_t block, float& value)
{
    if (id < 1 || id > kMaxSidechainId) return false;
    const uint64_t b = g_bus[id].block.load(std::memory_order_acquire);
    if (b == 0 || b + 2 < block + 1) return false; // never written, or older than two blocks
    value = g_bus[id].value.load(std::memory_order_relaxed);
    return true;
}

Sidechain::~Sidechain()
{
    const int id = Id();
    if (id >= 1 && id <= kMaxSidechainId) g_bus[id].block.store(0, std::memory_order_release); // gone: readers switch off at once
}

const std::vector<ParamInfo>& Sidechain::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Base", K::Linear, 0, 100, 0, "%"},
        {"Volume", K::Linear, 0, 200, 100, "%"},
        {"Tension", K::Linear, -100, 100, 0, "%"},
        {"Decay", K::Log, 1, 2000, 200, "ms"},
        {"Invert", K::Toggle, 0, 1, 0},
        {"Mute", K::Toggle, 0, 1, 0},
        {"ID", K::Hidden, 1, float(kMaxSidechainId), 1},
    };
    return ps;
}

void Sidechain::Process(float* lr, int frames, const FxContext& ctx)
{
    const float step = 1.f / std::max(1.f, Get(kDecay) / 1000.f * rate_);
    const float shape = std::pow(2.f, Get(kTension) / 50.f); // -100 -> 0.25 (fast fall, long tail), +100 -> 4 (hold, then drop)
    float blockMax = 0;
    for (int i = 0; i < frames; ++i) {
        const float x = std::max(std::fabs(lr[2 * i]), std::fabs(lr[2 * i + 1]));
        if (x >= env_) { peak_ = x; phase_ = 1; } // instant attack: restart the fall from the new peak
        else phase_ = std::max(0.f, phase_ - step);
        env_ = peak_ * std::pow(phase_, 1.f / shape);
        blockMax = std::max(blockMax, env_);
    }
    if (Get(kMute) >= .5f) std::fill(lr, lr + 2 * frames, 0.f);
    const float base = Get(kBase) / 100.f, vol = Get(kVolume) / 100.f;
    const float v = std::clamp(Get(kInvert) >= .5f ? base - vol * blockMax : base + vol * blockMax, 0.f, 1.f);
    value_.store(v, std::memory_order_relaxed);
    SidechainPublish(Id(), v, ctx.block);
}

std::string Sidechain::Status() const
{
    char b[48];
    std::snprintf(b, sizeof b, "#%d  out %.2f", Id(), Value());
    return b;
}

/* ------------------------------------------------------------ analyzer */

SampleRing::SampleRing() : l_(new std::atomic<float>[kSize]), r_(new std::atomic<float>[kSize])
{
    for (int i = 0; i < kSize; ++i) { l_[i].store(0.f, std::memory_order_relaxed); r_[i].store(0.f, std::memory_order_relaxed); }
}

void SampleRing::Push(float l, float r)
{
    l_[w_ % kSize].store(l, std::memory_order_relaxed);
    r_[w_ % kSize].store(r, std::memory_order_relaxed);
    ++w_;
}

int SampleRing::Capture(float* l, float* r, int n) const
{
    const uint64_t w = written_.load(std::memory_order_acquire);
    n = int(std::min<uint64_t>(uint64_t(std::min(n, kSize)), w));
    for (int i = 0; i < n; ++i) {
        const uint64_t k = (w - uint64_t(n) + uint64_t(i)) % kSize;
        l[i] = l_[k].load(std::memory_order_relaxed);
        r[i] = r_[k].load(std::memory_order_relaxed);
    }
    return n;
}

Analyzer::Analyzer() : mom_(-INFINITY), short_(-INFINITY) {}

const std::vector<ParamInfo>& Analyzer::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"View", K::Choice, 0, 1, 0, "", {"Spectrum", "Sonogram"}},
        {"Source", K::Choice, 0, 4, 0, "", {"Mid (L+R)", "Side (L-R)", "Left", "Right", "Left + Right"}},
        {"FFT size", K::Choice, 0, 3, 2, "", {"1024", "2048", "4096", "8192"}},
        {"Smoothing", K::Choice, 0, 3, 2, "", {"Off", "1/12 oct", "1/6 oct", "1/3 oct"}},
        {"Slope", K::Choice, 0, 3, 2, "", {"0 dB/oct", "3 dB/oct", "4.5 dB/oct", "6 dB/oct"}},
        {"Speed", K::Choice, 0, 2, 1, "", {"Fast", "Medium", "Slow"}},
        {"Range", K::Choice, 0, 2, 1, "", {"60 dB", "90 dB", "120 dB"}},
        {"Peak hold", K::Toggle, 0, 1, 1},
    };
    return ps;
}

void Analyzer::Prepare(int rate)
{
    rate_ = rate;
    // ITU-R BS.1770 K-weighting, designed for this sample rate (same constants as libebur128)
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = .7071752369554196;
        const double K = std::tan(3.14159265358979 * f0 / rate), Vh = std::pow(10.0, G / 20), Vb = std::pow(Vh, .4996667741545416);
        const double a0 = 1 + K / Q + K * K;
        shelf_.b0 = float((Vh + Vb * K / Q + K * K) / a0);
        shelf_.b1 = float(2 * (K * K - Vh) / a0);
        shelf_.b2 = float((Vh - Vb * K / Q + K * K) / a0);
        shelf_.a1 = float(2 * (K * K - 1) / a0);
        shelf_.a2 = float((1 - K / Q + K * K) / a0);
    }
    {
        const double f0 = 38.13547087602444, Q = .5003270373238773;
        const double K = std::tan(3.14159265358979 * f0 / rate), a0 = 1 + K / Q + K * K;
        highpass_.b0 = 1;
        highpass_.b1 = -2;
        highpass_.b2 = 1;
        highpass_.a1 = float(2 * (K * K - 1) / a0);
        highpass_.a2 = float((1 - K / Q + K * K) / a0);
    }
    blockLen_ = std::max(1, rate / 10);
    blockSum_ = 0;
    blockN_ = blockIdx_ = blocksFilled_ = 0;
}

void Analyzer::Process(float* lr, int frames, const FxContext&)
{
    float peak = peak_.load(std::memory_order_relaxed) * std::exp(-frames / (1.5f * rate_)); // meter falls back
    for (int i = 0; i < frames; ++i) {
        const float l = lr[2 * i], r = lr[2 * i + 1];
        ring_.Push(l, r);
        peak = std::max(peak, std::max(std::fabs(l), std::fabs(r)));
        const float kl = highpass_.run(shelf_.run(l, 0), 0), kr = highpass_.run(shelf_.run(r, 1), 1);
        blockSum_ += double(kl) * kl + double(kr) * kr;
        if (++blockN_ == blockLen_) { // a 100 ms block is complete: update momentary and short-term
            blocks_[blockIdx_] = blockSum_ / blockLen_;
            blockIdx_ = (blockIdx_ + 1) % 30;
            blocksFilled_ = std::min(blocksFilled_ + 1, 30);
            blockSum_ = 0;
            blockN_ = 0;
            auto lufs = [&](int n) {
                double sum = 0;
                for (int k = 1; k <= n; ++k) sum += blocks_[(blockIdx_ - k + 30) % 30];
                const double ms = sum / n;
                return ms > 1e-12 ? float(-0.691 + 10 * std::log10(ms)) : -INFINITY;
            };
            mom_.store(lufs(std::min(4, blocksFilled_)), std::memory_order_relaxed);
            short_.store(lufs(blocksFilled_), std::memory_order_relaxed);
        }
    }
    ring_.Publish();
    peak_.store(peak, std::memory_order_relaxed);
}

float Analyzer::PeakDb() const
{
    const float p = peak_.load(std::memory_order_relaxed);
    return p > 1e-6f ? 20 * std::log10(p) : -INFINITY;
}

/* ------------------------------------------------------------ squash (multiband up / down) */

void Squash::Svf::set(float fc, int rate)
{
    const float g = std::tan(3.14159265f * std::min(fc, rate * .45f) / rate);
    a1 = 1.f / (1.f + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
}

void Squash::Svf::run(float x, float& lp, float& hp)
{
    const float v3 = x - ic2;
    const float v1 = a1 * ic1 + a2 * v3;
    const float v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1;
    ic2 = 2 * v2 - ic2;
    lp = v2;
    hp = x - k * v1 - v2;
}

const std::vector<ParamInfo>& Squash::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Depth", K::Linear, 0, 100, 100, "%"},
        {"Time", K::Linear, 0, 400, 100, "%"},
        {"In Gain", K::Linear, -24, 24, 0, "dB"},
        {"Out Gain", K::Linear, -24, 24, 0, "dB"},
        {"Upward", K::Linear, 0, 100, 100, "%"},
        {"Downward", K::Linear, 0, 100, 100, "%"},
        {"Low gain", K::Linear, -24, 24, 0, "dB"},
        {"Mid gain", K::Linear, -24, 24, 0, "dB"},
        {"High gain", K::Linear, -24, 24, 0, "dB"},
        {"Low / mid", K::Log, 40, 1000, 120, "Hz"},
        {"Mid / high", K::Log, 1000, 12000, 2500, "Hz"},
    };
    return ps;
}

void Squash::Prepare(int rate)
{
    rate_ = rate;
    for (int c = 0; c < 2; ++c) { xLow_[c] = Lr4{}; xHigh_[c] = Lr4{}; allpass_[c] = Lr4{}; }
    fLow_ = fHigh_ = -1;
    for (int b = 0; b < 3; ++b) {
        env_[b] = 0;
        gain_[b] = 0;
        level_[b].store(-120.f, std::memory_order_relaxed);
        gainOut_[b].store(0.f, std::memory_order_relaxed);
    }
}

void Squash::Process(float* lr, int frames, const FxContext&)
{
    const float fl = Get(kLowXover), fh = std::max(Get(kHighXover), fl * 1.5f);
    if (fl != fLow_ || fh != fHigh_) { // coefficients only (states kept: no click when turning the knobs)
        fLow_ = fl;
        fHigh_ = fh;
        for (int c = 0; c < 2; ++c) {
            for (Svf* s : {&xLow_[c].lp1, &xLow_[c].lp2, &xLow_[c].hp1, &xLow_[c].hp2}) s->set(fl, rate_);
            for (Svf* s : {&xHigh_[c].lp1, &xHigh_[c].lp2, &xHigh_[c].hp1, &xHigh_[c].hp2, &allpass_[c].lp1, &allpass_[c].lp2,
                           &allpass_[c].hp1, &allpass_[c].hp2})
                s->set(fh, rate_);
        }
    }
    // per-band attack / release (low bands slower), scaled by Time
    static const float kAttack[3] = {.040f, .020f, .010f}, kRelease[3] = {.280f, .200f, .130f};
    const float time = std::max(Get(kTime) / 100.f, .01f);
    float att[3], rel[3];
    for (int b = 0; b < 3; ++b) {
        att[b] = 1.f - smoothCoef(kAttack[b] * time, rate_);
        rel[b] = 1.f - smoothCoef(kRelease[b] * time, rate_);
    }
    const float up = Get(kUpward) / 100.f, down = Get(kDownward) / 100.f, depth = Get(kDepth) / 100.f;
    const float inG = dbToGain(Get(kInGain)), outG = dbToGain(Get(kOutGain));
    const float bandG[3] = {Get(kLowGain), Get(kMidGain), Get(kHighGain)};
    constexpr float kDownRatio = 6, kUpRatio = 3, kMaxLift = 24, kFloor = -80;
    float peakLevel[3] = {-120, -120, -120};
    for (int i = 0; i < frames; ++i) {
        float band[3][2];
        for (int c = 0; c < 2; ++c) {
            const float x = lr[2 * i + c] * inG;
            float lo, rest, mid, hi, a, b2;
            xLow_[c].split(x, lo, rest);
            xHigh_[c].split(rest, mid, hi);
            allpass_[c].split(lo, a, b2); // low band through the high crossover's allpass: bands sum flat
            band[0][c] = a + b2;
            band[1][c] = mid;
            band[2][c] = hi;
        }
        float outL = 0, outR = 0;
        for (int b = 0; b < 3; ++b) {
            // peak follower on the amplitude (in dB it would sag at every zero crossing)
            const float x = std::max(std::fabs(band[b][0]), std::fabs(band[b][1]));
            env_[b] = x > env_[b] ? att[b] * env_[b] + (1 - att[b]) * x : rel[b] * env_[b] + (1 - rel[b]) * x;
            const float lev = 20.f * std::log10(env_[b] + 1e-9f);
            peakLevel[b] = std::max(peakLevel[b], lev);
            float target = 0; // dB
            if (lev > kDownThresh) target = -(lev - kDownThresh) * (1 - 1 / kDownRatio) * down;
            else if (lev < kUpThresh && lev > kFloor) target = std::min(kMaxLift, (kUpThresh - lev) * (1 - 1 / kUpRatio)) * up;
            gain_[b] += (target - gain_[b]) * (1 - att[b]); // smooth the gain itself too
            const float g = dbToGain(gain_[b] + bandG[b]);
            outL += band[b][0] * g;
            outR += band[b][1] * g;
        }
        const float dl = lr[2 * i] * inG, dr = lr[2 * i + 1] * inG;
        lr[2 * i] = (dl * (1 - depth) + outL * depth) * outG;
        lr[2 * i + 1] = (dr * (1 - depth) + outR * depth) * outG;
    }
    for (int b = 0; b < 3; ++b) {
        level_[b].store(peakLevel[b], std::memory_order_relaxed);
        gainOut_[b].store(gain_[b], std::memory_order_relaxed);
    }
}

std::string Squash::Status() const
{
    char b[64];
    std::snprintf(b, sizeof b, "L %+.1f  M %+.1f  H %+.1f dB", GainDb(0), GainDb(1), GainDb(2));
    return b;
}

/* ------------------------------------------------------------ stereoscope */

const std::vector<ParamInfo>& Stereoscope::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Mode", K::Choice, 0, 2, 0, "", {"Goniometer", "Polar", "Panorama"}},
        {"Solo", K::Choice, 0, 4, 0, "", {"Off", "Mid", "Side", "Left", "Right"}},
        {"Auto gain", K::Toggle, 0, 1, 1},
        {"Zoom", K::Log, .25f, 16, 1, "x", {}, kAutoGain},
        {"Persistence", K::Linear, 0, 100, 50, "%"},
    };
    return ps;
}

void Stereoscope::Process(float* lr, int frames, const FxContext&)
{
    const double a = 1.0 - std::exp(-double(frames) / (.3 * rate_)); // ~300 ms smoothing, once per block
    double lr2 = 0, ll = 0, rr = 0, mm = 0, ss = 0;
    for (int i = 0; i < frames; ++i) {
        const float l = lr[2 * i], r = lr[2 * i + 1];
        ring_.Push(l, r);
        lr2 += double(l) * r; ll += double(l) * l; rr += double(r) * r;
        const double m = (l + r) * .5, s = (l - r) * .5;
        mm += m * m; ss += s * s;
    }
    ring_.Publish();
    cLR_ += (lr2 / frames - cLR_) * a; cLL_ += (ll / frames - cLL_) * a; cRR_ += (rr / frames - cRR_) * a;
    cM_ += (mm / frames - cM_) * a; cS_ += (ss / frames - cS_) * a;
    const double den = std::sqrt(cLL_ * cRR_);
    corr_.store(den > 1e-12 ? float(std::clamp(cLR_ / den, -1.0, 1.0)) : 1.f, std::memory_order_relaxed);
    width_.store(cM_ + cS_ > 1e-12 ? float(cS_ / (cM_ + cS_)) : 0.f, std::memory_order_relaxed);
    // balance: right vs left power; one silent side reads as fully left / right (+-60 dB)
    bal_.store(cLL_ + cRR_ > 1e-12 ? float(std::clamp(10 * std::log10((cRR_ + 1e-12) / (cLL_ + 1e-12)), -60.0, 60.0)) : 0.f,
               std::memory_order_relaxed);

    const int solo = int(Get(kSolo));
    if (solo == 0) return;
    for (int i = 0; i < frames; ++i) { // listen to one part, as mono
        const float l = lr[2 * i], r = lr[2 * i + 1];
        const float v = solo == 1 ? (l + r) * .5f : solo == 2 ? (l - r) * .5f : solo == 3 ? l : r;
        lr[2 * i] = lr[2 * i + 1] = v;
    }
}

std::string Stereoscope::Status() const
{
    char b[80];
    std::snprintf(b, sizeof b, "corr %+.2f  width %.0f%%  bal %+.1f dB%s", Correlation(), Width() * 100, BalanceDb(),
                  int(Get(kSolo)) ? "  SOLO" : "");
    return b;
}

/* ------------------------------------------------------------ oscilloscope */

const std::vector<ParamInfo>& Oscilloscope::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Sync", K::Choice, 0, 2, 0, "", {"Pitch", "Trigger", "Free"}},
        {"Cycles", K::Choice, 0, 5, 1, "", {"1", "2", "3", "4", "6", "8"}, kSync},
        {"Time", K::Log, 1, 500, 20, "ms"},
        {"Source", K::Choice, 0, 4, 0, "", {"Mid (L+R)", "Side (L-R)", "Left", "Right", "Left + Right"}},
        {"Auto gain", K::Toggle, 0, 1, 1},
        {"Zoom", K::Log, .25f, 16, 1, "x", {}, kAutoGain},
        {"Freeze", K::Toggle, 0, 1, 0},
    };
    return ps;
}

void Oscilloscope::Process(float* lr, int frames, const FxContext&)
{
    for (int i = 0; i < frames; ++i) ring_.Push(lr[2 * i], lr[2 * i + 1]);
    ring_.Publish();
}

std::string Oscilloscope::Status() const
{
    const float hz = detectedHz.load(std::memory_order_relaxed);
    if (hz <= 0) return "no pitch";
    static const char* const* const names = kPitchNames;
    const float midi = 69 + 12 * std::log2(hz / 440.f);
    const int key = int(std::lround(midi));
    char b[48];
    std::snprintf(b, sizeof b, "%.1f Hz  %s%d %+d ct", hz, names[((key % 12) + 12) % 12], key / 12 - 1, int(std::lround((midi - key) * 100)));
    return b;
}

std::string Analyzer::Status() const
{
    auto f = [](float v) {
        char b[16];
        if (std::isfinite(v) && v > -70) std::snprintf(b, sizeof b, "%.1f", v);
        else std::snprintf(b, sizeof b, "-inf");
        return std::string(b);
    };
    return "M " + f(Momentary()) + "  S " + f(ShortTerm()) + " LUFS   pk " + f(PeakDb()) + " dB";
}

namespace {

template <class T> std::unique_ptr<Effect> make() { return std::make_unique<T>(); }

} // namespace

std::unique_ptr<Effect> MakeEcho(); // BasicFx.cpp
std::unique_ptr<Effect> MakeFilter(); // BasicFx.cpp
std::unique_ptr<Effect> MakeReverb(); // BasicFx.cpp
std::unique_ptr<Effect> MakeCompressor(); // BasicFx.cpp
std::unique_ptr<Effect> MakeDistortion(); // BasicFx.cpp
std::unique_ptr<Effect> MakeChorus(); // ModDelayFx.cpp
std::unique_ptr<Effect> MakeFlanger(); // ModDelayFx.cpp
std::unique_ptr<Effect> MakeVibrato(); // ModDelayFx.cpp
std::unique_ptr<Effect> MakeStereoExpander(); // StereoExpander.cpp
std::unique_ptr<Effect> MakeArpeggiator(); // NoteFx.cpp
std::unique_ptr<Effect> MakeNoteGlide(); // NoteFx.cpp
std::unique_ptr<Effect> MakeNoteRandom(); // NoteFx.cpp
std::unique_ptr<Effect> MakeGraphicEq(); // GraphicEq.cpp
std::unique_ptr<Effect> MakeSampleReducer(); // SampleReducer.cpp
std::unique_ptr<Effect> MakeRadioFx(); // RadioFx.cpp
std::unique_ptr<Effect> MakePreampWarmth(); // GuitarFx.cpp
std::unique_ptr<Effect> MakeGreenOverdrive(); // GuitarFx.cpp
std::unique_ptr<Effect> MakeGuitarPhaser(); // GuitarFx.cpp
std::unique_ptr<Effect> MakeGuitarReverb(); // GuitarFx.cpp
std::unique_ptr<Effect> MakeYellowOverdrive(); // GuitarFx.cpp
std::unique_ptr<Effect> MakeOrangeDistortion(); // GuitarFx.cpp
std::unique_ptr<Effect> MakeWahWah(); // GuitarFx.cpp
std::unique_ptr<Effect> MakeGuitarChorus(); // GuitarFx.cpp
std::unique_ptr<Effect> MakeSpectralBender(); // SpectralBender.cpp
std::unique_ptr<Effect> MakeBinauralRoom(); // BinauralRoom.cpp
std::unique_ptr<Effect> MakeGuitarDelay(); // GuitarDelay.cpp (QDelay port)
std::unique_ptr<Effect> MakeWowFlutter();
std::unique_ptr<Effect> MakeCurveGate(); // CurveGate.cpp
std::unique_ptr<Effect> MakeLimiter();   // Limiter.cpp
std::unique_ptr<Effect> MakeHighPass();  // HighPass.cpp
std::unique_ptr<Effect> MakeLowPass();   // LowPass.cpp
std::unique_ptr<Effect> MakeNoiseFx();   // NoiseFx.cpp
std::unique_ptr<Effect> MakePitchShifter(); // PitchShifter.cpp
std::unique_ptr<Effect> MakeSpectralFreeze(); // SpectralFx.cpp
std::unique_ptr<Effect> MakeSpectralSmear();
std::unique_ptr<Effect> MakeSpectralRobot();
std::unique_ptr<Effect> MakeSpectralWhisper();
std::unique_ptr<Effect> MakeSpectralGate();
std::unique_ptr<Effect> MakeFreqShifter(); // FreqShifter.cpp
std::unique_ptr<Effect> MakeRingMod(); // RingMod.cpp
std::unique_ptr<Effect> MakeTransientShaper(); // TransientShaper.cpp
std::unique_ptr<Effect> MakeWaveShaper(); // WaveShaper.cpp
std::unique_ptr<Effect> MakeConvolution(); // Convolution.cpp
std::unique_ptr<Effect> MakeMultibandComp(); // MultibandComp.cpp
std::unique_ptr<Effect> MakeNoteCircle(); // NoteCircle.cpp
std::unique_ptr<Effect> MakeDrumCircle(); // DrumCircle.cpp
std::unique_ptr<Effect> MakeRouteFx(); // RouteFx.cpp
std::unique_ptr<Effect> MakeNoteDelay(); // NoteDelay.cpp
std::unique_ptr<Effect> MakeRecorderFx(); // RecorderFx.cpp
std::unique_ptr<Effect> MakePlayerFx(); // PlayerFx.cpp
std::unique_ptr<Effect> MakeMonoFx(); // MonoFx.cpp
std::unique_ptr<Effect> MakeStepSeqFx(); // StepSeqFx.cpp
std::unique_ptr<Effect> MakeNotepadFx(); // NotepadFx.cpp
std::unique_ptr<Effect> MakeShimmer(); // Shimmer.cpp
std::unique_ptr<Effect> MakeGlitchFx();  // GlitchFx.cpp
std::unique_ptr<Effect> MakeChordFx();   // ChordFx.cpp
std::unique_ptr<Effect> MakeLfoMod();    // ModFx.cpp
std::unique_ptr<Effect> MakeRandomMod();
std::unique_ptr<Effect> MakeFollowerMod();
std::unique_ptr<Effect> MakeStepsMod();
std::unique_ptr<Effect> MakeScaleFx();   // ScaleFx.cpp
std::unique_ptr<Effect> MakePitchFx();   // PitchFx.cpp
std::unique_ptr<Effect> MakeVelocityFx(); // VelocityFx.cpp
std::unique_ptr<Effect> MakePatternFx();  // PatternFx.cpp
std::unique_ptr<Effect> MakeTrackerFx();  // TrackerFx.cpp
std::unique_ptr<Effect> MakeTempoDelay(); // TempoDelay.cpp
std::unique_ptr<Effect> MakeVocoder();    // Vocoder.cpp
std::unique_ptr<Effect> MakeVoiceChanger(); // VoiceChanger.cpp

namespace {

} // namespace

const std::vector<EffectType>& EffectTypes()
{
    static const std::vector<EffectType> types = {
        {"echo", "Echo", "Delay with feedback, tempo sync, ping-pong", &MakeEcho},
        {"voicechanger", "Voice Changer", "Pitch and formant of a voice, separately (PSOLA): male <-> female, deeper, chipmunk; Robotic; mix", &MakeVoiceChanger},
        {"vocoder", "Vocoder", "On the voice channel: Carrier = an instrument channel (mute it); 8-32 bands, formant, sibilance, mixer", &MakeVocoder},
        {"tempodelay", "Tempo Delay", "Stereo delay in note steps: offsets, filters and cuts in the loop, cross feed, ducker, gate, mixer", &MakeTempoDelay},
        {"filter", "Filter", "Low/high/band-pass and notch with resonance", &MakeFilter},
        {"highpass", "High Pass", "Low cut, 6-48 dB/oct, resonance; sides only = mono bass", &MakeHighPass},
        {"lowpass", "Low Pass", "High cut, 6-48 dB/oct, resonance; sides or mid only", &MakeLowPass},
        {"pitchshift", "Pitch Shifter", "The audio up / down +-24 semitones, the tempo kept: Spectral (clean, chords) or Delay-line (quick, warbly); Mix", &MakePitchShifter},
        {"noise", "Noise", "The Noise Generator's 13 noises added to the audio: Follow (with the input's loudness) or Always (a steady bed)", &MakeNoiseFx},
        {"glitch", "Glitch", "Step-sequenced stutter, reverse, tape stop, gate, crush, pitch and filter, with chance per lane", &MakeGlitchFx},
        {"reverb", "Reverb", "Room reverb (Freeverb) with pre-delay", &MakeReverb},
        {"convolution", "Convolution", "Reverb (or cabinet, telephone...) from a sample: any sound's echo on the channel; built-in rooms, halls, plate", &MakeConvolution},
        {"shimmer", "Shimmer", "Lush reverb with a pitch shifter in its feedback: the tail rises an octave (fifth ...) each pass, angelic", &MakeShimmer},
        {"compressor", "Compressor", "Peak compressor, soft knee, parallel mix", &MakeCompressor},
        {"transient", "Transient Shaper", "Attack and sustain of every hit louder or quieter, at any level: punchy or soft drums, tight or roomy", &MakeTransientShaper},
        {"distortion", "Distortion", "Soft/hard clip, fuzz, wavefold with tone", &MakeDistortion},
        {"waveshaper", "Waveshaper", "Distortion by a drawn curve: soft saturation, clipping, tube, foldback, bit steps; oversampled", &MakeWaveShaper},
        {"chorus", "Chorus", "1-3 modulated voices: thicker, wider sound", &MakeChorus},
        {"flanger", "Flanger", "Swept comb filter (jet), feedback, tempo sync", &MakeFlanger},
        {"vibrato", "Vibrato", "Pitch vibrato in cents: shapes, sync, stereo, mid/side", &MakeVibrato},
        {"stereo", "Stereo Expander", "Mid/side widener, mono-compatible, bass mono", &MakeStereoExpander},
        {"mono", "Mono", "The chain from here on in mono: both sides the sum of left and right", &MakeMonoFx},
        {"notepad", "Notepad", "A text area for your notes (ideas, settings, lyrics); the sound passes unchanged", &MakeNotepadFx},
        {"analyzer", "Analyzer", "Spectrum / sonogram with loudness (LUFS) and peak meter", &make<Analyzer>},
        {"oscilloscope", "Oscilloscope", "Waveform display, pitch-synced so notes stand still", &make<Oscilloscope>},
        {"sidechain", "Sidechain", "Peak controller: drives a Compressor's sidechain by ID", &make<Sidechain>},
        {"stereoscope", "Stereoscope", "Goniometer, polar and per-frequency panorama; correlation", &make<Stereoscope>},
        {"multiband", "Multiband Compressor", "Four bands, each its own compressor (threshold, ratio, attack, release, gain, solo, bypass): mastering, de-essing, taming lows", &MakeMultibandComp},
        {"squash", "Squash", "3-band upward + downward compressor (OTT-style)", &make<Squash>},
        {"lfo", "LFO", "Modulation: moves a slider with a wave (sine, triangle, saw, square), Hz or tempo-synced", &MakeLfoMod},
        {"random", "Random", "Modulation: moves a slider to random values, in steps or gliding", &MakeRandomMod},
        {"follower", "Env Follower", "Modulation (envelope follower): moves a slider with the loudness of this or another channel", &MakeFollowerMod},
        {"steps", "Steps", "Modulation: moves a slider through 8 / 16 drawn values, tempo-synced", &MakeStepsMod},
        {"chord", "Chord", "Note effect: every note plays up to six more (shifts), strummed, by velocity or chance", &MakeChordFx},
        {"arp", "Arpeggiator", "Note effect: plays held notes in a pattern, tempo-synced", &MakeArpeggiator},
        {"glide", "Note Glide", "Note effect: mono, pitch slides between notes", &MakeNoteGlide},
        {"notecircle", "Note Circle", "Note effect: keyboards in rings under a turning disc you draw on; a key plays while a shape covers it", &MakeNoteCircle},
        {"drumcircle", "Drum Circle", "Note effect: a step sequencer in a circle, one note (drum) per ring; marked cells play as the playhead sweeps round", &MakeDrumCircle},
        {"route", "Route", "Note effect: brings in another channel's notes (at the end of its note chain, its input or after one of its note effects), so one sequencer plays several instruments", &MakeRouteFx},
        {"notedelay", "Note Delay", "Note effect: a latency; every note comes out later by a set time (ms or a note value)", &MakeNoteDelay},
        {"recorder", "Recorder", "Note effect: records the notes that reach it; drag the recording onto the piano roll", &MakeRecorderFx},
        {"player", "Player", "Note effect: plays a looped clip of notes from its own small piano roll; drop a MIDI file or a Recorder's recording on it", &MakePlayerFx},
        {"stepseq", "Step Sequencer", "Note effect: eight lanes of 1-16 steps, each its own key, rate, velocity and swing (polyrhythms); rotate, flip, random", &MakeStepSeqFx},
        {"pattern", "Pattern", "Note effect: a 16 / 32-step bass line (note, octave, accent, slide, tie / rest) started by a key", &MakePatternFx},
        {"tracker", "Tracker", "Note effect: one tracker column (note, volume, FX: arpeggio, slides, vibrato, retrigger, delay...) started by a key", &MakeTrackerFx},
        {"velocity", "Velocity", "Note effect: velocities onto a curve and range (drive, compand, random); clip, gate or fixed", &MakeVelocityFx},
        {"pitch", "Pitch", "Note effect: transpose by semitones or scale degrees; a range: block, fold or limit", &MakePitchFx},
        {"scale", "Scale", "Note effect: notes onto a scale (root, scale or a custom grid), transpose, fold, range", &MakeScaleFx},
        {"noterandom", "Note Random", "Note effect: a chance to move notes by random steps (add / sub / both)", &MakeNoteRandom},
        {"geq", "Graphic EQ", "10-band graphic equalizer, 31 Hz - 16 kHz, +-12 dB", &MakeGraphicEq},
        {"binaural", "Binaural Room", "Loudspeakers in a room over headphones (head model, reflections)", &MakeBinauralRoom},
        {"radio", "Radio", "A weak AM / shortwave station: fading, multipath swirl, static, whistles, a murmuring neighbour, mistuning; the hiss rises as the signal fades", &MakeRadioFx},
        {"samplereducer", "Sample Reducer", "Lo-fi sample rate reducer (remake of TbT Sample Reducer): 7 modes", &MakeSampleReducer},
        {"preamp", "Preamp Warmth", "Soft tube-style saturation: drive, bias (even harmonics), tone", &MakePreampWarmth},
        {"overdrive", "Green Overdrive", "Mid-hump overdrive (classic green pedal): drive, tone, level", &MakeGreenOverdrive},
        {"guitarphaser", "Guitar Phaser", "1970s 6-stage JFET phase shifter: 3 ramping speeds, 3 notches", &MakeGuitarPhaser},
        {"guitarreverb", "Guitar Reverb", "Late-60s amp spring reverb: 2-spring long tank, dwell, drip", &MakeGuitarReverb},
        {"overdrive2", "Yellow Overdrive", "Classic yellow overdrive: mid hump, asymmetric clipping, more drive", &MakeYellowOverdrive},
        {"distortion1", "Orange Distortion", "Classic orange hard-clipping distortion pedal: tone, level, dist", &MakeOrangeDistortion},
        {"wah", "Wah Wah", "Touch / auto / talking wah: up, down, sharp, humanizer, tempo, pedal", &MakeWahWah},
        {"spectral", "Spectral Bender", "Bends sound between pure tones and noise (spectral convolution)", &MakeSpectralBender},
        {"sfreeze", "Spectral Freeze", "Freeze: the sound of that moment held for ever (a drone / pad from anything); Fade, Blur, Mix", &MakeSpectralFreeze},
        {"ssmear", "Spectral Smear", "Every frequency's level drags out over Time: a ghostly wash, half reverb, half dream", &MakeSpectralSmear},
        {"srobot", "Spectral Robot", "Robot voice: anything at one buzzing pitch, words and timbre kept", &MakeSpectralRobot},
        {"swhisper", "Spectral Whisper", "Phases scrambled: breathy noise in the sound's own shape (whispered voice, ghost synth)", &MakeSpectralWhisper},
        {"sgate", "Spectral Gate", "Keeps the loudest frequencies (thin, whistly, underwater; or de-hiss), Invert: only the noise", &MakeSpectralGate},
        {"freqshift", "Frequency Shifter", "Every frequency moved by Hz: phasing, metallic bells, detuned radio; feedback spirals", &MakeFreqShifter},
        {"ringmod", "Ring Modulator", "The sound times a carrier wave (sine, triangle, square, saw): robot voices, bells; can follow the played note", &MakeRingMod},
        {"curvegate", "Curve Gate", "Volume follows a drawn curve in time with the song: gates, stutters, pumping", &MakeCurveGate},
        {"wowflutter", "Wow & Flutter", "Tape pitch wobble: slow drifting wow, fast flutter (ChowDSP model)", &MakeWowFlutter},
        {"guitardelay", "Guitar Delay", "Pedal delay (QDelay DSP): ping-pong, reverse, tape wow & flutter, saturation, ducking", &MakeGuitarDelay},
        {"guitarchorus", "Guitar Chorus", "Photocell vibe pedal: 4 phase stages, lamp throb, chorus / vibrato", &MakeGuitarChorus},
        {"limiter", "Limiter", "Lookahead brickwall limiter: maximize, true peak, soft clip, M/S, auto release", &MakeLimiter},
    };
    return types;
}

std::unique_ptr<Effect> MakeEffect(const std::string& id)
{
    for (const EffectType& t : EffectTypes())
        if (id == t.id) {
            auto fx = t.make();
            fx->ResetParams();
            return fx;
        }
    return nullptr;
}

} // namespace daw
