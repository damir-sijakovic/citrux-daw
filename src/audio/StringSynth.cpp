#include "audio/StringSynth.h"
#include <algorithm>
#include <cmath>
#include <complex>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kChunk = 16; // pitch (bend, tension) and filters are updated every 16 samples

// body resonances: frequency, Q, gain (a few strong modes of each instrument's body)
struct Mode { float hz, q, gain; };
const Mode kBodies[4][4] = {
    {{98, 9, 1.0f}, {204, 12, .8f}, {390, 8, .55f}, {1050, 4, .35f}},  // guitar: the air and top-plate modes
    {{150, 6, .9f}, {310, 7, .7f}, {640, 6, .5f}, {1500, 3, .3f}},      // harp: the soundboard
    {{230, 10, .9f}, {470, 9, .7f}, {900, 7, .5f}, {2300, 4, .35f}},    // koto: a long paulownia box
    {{300, 10, .9f}, {610, 9, .75f}, {1250, 6, .5f}, {2600, 4, .35f}},  // mandolin: a small bright body
};

// phase delay (samples) at w of a one-pole low-pass y = (1-a) x + a y1
float lossDelay(float a, float w)
{
    return std::atan2(a * std::sin(w), 1 - a * std::cos(w)) / w;
}

// phase delay at w of a first-order allpass (c + z^-1) / (1 + c z^-1)
float allpassDelay(float c, float w)
{
    const std::complex<float> z1 = std::polar(1.f, -w);
    const std::complex<float> h = (c + z1) / (1.f + c * z1);
    float ph = std::arg(h);
    if (ph > 0) ph -= 2 * kPi;
    return -ph / w;
}

} // namespace

const std::vector<ParamInfo>& StringParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Decay", K::Log, .1f, 20, 3, "s"},
        {"Color", K::Linear, 0, 100, 55, "%"},
        {"Position", K::Linear, 2, 50, 15, "%"},
        {"Stiffness", K::Linear, 0, 100, 0, "%"},
        {"Tension", K::Linear, 0, 100, 25, "%"},
        {"Norm", K::Toggle, 0, 1, 1},
        {"Gate", K::Toggle, 0, 1, 0},
        {"Release", K::Log, 5, 2000, 120, "ms"},
        {"Velocity", K::Linear, 0, 100, 70, "%"},
        {"Widen", K::Linear, 0, 100, 30, "%"},
        {"Body", K::Choice, 0, 4, 1, "", {"None", "Guitar", "Harp", "Koto", "Mandolin"}},
        {"Body amount", K::Linear, 0, 100, 50, "%"},
        {"Volume", K::Linear, -24, 6, -6, "dB"},
    };
    return ps;
}

void StringParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void StringParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

void StringSynth::Prepare(int rate)
{
    rate_ = rate;
    if (mem_.empty()) mem_.assign(size_t(kVoices) * 2 * kMaxDelay, 0.f);
    for (int i = 0; i < kVoices; ++i) {
        Voice& v = voices_[i];
        for (int c = 0; c < 2; ++c) {
            v.s[c].buf = mem_.data() + (size_t(i) * 2 + size_t(c)) * kMaxDelay;
            if (v.excHist[c].size() != size_t(kMaxDelay)) v.excHist[c].assign(size_t(kMaxDelay), 0.f);
        }
    }
    Kill();
}

void StringSynth::Kill()
{
    for (Voice& v : voices_) {
        v.on = v.held = false;
        v.exc = v.excLen = 0;
        for (Str& s : v.s) {
            if (s.buf) std::fill(s.buf, s.buf + kMaxDelay, 0.f);
            s.lp = s.dcX = s.dcY = 0;
            for (auto& a : s.ap) a[0] = a[1] = 0;
        }
    }
    for (auto& ch : bodyZ_)
        for (auto& z : ch) z[0] = z[1] = 0;
}

int StringSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.on;
    return n;
}

void StringSynth::pluck(Voice& v, float velocity)
{
    v.vel = std::clamp(velocity, 0.f, 1.f);
    v.excLen = 0; // set by the first chunk (it knows the period)
    v.exc = -1;   // "pluck at the next chunk"
    v.excLp[0] = v.excLp[1] = 0;
    v.t = 0;
    v.released = false;
    v.held = true;
    v.on = true;
    v.quiet = 0;
}

void StringSynth::NoteOn(int key, float velocity)
{
    if (!params_ || mem_.empty() || key < 0 || key > 127) return;
    Voice* v = nullptr;
    for (Voice& x : voices_)
        if (x.on && x.key == key) { v = &x; break; } // the same string again: plucked while it rings
    if (!v)
        for (Voice& x : voices_)
            if (!x.on) { v = &x; break; }
    if (!v) { // the oldest
        v = &voices_[0];
        for (Voice& x : voices_)
            if (x.age < v->age) v = &x;
    }
    if (v->key != key || !v->on) { // a fresh string: silent
        for (Str& s : v->s) {
            std::fill(s.buf, s.buf + kMaxDelay, 0.f);
            s.lp = s.dcX = s.dcY = 0;
            for (auto& a : s.ap) a[0] = a[1] = 0;
        }
    }
    v->key = key;
    v->age = ++counter_;
    const float widen = params_->Get(StringParams::kWiden) / 100.f;
    v->detune[0] = -widen * 6;
    v->detune[1] = widen * 6;
    v->s[0].seed = 0x9e3779b9u ^ (counter_ * 2654435761u);
    v->s[1].seed = widen > 0 ? 0x85ebca6bu ^ (counter_ * 2246822519u) : v->s[0].seed;
    pluck(*v, velocity);
}

void StringSynth::NoteOff(int key)
{
    if (!params_) return;
    const bool gate = params_->Get(StringParams::kGate) >= .5f;
    for (Voice& v : voices_)
        if (v.on && v.held && v.key == key) {
            v.held = false;
            if (gate) v.released = true; // Gate: the string is damped
        }
}

void StringSynth::ReleaseAll()
{
    for (Voice& v : voices_)
        if (v.on) { v.held = false; v.released = true; }
}

// one sample of string c: read the round trip, filter, write back (with the pluck while it lasts)
float StringSynth::runString(Voice& v, int c, float neff, float a, float g, float apc, float excIn)
{
    Str& s = v.s[c];
    // cubic Lagrange read neff samples back
    const float pos = float(s.w) - neff;
    const float fl = std::floor(pos);
    const float d = pos - fl;
    int i0 = int(fl) - 1;
    auto at = [&](int k) { return s.buf[((i0 + k) % kMaxDelay + kMaxDelay) % kMaxDelay]; };
    const float y0 = at(0), y1 = at(1), y2 = at(2), y3 = at(3);
    // Lagrange weights for positions -1, 0, 1, 2 around d
    const float r = (-d * (d - 1) * (d - 2) / 6) * y0 + ((d + 1) * (d - 1) * (d - 2) / 2) * y1
                    + (-(d + 1) * d * (d - 2) / 2) * y2 + ((d + 1) * d * (d - 1) / 6) * y3;
    // loss (Color), dispersion (Stiffness), loop gain (Decay)
    s.lp = (1 - a) * r + a * s.lp;
    float x = s.lp;
    if (apc != 0)
        for (auto& ap : s.ap) {
            const float y = apc * x + ap[0] - apc * ap[1];
            ap[0] = x;
            ap[1] = y;
            x = y;
        }
    x *= g;
    const float dc = x - s.dcX + .9995f * s.dcY; // DC blocker (~4 Hz)
    s.dcX = x;
    s.dcY = dc;
    s.buf[s.w] = dc + excIn;
    s.w = (s.w + 1) % kMaxDelay;
    return r;
}

void StringSynth::Render(float* out, int frames, int rate)
{
    if (!params_ || mem_.empty()) return;
    const StringParams& p = *params_;
    rate_ = rate;
    const float decay = p.Get(StringParams::kDecay), color = p.Get(StringParams::kColor) / 100.f;
    const float position = p.Get(StringParams::kPosition) / 100.f, stiff = p.Get(StringParams::kStiffness) / 100.f;
    const float tension = p.Get(StringParams::kTension) / 100.f, velAmt = p.Get(StringParams::kVelocity) / 100.f;
    const bool norm = p.Get(StringParams::kNorm) >= .5f;
    const float relSec = p.Get(StringParams::kRelease) / 1000.f;
    const bool wide = p.Get(StringParams::kWiden) > 0;
    const float volume = std::pow(10.f, p.Get(StringParams::kVolume) / 20.f);
    const float apc = -.45f * stiff; // dispersion: a negative coefficient delays the low partials more

    float bufL[kChunk], bufR[kChunk];
    for (int done = 0; done < frames; done += kChunk) {
        const int n = std::min(kChunk, frames - done);
        std::fill(bufL, bufL + n, 0.f);
        std::fill(bufR, bufR + n, 0.f);
        for (Voice& v : voices_) {
            if (!v.on) continue;
            const float bright = std::clamp(color + (v.vel - .7f) * .35f * velAmt, 0.f, 1.f);
            // the loss low-pass per round trip, lighter on high notes (they pass it far more often)
            const float keyHz = 440.f * std::pow(2.f, (float(v.key) - 69) / 12);
            const float a = (.04f + .62f * (1 - std::clamp(color, 0.f, 1.f))) * std::clamp(std::sqrt(261.63f / keyHz), .2f, 1.f);
            const float amp = (1 - velAmt + velAmt * v.vel) * volume;
            float neff[2], g[2];
            for (int c = 0; c < (wide ? 2 : 1); ++c) {
                // the pitch now: key, bend, detune, the tension glide of a hard pluck
                const float sharp = tension * v.vel * .025f * std::exp(-v.t / .12f); // up to ~+40 cents
                const float f0 = 440.f * std::pow(2.f, (float(v.key) - 69 + bend_ + v.detune[c] / 100) / 12) * (1 + sharp);
                const float w = 2 * kPi * f0 / float(rate);
                float period = float(rate) / f0 - lossDelay(a, w) - (apc != 0 ? 4 * allpassDelay(apc, w) : 0);
                neff[c] = std::clamp(period, 2.f, float(kMaxDelay - 4));
                // the loop gain for this note's ring time (Norm: Decay for every note)
                const float t60 = norm ? decay : decay * std::clamp(std::pow(261.63f / f0, .7f), .15f, 4.f);
                // the loop gain so the fundamental rings for t60 (higher partials: less, the loss filter);
                // the whole loop at f0 never reaches 1, and the DC blocker keeps DC from growing
                const float lossAtF0 = std::abs((1 - a) / (1.f - a * std::polar(1.f, -w)));
                g[c] = std::min(.99995f, std::pow(10.f, -3.f / (t60 * f0))) / std::max(lossAtF0, .05f);
                if (c == 0) v.relPass = std::pow(10.f, -3.f / (std::max(relSec, .005f) * f0)); // Gate: -60 dB in Release
                if (v.exc < 0) { // a pluck waits: one period of excitation
                    v.excLen = std::min(int(neff[c]) + 1, kMaxDelay - 1);
                }
            }
            if (v.exc < 0) v.exc = 0;
            if (!wide) { neff[1] = neff[0]; g[1] = g[0]; }
            const int pickGap = std::max(1, int(position * float(v.excLen)));
            const float ea = .85f * (1 - bright); // the pluck's low-pass (dark: soft finger; bright: a pick)
            for (int i = 0; i < n; ++i) {
                float o[2] = {0, 0};
                for (int c = 0; c < (wide ? 2 : 1); ++c) {
                    float ex = 0;
                    if (v.exc < v.excLen) { // the noise burst, low-passed, through the pick-position comb
                        Str& s = v.s[c];
                        s.seed = s.seed * 1664525u + 1013904223u;
                        const float nz = float(int32_t(s.seed)) / 2147483648.f;
                        v.excLp[c] = (1 - ea) * nz + ea * v.excLp[c];
                        std::vector<float>& h = v.excHist[c];
                        h[size_t(v.exc)] = v.excLp[c];
                        ex = (v.excLp[c] - (v.exc >= pickGap ? h[size_t(v.exc - pickGap)] : 0.f)) * .5f;
                    }
                    float gg = g[c];
                    if (v.released) gg *= v.relPass;
                    o[c] = runString(v, c, neff[c], a, gg, apc, ex);
                }
                if (v.exc < v.excLen) ++v.exc;
                if (!wide) o[1] = o[0];
                bufL[i] += o[0] * amp;
                bufR[i] += o[1] * amp;
                v.peak = std::max(v.peak, std::fabs(o[0]) + std::fabs(o[1]));
            }
            v.t += float(n) / float(rate);
            // done when it has been quiet for a while (or a released note is gone)
            if (v.exc >= v.excLen && v.peak < 1e-5f) v.quiet += float(n) / float(rate);
            else v.quiet = 0;
            v.peak = 0;
            if (v.quiet > .05f) v.on = false;
        }
        // the body: resonances added to the strings' sound
        const int body = std::clamp(int(p.Get(StringParams::kBody)), 0, 4);
        const float bodyAmt = p.Get(StringParams::kBodyAmount) / 100.f;
        if (body > 0 && bodyAmt > 0) {
            if (body != bodyType_) { // band-pass biquads (RBJ, peak gain 1)
                bodyType_ = body;
                for (int m = 0; m < 4; ++m) {
                    const Mode& md = kBodies[body - 1][m];
                    const float w0 = 2 * kPi * md.hz / float(rate), al = std::sin(w0) / (2 * md.q), a0 = 1 + al;
                    bodyB_[m][0] = al / a0;
                    bodyB_[m][1] = 0;
                    bodyB_[m][2] = -al / a0;
                    bodyA_[m][0] = -2 * std::cos(w0) / a0;
                    bodyA_[m][1] = (1 - al) / a0;
                    bodyGain_[m] = md.gain;
                }
            }
            for (int i = 0; i < n; ++i) {
                float in[2] = {bufL[i], bufR[i]}, add[2] = {0, 0};
                for (int c = 0; c < 2; ++c)
                    for (int m = 0; m < 4; ++m) { // direct form II transposed
                        auto& z = bodyZ_[c][m];
                        const float y = bodyB_[m][0] * in[c] + z[0];
                        z[0] = bodyB_[m][1] * in[c] - bodyA_[m][0] * y + z[1];
                        z[1] = bodyB_[m][2] * in[c] - bodyA_[m][1] * y;
                        add[c] += y * bodyGain_[m];
                    }
                bufL[i] = in[0] * (1 - .4f * bodyAmt) + add[0] * bodyAmt * 1.6f;
                bufR[i] = in[1] * (1 - .4f * bodyAmt) + add[1] * bodyAmt * 1.6f;
            }
        }
        for (int i = 0; i < n; ++i) {
            out[2 * (done + i)] += bufL[i];
            out[2 * (done + i) + 1] += bufR[i];
        }
    }
}

} // namespace daw
