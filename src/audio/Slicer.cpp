#include "audio/Slicer.h"
#include <algorithm>
#include <cmath>

namespace daw {

namespace {
constexpr int kBeatChoices[] = {1, 2, 4, 8, 16, 32, 64};
constexpr int kMaxSlices = 128 - SlicerSynth::kFirstKey; // keys 60..127
}

const std::vector<ParamInfo>& SlicerParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Slice by", K::Choice, 0, 3, 0, "", {"Transients", "1/4 grid", "1/8 grid", "1/16 grid"}},
        {"Sensitivity", K::Linear, 0, 100, 50, "%"},
        {"Beats", K::Choice, 0, 6, 3, "", {"1", "2", "4", "8", "16", "32", "64"}},
        {"Pitch", K::Linear, -24, 24, 0, "st"},
        {"Fit to tempo", K::Toggle, 0, 1, 0},
        {"Attack", K::Log, .5f, 500, .5f, "ms"},
        {"Decay", K::Log, 10, 10000, 10000, "ms"},
        {"Declick", K::Toggle, 0, 1, 1},
        {"Play to end", K::Toggle, 0, 1, 0},
        {"Gate", K::Toggle, 0, 1, 0},
        {"Volume", K::Linear, -24, 12, 0, "dB"},
    };
    return ps;
}

int SlicerParams::BeatsOf(int choice) { return kBeatChoices[std::clamp(choice, 0, 6)]; }

void SlicerParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void SlicerParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

const char* SlicerBeatChoice(int beats)
{
    static const char* n[] = {"1", "2", "4", "8", "16", "32", "64"};
    for (int i = 0; i < 7; ++i)
        if (kBeatChoices[i] == beats) return n[i];
    return "?";
}

int GuessBeats(const SampleData& s)
{
    const double sec = s.Seconds();
    if (sec <= 0) return 4;
    int best = 4;
    double bestErr = 1e9;
    for (int b : kBeatChoices) {
        const double bpm = b * 60.0 / sec;
        const double err = std::fabs(std::log2(bpm / 120.0)); // nearest to 120 in tempo octaves
        if (err < bestErr) { bestErr = err; best = b; }
    }
    return best;
}

std::vector<size_t> FindSlices(const SampleData& s, int mode, float sensitivity, int beats)
{
    std::vector<size_t> out{0};
    if (s.frames < 16) return out;
    if (mode != SlicerParams::Transients) { // an even grid
        const int per = mode == SlicerParams::Grid4 ? 1 : mode == SlicerParams::Grid8 ? 2 : 4;
        const int n = std::min(kMaxSlices, std::max(1, beats * per));
        for (int i = 1; i < n; ++i) out.push_back(size_t(double(s.frames) * i / n));
        return out;
    }
    // level (dB) every 5 ms over 10 ms windows; an onset is a rise above the level of the 40 ms before
    const int hop = std::max(1, s.rate / 200), win = 2 * hop;
    const size_t nh = s.frames / size_t(hop);
    std::vector<float> db(nh, -120.f);
    auto mono = [&](size_t f) { return s.channels == 2 ? .5f * (s.data[2 * f] + s.data[2 * f + 1]) : s.data[f]; };
    float peak = -120;
    for (size_t h = 0; h < nh; ++h) {
        double e = 0;
        const size_t a = h * size_t(hop), b = std::min(s.frames, a + size_t(win));
        for (size_t f = a; f < b; ++f) e += double(mono(f)) * mono(f);
        db[h] = float(10 * std::log10(e / double(std::max<size_t>(1, b - a)) + 1e-12));
        peak = std::max(peak, db[h]);
    }
    const float sens = std::clamp(sensitivity, 0.f, 100.f) / 100.f;
    const float rise = 12.f - 9.5f * sens;                 // dB over the recent level: 12 (few slices) .. 2.5 (many)
    const float floorDb = peak - (30.f + 20.f * sens);     // ignore the quiet tail
    const size_t minGap = size_t(s.rate * (.10 - .06 * sens)); // 100 .. 40 ms between slices
    for (size_t h = 8; h < nh && out.size() < size_t(kMaxSlices); ++h) {
        float prev = 0;
        for (size_t k = h - 8; k < h; ++k) prev += db[k];
        prev /= 8;
        if (db[h] < floorDb || db[h] - prev < rise || db[h] < db[h - 1]) continue;
        // sample-accurate: the first sample reaching 10 % of this hit's peak (the hit is somewhere in
        // the 10 ms window of hop h, or just after), then 0.5 ms earlier, then back onto a zero crossing
        const size_t from = h * size_t(hop) > size_t(hop) ? h * size_t(hop) - size_t(hop) : 0;
        const size_t to = std::min(s.frames, h * size_t(hop) + size_t(win) + size_t(s.rate / 50)); // + 20 ms
        float pk = 0;
        for (size_t k = from; k < to; ++k) pk = std::max(pk, std::fabs(mono(k)));
        size_t f = from;
        while (f < to && std::fabs(mono(f)) < .1f * pk) ++f;
        const size_t pre = size_t(s.rate / 2000); // 0.5 ms
        f = f > pre ? f - pre : 0;
        size_t best = f; // nearest zero crossing at or before f, within 1 ms
        for (size_t k = f; k > 0 && k + size_t(s.rate / 1000) > f; --k)
            if ((mono(k) >= 0) != (mono(k - 1) >= 0)) { best = k; break; }
        if (best >= out.back() + minGap) out.push_back(best);
        while (h + 1 < nh && db[h + 1] >= db[h]) ++h; // skip the rest of this rise
    }
    return out;
}

/* ------------------------------------------------------------ voices */

std::shared_ptr<const SliceSet> SlicerSynth::SetSlices(std::shared_ptr<const SliceSet> s)
{
    Kill();
    set_.swap(s);
    return s;
}

void SlicerSynth::NoteOn(int key, float velocity)
{
    if (!set_ || !set_->sample || !params_) return;
    const int idx = key - kFirstKey;
    if (idx < 0 || idx >= int(set_->starts.size())) return;
    for (Voice& v : voices_) // a slice played again cuts itself (quick fade)
        if (v.on && v.key == key && !v.releasing) { v.releasing = true; v.rel = 1.f / (.004f * 48000); }
    Voice* v = nullptr;
    for (Voice& x : voices_)
        if (!x.on) { v = &x; break; }
    if (!v) { // steal the oldest
        v = &voices_[0];
        for (Voice& x : voices_)
            if (x.age < v->age) v = &x;
    }
    const bool rev = size_t(idx) < set_->reverse.size() && set_->reverse[size_t(idx)];
    const bool toEnd = params_->Get(SlicerParams::kPlayToEnd) >= .5f;
    *v = {};
    v->on = v->held = true;
    v->key = key;
    v->lo = double(set_->starts[size_t(idx)]);
    v->hi = double(toEnd && !rev ? set_->sample->frames : set_->End(size_t(idx)));
    v->dir = rev ? -1 : 1;
    v->pos = rev ? v->hi - 1 : v->lo;
    v->gain = velocity;
    v->env = 0;
    v->age = ++counter_;
}

void SlicerSynth::NoteOff(int key)
{
    if (!params_) return;
    const bool gated = params_->Get(SlicerParams::kGate) >= .5f || params_->Get(SlicerParams::kPlayToEnd) >= .5f;
    for (Voice& v : voices_)
        if (v.on && v.key == key && v.held) {
            v.held = false;
            if (gated && !v.releasing) { v.releasing = true; v.rel = 0; } // rate set in Render (15 ms)
        }
}

void SlicerSynth::ReleaseAll()
{
    for (Voice& v : voices_)
        if (v.on) { v.held = false; v.releasing = true; v.rel = 0; }
}

void SlicerSynth::Kill()
{
    for (Voice& v : voices_) v = {};
}

int SlicerSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.on;
    return n;
}

void SlicerSynth::Render(float* out, int frames, int rate, double bpm)
{
    if (!set_ || !set_->sample || !params_) return;
    const SampleData& s = *set_->sample;
    const SlicerParams& p = *params_;
    double step = double(s.rate) / rate * std::pow(2.0, p.Get(SlicerParams::kPitch) / 12.0);
    if (p.Get(SlicerParams::kFit) >= .5f) step *= std::max(bpm, 1.0) / set_->Bpm(); // like tape: speed (and pitch) follow the tempo
    step *= tune_; // the master Pitch
    const float att = 1.f / std::max(1.f, p.Get(SlicerParams::kAttack) / 1000.f * float(rate));
    const float decMs = p.Get(SlicerParams::kDecay);
    const float dec = decMs >= 9999.f ? 1.f : std::exp(-1.f / (decMs / 1000.f * float(rate)));
    const bool declick = p.Get(SlicerParams::kDeclick) >= .5f;
    const double edge = declick ? .003 * s.rate : 0; // fade over the last 3 ms of the slice
    const float relDefault = 1.f / (.015f * float(rate));
    const float vol = std::pow(10.f, p.Get(SlicerParams::kVolume) / 20.f);
    const bool stereo = s.channels == 2;
    for (Voice& v : voices_) {
        if (!v.on) continue;
        if (v.releasing && v.rel == 0) v.rel = relDefault;
        bool attacking = v.env < 1 && !v.releasing;
        for (int i = 0; i < frames; ++i) {
            if (v.releasing) {
                v.env -= v.rel;
                if (v.env <= 0) { v.on = false; break; }
            } else if (attacking) {
                v.env += att;
                if (v.env >= 1) { v.env = 1; attacking = false; }
            } else v.env *= dec;
            const double left = v.dir > 0 ? v.hi - v.pos : v.pos - v.lo; // frames to the slice edge
            if (left <= 1) { v.on = false; break; }
            float g = v.env * v.gain * vol;
            if (edge > 0 && left < edge) g *= float(left / edge);
            const size_t i0 = size_t(v.pos);
            const float f = float(v.pos - double(i0));
            const size_t i1 = std::min(s.frames - 1, i0 + 1);
            float l, r;
            if (stereo) {
                l = s.data[2 * i0] + (s.data[2 * i1] - s.data[2 * i0]) * f;
                r = s.data[2 * i0 + 1] + (s.data[2 * i1 + 1] - s.data[2 * i0 + 1]) * f;
            } else l = r = s.data[i0] + (s.data[i1] - s.data[i0]) * f;
            out[2 * i] += l * g;
            out[2 * i + 1] += r * g;
            v.pos += step * v.dir;
            if (v.env < 1e-5f && !attacking) { v.on = false; break; }
        }
    }
}

} // namespace daw
