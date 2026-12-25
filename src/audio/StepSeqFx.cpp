#include "audio/StepSeqFx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace daw {

namespace {
const char* const kRateNames[StepSeqFx::kRates] = {"1/32", "1/16T", "1/16", "1/8T", "1/8", "1/4T", "1/4", "1/2", "BAR"};
constexpr double kRateBeats[StepSeqFx::kRates] = {.125, 1.0 / 6, .25, 1.0 / 3, .5, 2.0 / 3, 1, 2, 4};
}

const char* StepSeqFx::RateName(int rate) { return kRateNames[std::clamp(rate, 0, kRates - 1)]; }
double StepSeqFx::RateBeats(int rate) { return kRateBeats[std::clamp(rate, 0, kRates - 1)]; }

// a new Step Sequencer: General MIDI drums, lowest lane first, a basic beat on the first three
StepSeqFx::Lane StepSeqFx::DefaultLane(int i)
{
    static const int keys[kLanes] = {36, 38, 39, 42, 46, 45, 50, 49};
    static const char* const steps[kLanes] = {"1000100010001000", "0000100000001000", "", "0010001000100010", "", "", "", ""};
    Lane l;
    l.key = keys[std::clamp(i, 0, kLanes - 1)];
    const char* s = steps[std::clamp(i, 0, kLanes - 1)];
    for (int k = 0; s[k] && k < kMaxSteps; ++k) l.cell[k] = uint8_t(s[k] - '0');
    return l;
}

StepSeqFx::StepSeqFx()
{
    ResetParams();
    for (int i = 0; i < kLanes; ++i) lanes_[size_t(i)] = DefaultLane(i);
    NotesReset();
}

const std::vector<ParamInfo>& StepSeqFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Trigger", K::Choice, 0, 1, 0, "", {"Song plays", "Always"}},
        {"Gate", K::Linear, 5, 100, 50, "%"},
    };
    return ps;
}

void StepSeqFx::NotesReset()
{
    std::fill(std::begin(offKey_), std::end(offKey_), -1);
    std::fill(std::begin(offAt_), std::end(offAt_), 0.0);
    freeClock_ = 0;
    lastEnd_ = -1;
    shownPos.store(-1, std::memory_order_relaxed);
}

void StepSeqFx::releaseAll(NoteBuf& out)
{
    for (int i = 0; i < kLanes; ++i)
        if (offKey_[i] >= 0) { out.push({false, offKey_[i], 0}); offKey_[i] = -1; }
}

void StepSeqFx::Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx)
{
    for (int i = 0; i < in.size(); ++i) out.push(in[i]); // keys played pass on
    const bool always = std::lround(Get(kTrigger)) == kTrigAlways;
    const double beats = frames * std::max(ctx.bpm, 1.0) / (60.0 * rate_);
    double pos;
    if (ctx.playing) pos = ctx.beat;
    else if (always) pos = freeClock_;
    else { releaseAll(out); lastEnd_ = -1; shownPos.store(-1, std::memory_order_relaxed); return; }
    freeClock_ = pos + beats;
    if (lastEnd_ >= 0 && std::fabs(pos - lastEnd_) > 1e-6) releaseAll(out); // the song jumped (a loop, a seek)
    const double end = pos + beats, eps = 1e-9;
    const float gate = Get(kGate) / 100.f;
    for (int i = 0; i < kLanes; ++i) // notes that end in this block
        if (offKey_[i] >= 0 && offAt_[i] < end - eps) { out.push({false, offKey_[i], 0}); offKey_[i] = -1; }
    std::unique_lock<std::mutex> lock(mu_, std::try_to_lock);
    if (lock.owns_lock())
        for (int i = 0; i < kLanes; ++i) {
            const Lane& l = lanes_[size_t(i)];
            const double L = RateBeats(l.rate), sw = l.swing / 100.0 * L;
            const int n = std::clamp(l.steps, 1, kMaxSteps);
            // the steps that start in this block (every second one moved by the swing)
            for (long k = long(std::floor(pos / L)) - 1; double(k) * L < end + L; ++k) {
                const double t = double(k) * L + ((k & 1) ? sw : 0);
                if (t < pos - eps || t >= end - eps) continue;
                const uint8_t c = l.cell[((k % n) + n) % n];
                if (!c) continue;
                if (offKey_[i] >= 0) out.push({false, offKey_[i], 0});
                const int vel = std::clamp(int(std::lround(127 * l.vel / 100 * (c == 2 ? .5f : 1.f))), 1, 127);
                out.push({true, l.key, vel});
                offKey_[i] = l.key;
                offAt_[i] = t + std::max(.01, gate * L);
            }
        }
    shownPos.store(pos, std::memory_order_relaxed);
    lastEnd_ = end;
}

std::string StepSeqFx::Status() const
{
    std::lock_guard<std::mutex> lock(mu_);
    int on = 0;
    for (const Lane& l : lanes_)
        for (int k = 0; k < l.steps; ++k) on += l.cell[k] != 0;
    return std::to_string(on) + " steps on";
}

StepSeqFx::Lanes StepSeqFx::GetLanes() const
{
    std::lock_guard<std::mutex> lock(mu_);
    return lanes_;
}

void StepSeqFx::SetLanes(const Lanes& lanes)
{
    Lanes l = lanes;
    for (Lane& x : l) {
        x.key = std::clamp(x.key, 0, 127);
        x.rate = std::clamp(x.rate, 0, kRates - 1);
        x.steps = std::clamp(x.steps, 1, kMaxSteps);
        x.vel = std::clamp(x.vel, 0.f, 100.f);
        x.swing = std::clamp(x.swing, -50.f, 50.f);
        for (uint8_t& c : x.cell) c = std::min<uint8_t>(c, 2);
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        lanes_ = l;
    }
    revision.fetch_add(1, std::memory_order_relaxed);
}

// the lanes as text: "key,rate,steps,velocity,swing,cells" per lane (cells: a digit per step), ';' between
std::string StepSeqFx::Data() const
{
    const Lanes ls = GetLanes();
    std::string o;
    char b[64];
    for (const Lane& l : ls) {
        std::snprintf(b, sizeof b, "%s%d,%d,%d,%.4g,%.4g,", o.empty() ? "" : ";", l.key, l.rate, l.steps, l.vel, l.swing);
        o += b;
        for (int k = 0; k < kMaxSteps; ++k) o += char('0' + l.cell[k]);
    }
    return o;
}

void StepSeqFx::SetData(const std::string& s)
{
    Lanes ls;
    for (int i = 0; i < kLanes; ++i) ls[size_t(i)] = DefaultLane(i);
    size_t i = 0;
    for (int lane = 0; lane < kLanes && i < s.size(); ++lane) {
        const size_t j = std::min(s.find(';', i), s.size());
        const std::string part = s.substr(i, j - i);
        Lane l;
        char cells[kMaxSteps + 8] = {};
        if (std::sscanf(part.c_str(), "%d,%d,%d,%f,%f,%20[0-9]", &l.key, &l.rate, &l.steps, &l.vel, &l.swing, cells) >= 5) {
            for (int k = 0; k < kMaxSteps && cells[k]; ++k) l.cell[k] = uint8_t(cells[k] - '0');
            ls[size_t(lane)] = l;
        }
        i = j + 1;
    }
    SetLanes(ls);
}

std::unique_ptr<Effect> MakeStepSeqFx() { return std::make_unique<StepSeqFx>(); }

} // namespace daw
