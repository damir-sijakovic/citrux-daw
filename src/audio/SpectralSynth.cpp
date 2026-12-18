#include "audio/SpectralSynth.h"
#include <algorithm>
#include <cmath>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kSub = 32;           // samples between picture reads (the levels glide across them)
constexpr float kRowGain = .35f;   // one white row: about -9 dB
constexpr float kRangeDb = 48.f;   // the faintest dot to white

const double kBeats[] = {.25, .5, 1, 2, 4, 8, 16, 32, 64};

// brightness 0..255 -> level (0 stays silent)
const float* levelTable()
{
    static float t[256];
    static bool made = false;
    if (!made) {
        t[0] = 0;
        for (int i = 1; i < 256; ++i) t[i] = kRowGain * std::pow(10.f, -kRangeDb * (1.f - float(i) / 255.f) / 20.f);
        made = true;
    }
    return t;
}

uint8_t toByte(float v) { return uint8_t(std::clamp(std::lround(v), 0L, 255L)); }

// brightness for a level in dB below white (0 = white, -48 = the faintest)
float fromDb(float db) { return db <= -kRangeDb ? 0.f : 255.f * (1.f + db / kRangeDb); }

const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

} // namespace

const std::vector<ParamInfo>& SpectralParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v;
        v.push_back({"Sync", K::Choice, 0, 1, 0, "", {"Time", "Tempo"}});
        v.push_back({"Length", K::Log, .05f, 30, 2, "s"});
        v.back().disabledBy = kSync;
        v.push_back({"Beats", K::Choice, 0, 8, 4, "", {"1/4 beat", "1/2 beat", "1 beat", "2 beats", "1 bar", "2 bars", "4 bars", "8 bars", "16 bars"}});
        v.push_back({"Loop", K::Choice, 0, 2, 1, "", {"Off", "Whole", "Section"}});
        v.push_back({"Loop start", K::Linear, 0, 100, 25, "%"});
        v.push_back({"Loop end", K::Linear, 0, 100, 75, "%"});
        v.push_back({"Range", K::Linear, 2, 8, 5, "oct"});
        v.push_back({"Tone / Noise", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Harmonic snap", K::Toggle, 0, 1, 1});
        v.push_back({"Attack", K::Log, 1, 5000, 5, "ms"});
        v.push_back({"Decay", K::Log, 5, 10000, 600, "ms"});
        v.push_back({"Sustain", K::Linear, 0, 100, 100, "%"});
        v.push_back({"Release", K::Log, 5, 10000, 300, "ms"});
        v.push_back({"Velocity", K::Linear, 0, 100, 60, "%"});
        v.push_back({"Volume", K::Linear, -24, 6, -6, "dB"});
        return v;
    }();
    return ps;
}

void SpectralParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    if (p.kind == ParamInfo::Kind::Choice) v = std::round(v);
    p_[i].store(std::clamp(v, p.min, p.max), std::memory_order_relaxed);
}

void SpectralParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
    SetShape("organ");
}

void SpectralParams::ClearPicture()
{
    for (auto& p : img_) p.store(0, std::memory_order_relaxed);
    Bump();
}

std::vector<uint8_t> SpectralParams::Picture() const
{
    std::vector<uint8_t> v(size_t(kW) * kH);
    for (size_t i = 0; i < v.size(); ++i) v[i] = img_[i].load(std::memory_order_relaxed);
    return v;
}

void SpectralParams::SetPicture(const std::vector<uint8_t>& px)
{
    for (size_t i = 0; i < size_t(kW) * kH; ++i) img_[i].store(i < px.size() ? px[i] : 0, std::memory_order_relaxed);
    Bump();
}

bool SpectralParams::SetShape(const std::string& name)
{
    std::vector<uint8_t> px(size_t(kW) * kH, 0);
    const float range = Get(kRange);
    auto rowOf = [&](float semis) { return int(std::lround(semis / (range * 12.f) * float(kH - 1))); };
    auto put = [&](int x, int y, float b) {
        if (x < 0 || x >= kW || y < 0 || y >= kH) return;
        uint8_t& d = px[size_t(y) * kW + size_t(x)];
        d = std::max(d, toByte(b));
    };
    auto harmonicRow = [&](float ratio) { return rowOf(12.f * std::log2(ratio)); };
    int loop = kLoopWhole;
    float noise = 0;
    if (name == "organ") { // drawbar-like: octaves and fifths, steady
        const float ratios[] = {1, 2, 3, 4, 6, 8};
        const float db[] = {0, -4, -8, -10, -14, -18};
        for (int k = 0; k < 6; ++k)
            for (int x = 0; x < kW; ++x) put(x, harmonicRow(ratios[k]), fromDb(db[k]));
    } else if (name == "bell") { // inharmonic partials, the high ones dying first
        const float ratios[] = {1, 2, 2.4f, 3, 4.2f, 5.4f, 6.8f, 8.9f};
        const float db[] = {0, -6, -8, -10, -14, -16, -20, -24};
        for (int k = 0; k < 8; ++k)
            for (int x = 0; x < kW; ++x) put(x, harmonicRow(ratios[k]), fromDb(db[k] - float(x) / kW * (30.f + 18.f * ratios[k])));
        loop = kLoopOff;
    } else if (name == "sweep") { // a bright band moving up through the harmonics (a filter opening)
        for (int n = 1; n <= 64; ++n) {
            const int y = harmonicRow(float(n));
            if (y >= kH) break;
            for (int x = 0; x < kW; ++x) {
                const float centre = float(x) / kW * float(kH) * .9f, d = (float(y) - centre) / 40.f;
                put(x, y, fromDb(-3.f * float(n - 1) / 8.f - 30.f * d * d));
            }
        }
        loop = kLoopOff;
    } else if (name == "pad") { // a choir-like pad: two vowel bumps, each harmonic breathing slowly
        for (int n = 1; n <= 24; ++n) {
            const int y = harmonicRow(float(n));
            if (y >= kH) break;
            const float s = 12.f * std::log2(float(n));
            const float f1 = (s - 24.f) / 5.f, f2 = (s - 33.f) / 4.f;
            const float base = -24.f + 20.f * std::exp(-f1 * f1) + 14.f * std::exp(-f2 * f2) + (n == 1 ? 10.f : 0.f);
            for (int x = 0; x < kW; ++x)
                put(x, y, fromDb(base - 6.f + 6.f * std::sin(2 * kPi * (float(x) / kW * 2 + float(n) * .37f))));
        }
        noise = 15;
    } else if (name == "riser") { // a noise band climbing to the top
        for (int x = 0; x < kW; ++x) {
            const int c = int(float(x) / kW * float(kH - 20)) + 10;
            for (int d = -8; d <= 8; ++d) put(x, c + d, fromDb(-float(d * d) / 2.f - 12.f * (1.f - float(x) / kW)));
        }
        loop = kLoopOff;
        noise = 85;
    } else if (name != "clear") return false;
    SetPicture(px);
    if (name != "clear") {
        Set(kLoop, float(loop));
        Set(kNoise, noise);
    }
    return true;
}

std::string SpectralParams::Encode() const
{
    // run-length pairs (count 1..255, value), then base64 (URL-safe, no padding)
    std::vector<uint8_t> rle;
    const std::vector<uint8_t> px = Picture();
    for (size_t i = 0; i < px.size();) {
        size_t n = 1;
        while (i + n < px.size() && n < 255 && px[i + n] == px[i]) ++n;
        rle.push_back(uint8_t(n));
        rle.push_back(px[i]);
        i += n;
    }
    std::string s;
    for (size_t i = 0; i < rle.size(); i += 3) {
        const uint32_t b = uint32_t(rle[i]) << 16 | uint32_t(i + 1 < rle.size() ? rle[i + 1] : 0) << 8 | uint32_t(i + 2 < rle.size() ? rle[i + 2] : 0);
        const size_t n = std::min<size_t>(4, (rle.size() - i) * 4 / 3 + 1);
        for (size_t k = 0; k < n; ++k) s += kB64[(b >> (18 - 6 * k)) & 63];
    }
    return s;
}

bool SpectralParams::Decode(const std::string& s)
{
    std::vector<uint8_t> rle;
    uint32_t acc = 0;
    int bits = 0;
    for (char c : s) {
        const char* p = std::find(kB64, kB64 + 64, c);
        if (p == kB64 + 64) continue; // (spaces, line ends)
        acc = acc << 6 | uint32_t(p - kB64);
        bits += 6;
        if (bits >= 8) { bits -= 8; rle.push_back(uint8_t(acc >> bits)); acc &= (1u << bits) - 1; }
    }
    std::vector<uint8_t> px;
    px.reserve(size_t(kW) * kH);
    for (size_t i = 0; i + 1 < rle.size() && px.size() < size_t(kW) * kH; i += 2)
        px.insert(px.end(), std::min<size_t>(rle[i], size_t(kW) * kH - px.size()), rle[i + 1]);
    if (px.size() != size_t(kW) * kH) return false;
    SetPicture(px);
    return true;
}

void SpectralSynth::start(Voice& v)
{
    for (int r = 0; r < kH; ++r) { // random phases: the rows don't all peak together
        seed_ = seed_ * 1664525u + 1013904223u;
        const float ph = float(seed_ >> 8) / 16777216.f * 2 * kPi;
        v.re[r] = std::cos(ph);
        v.im[r] = std::sin(ph);
        v.amp[r] = 0;
        v.noise[r] = 0;
    }
    v.env = 0;
}

void SpectralSynth::NoteOn(int key, float velocity)
{
    if (!params_) return;
    Voice* v = nullptr;
    for (Voice& x : voices_)
        if (x.stage && x.key == key) { v = &x; break; } // the same key again: that voice, from the start
    if (!v)
        for (Voice& x : voices_)
            if (!x.stage) { v = &x; break; }
    if (!v) { // steal: the oldest releasing, else the oldest
        for (Voice& x : voices_)
            if (x.stage == 3 && (!v || x.age < v->age)) v = &x;
        if (!v) v = &*std::min_element(std::begin(voices_), std::end(voices_), [](const Voice& a, const Voice& b) { return a.age < b.age; });
    }
    if (!v->stage) start(*v); // (a retriggered one keeps its phases and glides to the first column: no click)
    v->key = key;
    v->vel = std::clamp(velocity, 0.f, 1.f);
    v->held = true;
    v->stage = 1;
    v->pos = 0;
    v->age = ++counter_;
}

void SpectralSynth::NoteOff(int key)
{
    for (Voice& v : voices_)
        if (v.stage && v.held && v.key == key) { v.held = false; v.stage = 3; }
}

void SpectralSynth::ReleaseAll()
{
    for (Voice& v : voices_)
        if (v.stage) { v.held = false; v.stage = 3; }
}

void SpectralSynth::Kill()
{
    for (int i = 0; i < kVoices; ++i) {
        voices_[i].stage = 0;
        shown_[i].store(-1, std::memory_order_relaxed);
    }
}

int SpectralSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.stage != 0;
    return n;
}

void SpectralSynth::Render(float* out, int frames, int rate, double bpm)
{
    if (!params_) return;
    const SpectralParams& p = *params_;
    constexpr int W = SpectralParams::kW;
    const float sr = float(rate);
    const float* lev = levelTable();
    const double len = p.Get(SpectralParams::kSync) >= .5f
                           ? kBeats[std::clamp(int(p.Get(SpectralParams::kBeats)), 0, 8)] * 60.0 / std::max(1.0, bpm)
                           : double(p.Get(SpectralParams::kLength));
    const double step = 1.0 / std::max(1.0, len * sr); // through the picture per sample
    const int loop = int(p.Get(SpectralParams::kLoop));
    double la = p.Get(SpectralParams::kLoopStart) / 100.0, lb = p.Get(SpectralParams::kLoopEnd) / 100.0;
    if (la > lb) std::swap(la, lb);
    lb = std::max(lb, la + 1.0 / W);
    const float mix = p.Get(SpectralParams::kNoise) / 100.f;
    const float att = 1.f / std::max(1.f, p.Get(SpectralParams::kAttack) / 1000.f * sr);
    const float dec = 1.f - std::exp(-1.f / std::max(1.f, p.Get(SpectralParams::kDecay) / 1000.f * sr / 4.f));
    const float sus = p.Get(SpectralParams::kSustain) / 100.f;
    const float rel = 1.f - std::exp(-1.f / std::max(1.f, p.Get(SpectralParams::kRelease) / 1000.f * sr / 4.f));
    const float velS = p.Get(SpectralParams::kVelocity) / 100.f;
    const float vol = std::pow(10.f, p.Get(SpectralParams::kVolume) / 20.f);
    float semis[kH];
    const bool snap = p.Get(SpectralParams::kSnap) >= .5f;
    const float half = p.RowSemis(1) * .5f;
    for (int r = 0; r < kH; ++r) {
        semis[r] = p.RowSemis(r);
        if (!snap) continue;
        const float n = std::round(std::exp2(semis[r] / 12.f)), sn = 12.f * std::log2(n);
        if (n >= 1 && std::fabs(sn - semis[r]) <= half) semis[r] = sn;
    }

    for (int vi = 0; vi < kVoices; ++vi) {
        Voice& v = voices_[vi];
        if (!v.stage) { shown_[vi].store(-1, std::memory_order_relaxed); continue; }
        // the rows' rotations (the pitch: the key, the bend); above ~Nyquist: silent
        float cs[kH], sn[kH], nk[kH], nScale[kH];
        int top = 0;
        const float hz0 = 440.f * std::exp2((float(v.key) - 69 + bend_) / 12.f);
        for (int r = 0; r < kH; ++r) {
            const float f = hz0 * std::exp2(semis[r] / 12.f);
            if (f > .45f * sr) break;
            const float w = 2 * kPi * f / sr;
            cs[r] = std::cos(w);
            sn[r] = std::sin(w);
            nk[r] = std::clamp(f / 3000.f, .02f, 1.f);              // noise band: narrow low down, wider up high
            nScale[r] = std::sqrt(3.f * (2.f - nk[r]) / nk[r]);     // (about the same power at any width)
            top = r + 1;
        }
        for (int r = top; r < kH; ++r) v.amp[r] = 0;
        const float g0 = (1 - velS + velS * v.vel) * vol;
        for (int s0 = 0; s0 < frames && v.stage; s0 += kSub) {
            const int n = std::min(kSub, frames - s0);
            // where the picture is at the end of this run
            v.pos += step * n;
            bool ending = false;
            if (loop == SpectralParams::kLoopWhole) v.pos -= std::floor(v.pos);
            else if (loop == SpectralParams::kLoopSection && v.held && v.pos >= lb) v.pos = la + std::fmod(v.pos - la, lb - la);
            if (v.pos >= 1) ending = true; // the picture is over: fade out, then the voice is free
            const double f = std::min(v.pos, 1.0) * W;
            const int i0 = std::min(int(f), W - 1);
            const int i1 = i0 + 1 < W ? i0 + 1 : loop == SpectralParams::kLoopWhole ? 0 : W - 1;
            const float fr = float(f - i0);
            float tgt[kH];
            int act[kH], na = 0;
            for (int r = 0; r < top; ++r) {
                float t = ending ? 0.f : lev[p.Px(i0, r)] + (lev[p.Px(i1, r)] - lev[p.Px(i0, r)]) * fr;
                if (mix > 0 && t > 0) { // a slow random level: the sine becomes a band of noise
                    seed_ = seed_ * 1664525u + 1013904223u;
                    const float white = float(int32_t(seed_)) / 2147483648.f;
                    v.noise[r] += nk[r] * (white - v.noise[r]);
                    t *= (1 - mix) + mix * v.noise[r] * nScale[r];
                }
                tgt[r] = t;
                if (t != 0 || v.amp[r] != 0) act[na++] = r;
            }
            float buf[kSub] = {};
            for (int k = 0; k < na; ++k) {
                const int r = act[k];
                const float c = cs[r], s = sn[r];
                float re = v.re[r], im = v.im[r], a = v.amp[r];
                const float da = (tgt[r] - a) / float(n);
                for (int i = 0; i < n; ++i) {
                    const float nr = re * c - im * s;
                    im = re * s + im * c;
                    re = nr;
                    a += da;
                    buf[i] += re * a;
                }
                const float g = 1.5f - .5f * (re * re + im * im); // keep the phasor on the unit circle
                v.re[r] = re * g;
                v.im[r] = im * g;
                v.amp[r] = tgt[r];
            }
            float* o = out + 2 * s0;
            for (int i = 0; i < n; ++i) {
                switch (v.stage) {
                case 1: v.env += att; if (v.env >= 1) { v.env = 1; v.stage = 2; } break;
                case 2: v.env += (sus - v.env) * dec; break;
                case 3: v.env -= v.env * rel; if (v.env < 1e-4f) v.stage = 0; break;
                }
                const float x = buf[i] * v.env * g0;
                o[2 * i] += x;
                o[2 * i + 1] += x;
                if (!v.stage) break;
            }
            if (ending) v.stage = 0;
        }
        shown_[vi].store(v.stage ? float(std::min(v.pos, 1.0)) : -1.f, std::memory_order_relaxed);
    }
}

} // namespace daw
