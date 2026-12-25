#include "audio/SqueeSynth.h"
#include "audio/Sampler.h"
#include <cstdlib>
#include <filesystem>
#include <regex>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
using P = SqueeParams;

/* ------------------------------------------------------------ waves */

// A wave: a single cycle (band-limited copies per octave, 8-bit steps like the era's ROMs), or a
// sample made here (noise loops; one-shot attacks and drums), recorded as if played at C4.
struct Wave {
    enum Kind { Cycle, Loop, OneShot } kind = Cycle;
    static constexpr int kN = 1024, kMips = 8;
    std::vector<float> mip[kMips]; // kMips copies, harmonics 256, 128 ... 2
    std::vector<float> data;       // a sample (44.1 kHz, C4)
    double rootHz = 261.6256, rate = 44100; // a sample's pitch and rate (a sampled set: its zone's)
};
constexpr double kSampleRate = 44100, kBaseHz = 261.6256;

uint32_t lcg(uint32_t& s) { s = s * 1664525u + 1013904223u; return s; }
float frand(uint32_t& s) { return float(lcg(s) >> 8) / float(1 << 24) * 2.f - 1.f; } // -1..1

void q8(std::vector<float>& v) { for (float& x : v) x = std::round(x * 127.f) / 127.f; } // 8-bit steps

// sin / cos of 2 pi j / kN (a cycle's points)
struct Trig { std::vector<float> s, c; };
const Trig& trig()
{
    static const Trig t = [] {
        Trig r;
        for (int j = 0; j < Wave::kN; ++j) {
            r.s.push_back(float(std::sin(2 * M_PI * j / Wave::kN)));
            r.c.push_back(float(std::cos(2 * M_PI * j / Wave::kN)));
        }
        return r;
    }();
    return t;
}

Wave fromHarmonics(const std::vector<float>& amp, const std::vector<float>& phase = {})
{
    Wave w;
    w.kind = Wave::Cycle;
    float peak = 0;
    for (int k = 0; k < Wave::kMips; ++k) {
        const int hmax = std::min(int(amp.size()) - 1, 256 >> k);
        std::vector<float>& t = w.mip[k];
        t.assign(Wave::kN, 0.f);
        for (int n = 1; n <= hmax; ++n) {
            if (amp[size_t(n)] == 0) continue;
            const float a = amp[size_t(n)], p = size_t(n) < phase.size() ? phase[size_t(n)] : 0.f;
            const float as = a * std::cos(p), ac = a * std::sin(p); // sin(x + p) = sin x cos p + cos x sin p
            const auto& tb = trig();
            for (int i = 0; i < Wave::kN; ++i) {
                const int j = (n * i) & (Wave::kN - 1);
                t[size_t(i)] += as * tb.s[size_t(j)] + ac * tb.c[size_t(j)];
            }
        }
        if (k == 0) for (float x : t) peak = std::max(peak, std::fabs(x));
    }
    for (auto& t : w.mip) {
        for (float& x : t) x /= std::max(peak, 1e-6f);
        q8(t);
    }
    return w;
}

// harmonics of a cycle drawn in time (kN points)
Wave fromCycle(const std::vector<float>& cyc)
{
    std::vector<float> amp(257, 0.f), ph(257, 0.f);
    for (int n = 1; n <= 256; ++n) {
        double re = 0, im = 0;
        const auto& tb = trig();
        for (int i = 0; i < Wave::kN; ++i) {
            const int j = (n * i) & (Wave::kN - 1);
            re += double(cyc[size_t(i)]) * tb.c[size_t(j)];
            im += double(cyc[size_t(i)]) * tb.s[size_t(j)];
        }
        amp[size_t(n)] = float(std::sqrt(re * re + im * im));
        ph[size_t(n)] = float(std::atan2(re, im));
    }
    return fromHarmonics(amp, ph);
}

using Amp = std::vector<float>;
Amp harm(std::initializer_list<std::pair<int, float>> list)
{
    Amp a(257, 0.f);
    for (auto [n, v] : list) if (n >= 1 && n <= 256) a[size_t(n)] = v;
    return a;
}
Amp series(float (*f)(int))
{
    Amp a(257, 0.f);
    for (int n = 1; n <= 256; ++n) a[size_t(n)] = f(n);
    return a;
}
// a formant: harmonics around `center` (in harmonic numbers) with this width, over a soft 1/n tilt
Amp formant(std::initializer_list<std::pair<float, float>> peaks, float width, float tilt = .6f)
{
    Amp a(257, 0.f);
    for (int n = 1; n <= 256; ++n) {
        float v = .15f / std::pow(float(n), tilt);
        for (auto [c, g] : peaks) v += g * std::exp(-.5f * std::pow((float(n) - c) / width, 2.f));
        a[size_t(n)] = v;
    }
    return a;
}

Wave sample(Wave::Kind kind, std::vector<float> d)
{
    float peak = 1e-6f;
    for (float x : d) peak = std::max(peak, std::fabs(x));
    for (float& x : d) x /= peak;
    q8(d);
    Wave w;
    w.kind = kind;
    w.data = std::move(d);
    return w;
}

std::vector<float> noise(int n, float lp, float hp, uint32_t seed)
{
    std::vector<float> d(static_cast<size_t>(n));
    float a = 0, b = 0;
    for (int i = 0; i < n; ++i) {
        a += lp * (frand(seed) - a); // low pass
        b += hp * (a - b);           // (high pass: a - its low pass)
        d[size_t(i)] = hp > 0 ? a - b : a;
    }
    return d;
}

// a one-shot: partials (ratio to C4, level, decay seconds) plus a noise burst (seconds, its color)
std::vector<float> hit(float seconds, std::initializer_list<std::array<float, 3>> partials, float noiseSec, float noiseLevel,
                       float noiseLp, float sweep = 0, uint32_t seed = 7)
{
    const int n = int(seconds * kSampleRate);
    std::vector<float> d(static_cast<size_t>(n), 0.f);
    for (const auto& pr : partials) {
        double ph = 0;
        for (int i = 0; i < n; ++i) {
            const float t = float(i / kSampleRate);
            const float hz = float(kBaseHz) * pr[0] * (1 + sweep * std::exp(-t * 30));
            ph += hz / kSampleRate;
            d[size_t(i)] += pr[1] * std::exp(-t / pr[2]) * std::sin(2 * kPi * float(ph - std::floor(ph)));
        }
    }
    float lp = 0;
    for (int i = 0; i < int(noiseSec * kSampleRate * 4) && i < n; ++i) {
        const float t = float(i / kSampleRate);
        lp += noiseLp * (frand(seed) - lp);
        d[size_t(i)] += noiseLevel * lp * std::exp(-t / std::max(noiseSec, 1e-4f));
    }
    return d;
}

std::vector<float> pluck(float seconds, float damp, float bright, uint32_t seed)
{
    const int n = int(seconds * kSampleRate), period = int(kSampleRate / kBaseHz);
    std::vector<float> line(static_cast<size_t>(period)), d(static_cast<size_t>(n));
    float lp = 0;
    for (float& x : line) { lp += bright * (frand(seed) - lp); x = lp; }
    for (int i = 0; i < n; ++i) {
        const size_t k = size_t(i % period), k1 = size_t((i + 1) % period);
        const float y = line[k];
        line[k] = damp * .5f * (line[k] + line[k1]);
        d[size_t(i)] = y;
    }
    return d;
}

std::vector<float> mix(std::initializer_list<std::vector<float>> parts)
{
    size_t n = 0;
    for (const auto& p : parts) n = std::max(n, p.size());
    std::vector<float> d(n, 0.f);
    for (const auto& p : parts) for (size_t i = 0; i < p.size(); ++i) d[i] += p[i];
    return d;
}

std::vector<Wave> buildWaves()
{
    std::vector<Wave> w(P::kWaves);
    auto saw = [](int n) { return 1.f / float(n); };
    auto sq = [](int n) { return n % 2 ? 1.f / float(n) : 0.f; };
    auto pulse = [](float duty) { Amp a(257, 0.f); for (int n = 1; n <= 256; ++n) a[size_t(n)] = std::fabs(std::sin(kPi * float(n) * duty)) / float(n); return a; };
    w[0] = fromHarmonics(series(+[](int n) { return 1.f / float(n); }));                                        // saw
    w[1] = fromHarmonics(harm({{1, 1}, {4, .6f}, {7, .45f}, {11, .32f}, {15, .2f}, {19, .12f}}));               // bell
    w[2] = fromHarmonics(harm({{1, 1}}));                                                                         // sine
    w[3] = fromHarmonics(series(+[](int n) { return n % 2 ? 1.f / float(n) : 0.f; }));                            // square
    w[4] = fromHarmonics(pulse(.25f));                                                                            // pulse
    w[5] = sample(Wave::Loop, noise(32768, 1.f, 0, 11));                                                          // noise 1: white
    w[6] = sample(Wave::Loop, noise(32768, .25f, 0, 12));                                                         // noise 2: darker
    w[7] = sample(Wave::Loop, noise(32768, .06f, 0, 13));                                                         // noise 3: rumble
    w[8] = fromHarmonics(harm({{1, 1}, {2, .8f}, {3, .5f}, {4, .35f}, {5, .2f}, {6, .12f}, {7, .08f}, {8, .05f}})); // bass
    w[9] = fromHarmonics(series(+[](int n) { return (n % 7 == 0 ? .3f : 1.f) / std::pow(float(n), 1.25f); }));     // piano
    w[10] = fromHarmonics(harm({{1, 1}, {2, .15f}, {3, .05f}, {4, .3f}, {7, .08f}, {9, .1f}}));                   // electric piano
    w[11] = fromHarmonics(formant({{5.5f, 1}, {9, .55f}, {20, .2f}}, 1.6f));                                      // voice 1 (ah)
    w[12] = fromHarmonics(formant({{2.5f, 1}, {6, .35f}}, 1.2f, .9f));                                            // voice 2 (oo)
    w[13] = sample(Wave::OneShot, hit(.45f, {{.25f, 1, .18f}}, .004f, .5f, .5f, 3));                               // kick
    w[14] = fromHarmonics(series(+[](int n) { return n % 2 ? 1.f / float(n) : .12f / float(n); }));                // reed
    w[15] = fromHarmonics(harm({{1, 1}, {2, .8f}, {3, .6f}, {4, .6f}, {6, .3f}, {8, .3f}}));                     // organ
    w[16] = fromHarmonics(series(+[](int n) { return 1.f / float(n) + (n == 5 ? .5f : 0.f); }));                  // synth 1
    w[17] = fromHarmonics(series(+[](int n) { return n % 2 ? (n >= 7 && n <= 9 ? 2.5f : 1.f) / float(n) : 0.f; })); // synth 2
    w[18] = fromHarmonics(harm({{1, 1}, {3, .6f}, {4, .5f}, {7, .3f}, {8, .25f}, {11, .15f}}));                  // synth 3 (hollow)
    for (int k = 0; k < 5; ++k) {                                                                                // formants 1-5
        static const float centers[5] = {3, 5, 8, 12, 18};
        w[size_t(19 + k)] = fromHarmonics(formant({{centers[k], 1}}, 1.4f + float(k) * .4f, .8f));
    }
    w[24] = fromHarmonics(pulse(.125f));                                                                          // pulse 2
    w[25] = fromHarmonics(series(+[](int n) { return n % 2 ? 1.f / std::pow(float(n), 1.35f) : 0.f; }));         // square 2 (soft)
    w[26] = fromHarmonics(harm({{1, 1}, {2, .9f}, {4, .8f}, {8, .7f}}));                                        // four octaves
    w[27] = fromHarmonics(harm({{1, 1}, {2, .5f}, {3, .5f}, {5, .45f}, {7, .4f}, {11, .3f}, {13, .25f}, {17, .2f}})); // primes
    w[28] = fromHarmonics(harm({{1, 1}, {2, .9f}, {3, .3f}, {4, .5f}, {6, .2f}, {8, .15f}}));                   // bass 2
    w[29] = fromHarmonics(harm({{1, 1}, {2, .4f}, {3, .1f}, {5, .08f}, {14, .25f}, {15, .12f}}));               // electric piano 2
    w[30] = fromHarmonics(harm({{1, 1}, {2, 1}}));                                                               // octave
    w[31] = fromHarmonics(harm({{1, 1}, {2, .9f}, {3, .8f}}));                                                  // octave + fifth
    w[32] = fromHarmonics(series(+[](int n) { return (n % 3 == 0 ? .35f : 1.f) / float(n); }));                  // saw 2
    w[33] = fromHarmonics(series(+[](int n) { return n % 2 ? ((n / 2) % 2 ? -1.f : 1.f) / float(n * n) : 0.f; })); // triangle
    w[34] = fromHarmonics(series(+[](int n) { return n % 2 ? 1.f / float(n) : (n > 6 ? .4f : .05f) / float(n); })); // reed 2
    w[35] = fromHarmonics(formant({{5, 1}, {11, .4f}}, 2.f, .4f));                                              // reed 3
    for (int k = 0; k < 3; ++k) {                                                                                // grit 1-3: coarse random steps
        uint32_t s = 100u + uint32_t(k);
        std::vector<float> c(Wave::kN);
        const int steps = 8 << k;
        float v = 0;
        for (int i = 0; i < Wave::kN; ++i) {
            if (i % (Wave::kN / steps) == 0) v = frand(s);
            c[size_t(i)] = v + (float(i) / Wave::kN - .5f) * .8f;
        }
        w[size_t(36 + k)] = fromCycle(c);
    }
    for (int k = 0; k < 3; ++k) {                                                                                // glint 1-3: high clusters
        Amp a(257, 0.f);
        a[1] = .5f;
        const int lo = 12 + k * 10, hi = lo + 8 + k * 6;
        for (int n = lo; n <= hi; ++n) a[size_t(n)] = .6f / std::sqrt(float(n - lo + 1));
        w[size_t(39 + k)] = fromHarmonics(a);
    }
    w[42] = fromHarmonics(pulse(.08f));                                                                           // clav
    w[43] = fromHarmonics(series(+[](int n) { return n <= 6 ? 1.f / std::sqrt(float(n)) : 2.4f / float(n); }));   // brass
    w[44] = fromHarmonics(series(+[](int n) { return (n % 2 ? 1.f : .7f) / float(n); }));                         // string
    {
        std::vector<float> c(Wave::kN), d(Wave::kN);
        uint32_t s = 77;
        for (int i = 0; i < Wave::kN; ++i) c[size_t(i)] = std::floor(float(i) / Wave::kN * 8) / 4 - 1;          // digit 1: a staircase
        float v = 0;
        for (int i = 0; i < Wave::kN; ++i) { if (i % 64 == 0) v = std::round(frand(s) * 3) / 3; d[size_t(i)] = v; } // digit 2: random steps
        w[45] = fromCycle(c);
        w[46] = fromCycle(d);
    }
    w[47] = fromHarmonics(harm({{1, 1}, {5, .7f}, {9, .6f}, {13, .45f}, {17, .3f}}));                            // bell 2
    {
        uint32_t s = 4242;
        Amp a(257, 0.f), ph(257, 0.f);
        for (int n = 1; n <= 64; ++n) { a[size_t(n)] = (n % 2 ? 1.f : .4f) * (.5f + .5f * std::fabs(frand(s))) / float(n); ph[size_t(n)] = frand(s) * kPi; }
        w[48] = fromHarmonics(a, ph);                                                                             // alien
    }
    {
        auto bp = noise(32768, .5f, .12f, 21);
        w[49] = sample(Wave::Loop, bp);                                                                           // breath
    }
    w[50] = fromHarmonics(formant({{2, 1}, {16, .5f}, {22, .25f}}, 1.5f, .8f));                                  // voice 3 (ee)
    w[51] = sample(Wave::Loop, noise(32768, 1.f, .5f, 22));                                                       // steam
    w[52] = fromHarmonics(harm({{1, .6f}, {11, 1}, {13, .9f}, {17, .7f}, {19, .6f}, {23, .45f}}));               // metal
    w[53] = fromHarmonics(harm({{1, 1}, {6, .7f}, {10, .5f}, {15, .4f}}));                                      // chime
    w[54] = fromHarmonics(series(+[](int n) { return (1.f + .6f * std::sin(float(n) * .9f)) / float(n); }));     // bowing
    // one-shot attacks and drums (played from C4 at the note's pitch)
    w[55] = sample(Wave::OneShot, mix({hit(.12f, {{1, .8f, .05f}, {2, .5f, .03f}, {3, .3f, .02f}}, .003f, 1, .9f)}));       // pick 1
    w[56] = sample(Wave::OneShot, mix({hit(.08f, {{2, .6f, .02f}, {4, .4f, .015f}}, .002f, 1, 1)}));                      // pick 2
    w[57] = sample(Wave::OneShot, hit(.35f, {{1, 1, .12f}, {3.9f, .5f, .05f}, {9.2f, .25f, .02f}}, .002f, .3f, .5f));      // mallet
    w[58] = sample(Wave::OneShot, hit(.2f, {{.5f, 1, .06f}, {1.5f, .3f, .03f}}, .004f, .9f, .7f));                         // slap
    w[59] = sample(Wave::OneShot, hit(.12f, {{4, 1, .04f}, {8.3f, .3f, .015f}}, 0, 0, 0));                                  // plink
    w[60] = sample(Wave::OneShot, pluck(.6f, .996f, .9f, 31));                                                            // pluck
    w[61] = sample(Wave::OneShot, pluck(.4f, .985f, .35f, 32));                                                           // plunk
    w[62] = sample(Wave::OneShot, hit(.01f, {}, .0015f, 1, 1));                                                           // click
    w[63] = sample(Wave::OneShot, noise(int(.05 * kSampleRate), .45f, .2f, 33));                                          // chiff
    w[64] = sample(Wave::OneShot, hit(.2f, {{.3f, 1, .07f}}, .003f, .4f, .3f, 1));                                         // thump
    w[65] = sample(Wave::OneShot, hit(.4f, {{1, 1, .15f}, {2.3f, .4f, .06f}}, .002f, .2f, .5f));                           // log drum
    w[66] = sample(Wave::OneShot, hit(.5f, {{.2f, 1, .22f}}, .003f, .7f, .6f, 4));                                         // kick 2
    w[67] = sample(Wave::OneShot, hit(.25f, {{.75f, .6f, .05f}, {1.3f, .3f, .04f}}, .09f, 1.2f, .7f));                    // snare
    w[68] = sample(Wave::OneShot, hit(.4f, {{.5f, 1, .14f}}, .004f, .3f, .4f, .6f));                                       // tom
    w[69] = sample(Wave::OneShot, noise(int(.08 * kSampleRate), 1.f, .7f, 34));                                           // hi-hat
    for (float& x : w[69].data) x *= 1.f;
    {
        auto hh = noise(int(.06 * kSampleRate), 1.f, .7f, 35);
        for (size_t i = 0; i < hh.size(); ++i) hh[i] *= std::exp(-float(i) / float(kSampleRate) / .02f) * .5f;
        w[70] = sample(Wave::OneShot, mix({hit(.45f, {{.22f, 1, .16f}}, .003f, .5f, .6f, 3), hh}));                     // drums 1: kick + hat
        w[71] = sample(Wave::OneShot, mix({hit(.3f, {{.75f, .6f, .05f}}, .1f, 1.1f, .8f), hit(.35f, {{.45f, .8f, .12f}}, 0, 0, 0, .5f)})); // drums 2: snare + tom
        std::vector<float> clap(size_t(.25 * kSampleRate), 0.f);
        uint32_t s = 36;
        for (int b = 0; b < 4; ++b)
            for (int i = 0; i < int(.2 * kSampleRate); ++i) {
                const size_t at = size_t(b * int(.011 * kSampleRate) + i);
                if (at < clap.size()) clap[at] += frand(s) * std::exp(-float(i) / float(kSampleRate) / (b == 3 ? .06f : .006f));
            }
        w[72] = sample(Wave::OneShot, clap);                                                                                // drums 3: clap
        w[73] = sample(Wave::OneShot, hit(.12f, {{3.1f, .7f, .03f}, {4.7f, .5f, .02f}, {7.3f, .3f, .01f}}, .002f, .6f, 1));   // drums 4: rim
        w[74] = sample(Wave::OneShot, hit(.3f, {{2.07f, 1, .09f}, {3.07f, .8f, .07f}}, 0, 0, 0));                            // drums 5: cowbell
    }
    (void)saw; (void)sq;
    return w;
}

std::vector<Wave>* gWaves = nullptr;
std::once_flag gOnce;

// A sampled wave set (local files, never shipped): citrux-files/squee/waves/wNN-KK.wav, a 1024-point
// single cycle recorded around key KK, or wNN-KK-loop.wav / wNN-KK-shot.wav, a sample played at key KK.
// Several KK per wave: zones, a key plays the one at or below it.
struct Zone { float key; Wave w; };
std::vector<std::vector<Zone>>* gSampled = nullptr;

std::vector<std::vector<Zone>> loadSampled()
{
    namespace fs = std::filesystem;
    std::vector<std::vector<Zone>> set(size_t(SqueeParams::kWaves));
    const char* home = std::getenv("HOME"); // (as UserFilesDir: ~/Documents/citrux-files)
    const fs::path dir = fs::path(home && *home ? home : ".") / "Documents/citrux-files/squee/waves";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return set;
    const std::regex re(R"(w(\d\d)-(\d+)(-loop|-shot)?\.wav)", std::regex::icase);
    for (const auto& f : fs::directory_iterator(dir, ec)) {
        std::smatch m;
        const std::string name = f.path().filename().string();
        if (!std::regex_match(name, m, re)) continue;
        const int w = std::stoi(m[1].str()), key = std::stoi(m[2].str());
        if (w >= SqueeParams::kWaves || key > 127) continue;
        std::string err;
        auto sd = LoadWav(f.path().string(), err);
        if (!sd || sd->frames < 2) continue;
        std::vector<float> d(sd->frames);
        for (size_t i = 0; i < sd->frames; ++i) d[i] = sd->data[i * size_t(sd->channels)];
        Zone z{float(key), {}};
        if (m[3].length() == 0) {
            if (d.size() != size_t(Wave::kN)) continue;
            float peak = 0;
            for (float x : d) peak = std::max(peak, std::fabs(x));
            z.w = fromCycle(d); // (normalized: its level back)
            for (auto& t : z.w.mip) for (float& x : t) x *= peak;
        } else {
            z.w.kind = m[3].str() == "-loop" ? Wave::Loop : Wave::OneShot;
            z.w.data = std::move(d);
            z.w.rootHz = 440.0 * std::exp2((key - 69) / 12.0);
            z.w.rate = sd->rate;
        }
        set[size_t(w)].push_back(std::move(z));
    }
    for (auto& zs : set) std::sort(zs.begin(), zs.end(), [](const Zone& a, const Zone& b) { return a.key < b.key; });
    return set;
}

const Wave* zoneFor(const std::vector<Zone>& zs, float key) // the zone recorded at or below the key (SQ8L-style ranges)
{
    const Wave* w = &zs[0].w;
    for (const Zone& z : zs) if (z.key <= key + .5f) w = &z.w;
    return w;
}

/* ------------------------------------------------------------ parameters */

const std::vector<const char*> kSourceNames = {"LFO 1", "LFO 2", "LFO 3", "Env 1", "Env 2", "Env 3", "Env 4", "Velocity",
                                               "Velocity 2", "Keyboard", "Keyboard 2", "Mod wheel", "Pedal", "Breath", "Pressure", "Off"};
const std::vector<const char*> kWaveNames = {
    "Saw", "Bell", "Sine", "Square", "Pulse", "Noise 1", "Noise 2", "Noise 3", "Bass", "Piano", "El piano", "Voice 1", "Voice 2",
    "Kick", "Reed", "Organ", "Synth 1", "Synth 2", "Synth 3", "Formant 1", "Formant 2", "Formant 3", "Formant 4", "Formant 5",
    "Pulse 2", "Square 2", "Four octaves", "Primes", "Bass 2", "El piano 2", "Octave", "Octave fifth", "Saw 2", "Triangle",
    "Reed 2", "Reed 3", "Grit 1", "Grit 2", "Grit 3", "Glint 1", "Glint 2", "Glint 3", "Clav", "Brass", "String", "Digit 1",
    "Digit 2", "Bell 2", "Alien", "Breath", "Voice 3", "Steam", "Metal", "Chime", "Bowing", "Pick 1", "Pick 2", "Mallet", "Slap",
    "Plink", "Pluck", "Plunk", "Click", "Chiff", "Thump", "Log drum", "Kick 2", "Snare", "Tom", "Hi-hat", "Drums 1", "Drums 2",
    "Drums 3", "Drums 4", "Drums 5"};

const char* keep(std::string s)
{
    static std::vector<std::unique_ptr<std::string>> names;
    names.push_back(std::make_unique<std::string>(std::move(s)));
    return names.back()->c_str();
}

// measured (renders of the classic machine's behaviour, one setting at a time): a level 0..63 -> amplitude
const float kOscAmp[64] = {0.0f, 0.00102329f, 0.00229087f, 0.00380189f, 0.00524807f, 0.00537032f, 0.00537032f, 0.00537032f, 0.00537032f, 0.00537032f, 0.00537032f, 0.0054325f, 0.00549541f, 0.00568853f, 0.00595662f, 0.00623735f, 0.00668344f, 0.00724436f, 0.00785236f, 0.00881049f, 0.01f, 0.0112202f, 0.012735f, 0.0144544f, 0.016788f, 0.0194984f, 0.0226464f, 0.0263027f, 0.0305492f, 0.0346737f, 0.039355f, 0.044157f, 0.0501187f, 0.0562341f, 0.0630957f, 0.0699842f, 0.0785236f, 0.0881049f, 0.0988553f, 0.112202f, 0.125893f, 0.142889f, 0.158489f, 0.175792f, 0.194984f, 0.216272f, 0.239883f, 0.266073f, 0.295121f, 0.323594f, 0.358922f, 0.39355f, 0.431519f, 0.473151f, 0.5188f, 0.568853f, 0.616595f, 0.676083f, 0.732825f, 0.794328f, 0.851138f, 0.912011f, 0.954993f, 1.0f};
const float kEnvAmp[64] = {0.0f, 0.00199526f, 0.00242661f, 0.00291743f, 0.00363078f, 0.00451856f, 0.0054325f, 0.00645654f, 0.00776247f, 0.00954993f, 0.0116145f, 0.0141254f, 0.0169824f, 0.0201837f, 0.0237137f, 0.0275423f, 0.031989f, 0.0380189f, 0.0436516f, 0.049545f, 0.0562341f, 0.0630957f, 0.0707946f, 0.0794328f, 0.0881049f, 0.0977237f, 0.107152f, 0.11749f, 0.128825f, 0.142889f, 0.156675f, 0.171791f, 0.186209f, 0.199526f, 0.216272f, 0.234423f, 0.254097f, 0.27227f, 0.288403f, 0.30903f, 0.327341f, 0.346737f, 0.371535f, 0.39355f, 0.416869f, 0.44157f, 0.467735f, 0.49545f, 0.524807f, 0.555904f, 0.588844f, 0.616595f, 0.645654f, 0.676083f, 0.707946f, 0.74131f, 0.776247f, 0.803526f, 0.841395f, 0.870964f, 0.912011f, 0.944061f, 0.977237f, 1.0f};
// cutoff 0, 4, 8 .. 96 -> Hz (the pole frequency of the 4-pole ladder); above 96: a semitone a step
const float kCutHz[25] = {43.2f, 54.4f, 68.6f, 86.4f, 108.8f, 137.1f, 179.2f, 234.1f, 297.9f, 379.2f, 482.5f, 610.9f, 794.3f, 1032.9f, 1307.7f, 1620.1f, 2007.1f, 2420.9f, 3250.0f, 4728.0f, 7066.0f, 9743.0f, 13435.0f, 17097.0f, 21000.0f};
float levelAmp(const float* t, float lv) // a level (fractional: modulated) through a table
{
    if (lv <= 0) return 0.f;
    if (lv >= 63) return t[63];
    const int i = int(lv);
    return t[i] + (t[i + 1] - t[i]) * (lv - float(i));
}
// an envelope segment's time: about x1.12 a step (8: 50 ms, 24: 290 ms, 40: 1.7 s, 48: 4.1 s, 63: ~24 s)
float envMs(float t) { return t <= 0 ? 0.f : t < 4 ? t * 7.25f : 117.f * std::pow(1.1203f, t - 16.f); }
// second release (measured): the release runs 1.6x slower down to level 24, then the rest takes 1.45 s
constexpr float kRel2Level = 24.f / 63.f, kRel2TailMs = 1450.f;
// LFO rate: slow steps up to 7, then linear (8: .65 Hz, 30: 7.8 Hz, 63: 18.6 Hz)
float lfoHz(float f) { return f <= 0 ? 0.f : f < 8 ? f * .0465f : (f - 6.f) * .327f; }
// LFO "delay": the time the depth takes from L1 to L2; a higher value is quicker (6: 1.8 s, 24: .4 s); 0 = at once
float lfoRampSec(float d) { return d <= 0 ? 0.f : 1.78f * std::pow(d / 6.f, -1.25f); }
// velocity -> its factor (nearly linear, a little less at the top)
float velCurve(float v)
{
    static const float x[5] = {0.f, .252f, .504f, .787f, 1.f}, y[5] = {0.f, .25f, .5f, .73f, 1.f};
    v = std::clamp(v, 0.f, 1.f);
    int k = 0;
    while (k < 3 && v > x[k + 1]) ++k;
    return y[k] + (y[k + 1] - y[k]) * (v - x[k]) / (x[k + 1] - x[k]);
}
// resonance 0..31 -> the ladder's feedback (its peak about 19 dB over the pass band at the top)
float resK(float r)
{
    static const float k[5] = {.4f, 1.2f, 2.3f, 3.15f, 3.25f};
    const float x = std::clamp(r, 0.f, 31.f) / 8.f;
    const int i = std::min(int(x), 3);
    const float f = std::min(1.f, x - float(i));
    return k[i] + (k[i + 1] - k[i]) * f;
}
// ... and the pass band it leaves (dB: resonance takes some of the level, as on the original)
float resPassDb(float r)
{
    static const float d[5] = {-.2f, -4.3f, -6.3f, -7.8f, -8.9f};
    const float x = std::clamp(r, 0.f, 31.f) / 8.f;
    const int i = std::min(int(x), 3);
    const float f = std::min(1.f, x - float(i));
    return d[i] + (d[i + 1] - d[i]) * f;
}
float glideMs(float g) { return g <= 0 ? 0.f : 2.f * std::pow(1.13f, g); }  // per octave
// the cutoff (key tracking 63 adds the key number: 1:1 from the bottom), through the measured table
float cutoffHz(float u)
{
    if (u <= 0) return kCutHz[0] * std::exp2(u / 12.f);
    if (u >= 96) return kCutHz[24] * std::exp2((u - 96.f) / 12.f);
    const int i = int(u / 4);
    const float f = u / 4 - float(i);
    return kCutHz[i] * std::pow(kCutHz[i + 1] / kCutHz[i], f);
}

} // namespace

const std::vector<const char*>& SqueeParams::WaveNames() { return kWaveNames; }
const std::vector<const char*>& SqueeParams::SourceNames() { return kSourceNames; }

const std::vector<ParamInfo>& SqueeParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v(kCount);
        const float off = float(kSrcOff), srcMax = float(kSources - 1);
        for (int e = 0; e < 4; ++e) {
            const std::string n = "Env " + std::to_string(e + 1) + " ";
            const int b = Env(e);
            v[size_t(b + kL1)] = {keep(n + "L1"), K::Linear, -63, 63, e == 3 ? 63.f : 63.f, ""};
            v[size_t(b + kL2)] = {keep(n + "L2"), K::Linear, -63, 63, e == 3 ? 50.f : 40.f, ""};
            v[size_t(b + kL3)] = {keep(n + "L3"), K::Linear, -63, 63, e == 3 ? 45.f : 0.f, ""};
            v[size_t(b + kT1)] = {keep(n + "T1"), K::Linear, 0, 63, 0, ""};
            v[size_t(b + kT2)] = {keep(n + "T2"), K::Linear, 0, 63, e == 3 ? 30.f : 28.f, ""};
            v[size_t(b + kT3)] = {keep(n + "T3"), K::Linear, 0, 63, e == 3 ? 30.f : 30.f, ""};
            v[size_t(b + kT4)] = {keep(n + "T4"), K::Linear, 0, 63, e == 3 ? 25.f : 25.f, ""};
            v[size_t(b + kVelLevel)] = {keep(n + "velocity level"), K::Linear, 0, 63, e == 3 ? 20.f : 0.f, ""};
            v[size_t(b + kT1Vel)] = {keep(n + "T1 velocity"), K::Linear, 0, 63, 0, ""};
            v[size_t(b + kKeyDecay)] = {keep(n + "key decay"), K::Linear, 0, 63, 0, ""};
        }
        for (int l = 0; l < 3; ++l) {
            const std::string n = "LFO " + std::to_string(l + 1) + " ";
            const int b = Lfo(l);
            v[size_t(b + kLWave)] = {keep(n + "wave"), K::Choice, 0, 3, 0, "", {"Triangle", "Saw", "Square", "Noise"}};
            v[size_t(b + kLFreq)] = {keep(n + "frequency"), K::Linear, 0, 63, 30, ""};
            v[size_t(b + kLL1)] = {keep(n + "L1"), K::Linear, 0, 63, 0, ""};
            v[size_t(b + kLL2)] = {keep(n + "L2"), K::Linear, 0, 63, 0, ""};
            v[size_t(b + kLDelay)] = {keep(n + "delay"), K::Linear, 0, 63, 0, ""};
            v[size_t(b + kLMod)] = {keep(n + "depth source"), K::Choice, 0, srcMax, l == 0 ? 11.f : off, "", kSourceNames};
            v[size_t(b + kLReset)] = {keep(n + "reset"), K::Toggle, 0, 1, 0};
            v[size_t(b + kLHuman)] = {keep(n + "humanize"), K::Toggle, 0, 1, 0};
        }
        for (int o = 0; o < 3; ++o) {
            const std::string n = "Osc " + std::to_string(o + 1) + " ";
            const int b = Osc(o);
            v[size_t(b + kOct)] = {keep(n + "octave"), K::Choice, 0, 8, 3, "", {"-3", "-2", "-1", "0", "+1", "+2", "+3", "+4", "+5"}};
            v[size_t(b + kSemi)] = {keep(n + "semitone"), K::Linear, 0, 11, 0, "st"};
            v[size_t(b + kFine)] = {keep(n + "fine"), K::Linear, 0, 31, o == 1 ? 3.f : 0.f, ""};
            v[size_t(b + kWave)] = {keep(n + "wave"), K::Choice, 0, float(kWaves - 1), 0, "", kWaveNames};
            v[size_t(b + kPSrc1)] = {keep(n + "pitch mod 1 source"), K::Choice, 0, srcMax, o == 0 ? 0.f : off, "", kSourceNames};
            v[size_t(b + kPAmt1)] = {keep(n + "pitch mod 1 amount"), K::Linear, -63, 63, o == 0 ? 3.f : 0.f, ""};
            v[size_t(b + kPSrc2)] = {keep(n + "pitch mod 2 source"), K::Choice, 0, srcMax, off, "", kSourceNames};
            v[size_t(b + kPAmt2)] = {keep(n + "pitch mod 2 amount"), K::Linear, -63, 63, 0, ""};
            v[size_t(b + kLevel)] = {keep(n + "level"), K::Linear, 0, 63, o < 2 ? 60.f : 0.f, ""};
            v[size_t(b + kOn)] = {keep(n + "on"), K::Toggle, 0, 1, o < 2 ? 1.f : 0.f};
            v[size_t(b + kASrc1)] = {keep(n + "level mod 1 source"), K::Choice, 0, srcMax, off, "", kSourceNames};
            v[size_t(b + kAAmt1)] = {keep(n + "level mod 1 amount"), K::Linear, -63, 63, 0, ""};
            v[size_t(b + kASrc2)] = {keep(n + "level mod 2 source"), K::Choice, 0, srcMax, off, "", kSourceNames};
            v[size_t(b + kAAmt2)] = {keep(n + "level mod 2 amount"), K::Linear, -63, 63, 0, ""};
        }
        v[kCutoff] = {"Cutoff", K::Linear, 0, 127, 50, ""};
        v[kRes] = {"Resonance", K::Linear, 0, 31, 4, ""};
        v[kKeyTrack] = {"Key tracking", K::Linear, 0, 63, 32, ""};
        v[kFSrc1] = {"Filter mod 1 source", K::Choice, 0, srcMax, 4, "", kSourceNames};
        v[kFAmt1] = {"Filter mod 1 amount", K::Linear, -63, 63, 40, ""};
        v[kFSrc2] = {"Filter mod 2 source", K::Choice, 0, srcMax, off, "", kSourceNames};
        v[kFAmt2] = {"Filter mod 2 amount", K::Linear, -63, 63, 0, ""};
        v[kFinal] = {"Final level", K::Linear, 0, 63, 63, ""};
        v[kPan] = {"Pan", K::Linear, 0, 15, 8, ""};
        v[kPanSrc] = {"Pan mod source", K::Choice, 0, srcMax, off, "", kSourceNames};
        v[kPanAmt] = {"Pan mod amount", K::Linear, -63, 63, 0, ""};
        v[kSync] = {"Sync", K::Toggle, 0, 1, 0};
        v[kAM] = {"AM", K::Toggle, 0, 1, 0};
        v[kMono] = {"Mono", K::Toggle, 0, 1, 0};
        v[kGlide] = {"Glide", K::Linear, 0, 63, 0, ""};
        v[kVoiceRestart] = {"Voice restart", K::Toggle, 0, 1, 0};
        v[kEnvRestart] = {"Env restart", K::Toggle, 0, 1, 0};
        v[kOscRestart] = {"Osc restart", K::Toggle, 0, 1, 0};
        v[kCycle] = {"Cycle", K::Toggle, 0, 1, 0};
        v[kSaturation] = {"Saturation", K::Linear, 0, 100, 15, "%"};
        v[kMuffle] = {"Muffle", K::Toggle, 0, 1, 0};
        v[kBendRange] = {"Bend range", K::Linear, 1, 12, 2, "st"};
        v[kVolume] = {"Volume", K::Linear, -36, 6, -14, "dB"};
        v[kWaveSet] = {"Waves", K::Choice, 0, 1, 1, "", {"Built-in", "Sampled"}};
        for (int e = 0; e < 4; ++e) v[size_t(kRel2 + e)] = {keep("Env " + std::to_string(e + 1) + " 2nd release"), K::Toggle, 0, 1, 0};
        return v;
    }();
    return ps;
}

const std::vector<SqueeParams::Row>& SqueeParams::Layout()
{
    static const std::vector<Row> rows = [] {
        std::vector<Row> r;
        for (int o = 0; o < 3; ++o) {
            const int b = Osc(o);
            r.push_back({o, "Wave", -1});
            for (int i : {kWave, kOct, kSemi, kFine}) r.push_back({o, nullptr, b + i});
            r.push_back({o, "Pitch modulation", -1});
            for (int i : {kPSrc1, kPAmt1, kPSrc2, kPAmt2}) r.push_back({o, nullptr, b + i});
            r.push_back({o, "Amplifier", -1});
            for (int i : {kOn, kLevel, kASrc1, kAAmt1, kASrc2, kAAmt2}) r.push_back({o, nullptr, b + i});
        }
        r.push_back({3, "Filter", -1});
        for (int i : {kCutoff, kRes, kKeyTrack, kFSrc1, kFAmt1, kFSrc2, kFAmt2}) r.push_back({3, nullptr, i});
        r.push_back({3, "Amp (envelope 4)", -1});
        for (int i : {kFinal, kPan, kPanSrc, kPanAmt, kSaturation, kMuffle}) r.push_back({3, nullptr, i});
        for (int e = 0; e < 4; ++e) {
            r.push_back({4, e == 3 ? "Envelope 4 (amp)" : e == 0 ? "Envelope 1" : e == 1 ? "Envelope 2" : "Envelope 3", -1});
            for (int i = 0; i < kEnvCount; ++i) r.push_back({4, nullptr, Env(e) + i});
            r.push_back({4, nullptr, kRel2 + e});
        }
        for (int l = 0; l < 3; ++l) {
            r.push_back({5, l == 0 ? "LFO 1" : l == 1 ? "LFO 2" : "LFO 3", -1});
            for (int i = 0; i < kLfoCount; ++i) r.push_back({5, nullptr, Lfo(l) + i});
        }
        r.push_back({6, "Oscillators", -1});
        for (int i : {kWaveSet, kSync, kAM, kOscRestart}) r.push_back({6, nullptr, i});
        r.push_back({6, "Voice", -1});
        for (int i : {kMono, kGlide, kVoiceRestart, kEnvRestart, kCycle, kBendRange, kVolume}) r.push_back({6, nullptr, i});
        return r;
    }();
    return rows;
}

void SqueeParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle || (p.unit[0] == 0 && i != kVolume)) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

void SqueeParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
    patchName = "INIT";
    bankFile.clear();
    program = -1;
}

bool SqueeParams::LoadProgram(const std::string& path, int index, std::string& err)
{
    std::vector<SqueeProgram> progs;
    if (!ReadSqueeBank(path, progs, err)) return false;
    if (index < 0 || index >= int(progs.size())) {
        err = "no program " + std::to_string(index + 1) + " in " + path + " (it has " + std::to_string(progs.size()) + ")";
        return false;
    }
    ApplyProgram(progs[size_t(index)].data.data());
    bankFile = path;
    program = index;
    return true;
}

void SqueeParams::ApplyProgram(const uint8_t* d)
{
    auto sgn = [](int b) { b &= 127; return float(b < 64 ? b : b - 128); }; // -63..63 (64: none)
    patchName.clear();
    for (int i = 0; i < 6; ++i) patchName += (d[i] >= 32 && d[i] < 127) ? char(d[i]) : ' ';
    while (!patchName.empty() && patchName.back() == ' ') patchName.pop_back();
    for (int e = 0; e < 4; ++e) {
        const uint8_t* b = d + 6 + 10 * e;
        Set(Env(e) + kL1, sgn(b[0] >> 1)); Set(Env(e) + kL2, sgn(b[1] >> 1)); Set(Env(e) + kL3, sgn(b[2] >> 1));
        for (int t = 0; t < 4; ++t) Set(Env(e) + kT1 + t, float(b[3 + t] & 63));
        Set(Env(e) + kVelLevel, float(b[7] >> 2));
        Set(Env(e) + kT1Vel, float(b[8] & 63));
        Set(Env(e) + kKeyDecay, float(b[9] & 63));
        Set(kRel2 + e, float(b[6] >> 7));
    }
    for (int l = 0; l < 3; ++l) {
        const uint8_t* b = d + 46 + 4 * l;
        Set(Lfo(l) + kLWave, float(b[0] >> 6));
        Set(Lfo(l) + kLFreq, float(b[0] & 63));
        Set(Lfo(l) + kLL1, float(b[1] & 63));
        Set(Lfo(l) + kLL2, float(b[2] & 63));
        Set(Lfo(l) + kLMod, float(((b[1] >> 6) << 2) | (b[2] >> 6))); // the high bits in the first byte
        Set(Lfo(l) + kLReset, float(b[3] >> 7));
        Set(Lfo(l) + kLHuman, float((b[3] >> 6) & 1));
        Set(Lfo(l) + kLDelay, float(b[3] & 63));
    }
    for (int o = 0; o < 3; ++o) {
        const uint8_t* b = d + 58 + 10 * o;
        const int pitch = std::min(int(b[0]), 107);
        Set(Osc(o) + kOct, float(pitch / 12));
        Set(Osc(o) + kSemi, float(pitch % 12));
        Set(Osc(o) + kFine, float(b[1] >> 3));
        Set(Osc(o) + kPSrc1, float(b[2] & 15)); Set(Osc(o) + kPSrc2, float(b[2] >> 4));
        Set(Osc(o) + kPAmt1, sgn(b[3] >> 1)); Set(Osc(o) + kPAmt2, sgn(b[4] >> 1));
        Set(Osc(o) + kWave, float(b[5] < kWaves ? b[5] : b[5] % kWaves));
        Set(Osc(o) + kOn, float(b[6] >> 7));
        Set(Osc(o) + kLevel, float((b[6] >> 1) & 63));
        Set(Osc(o) + kASrc1, float(b[7] & 15)); Set(Osc(o) + kASrc2, float(b[7] >> 4));
        Set(Osc(o) + kAAmt1, sgn(b[8] >> 1)); Set(Osc(o) + kAAmt2, sgn(b[9] >> 1));
    }
    Set(kAM, float(d[88] >> 7));
    Set(kFinal, float((d[88] >> 1) & 63));
    Set(kSync, float(d[89] >> 7));
    Set(kCutoff, float(d[89] & 127));
    Set(kRes, float(d[90] & 31));
    Set(kFSrc1, float(d[91] & 15)); Set(kFSrc2, float(d[91] >> 4));
    Set(kVoiceRestart, float(d[92] >> 7)); Set(kFAmt1, sgn(d[92]));
    Set(kMono, float(d[93] >> 7)); Set(kFAmt2, sgn(d[93]));
    Set(kEnvRestart, float(d[94] >> 7)); Set(kKeyTrack, float((d[94] >> 1) & 63));
    Set(kOscRestart, float(d[95] >> 7)); Set(kGlide, float(std::min(d[95] & 127, 63)));
    Set(kPan, float(d[100] >> 4)); Set(kPanSrc, float(d[100] & 15));
    Set(kCycle, float(d[101] >> 7)); Set(kPanAmt, sgn(d[101]));
}

bool ReadSqueeBank(const std::string& path, std::vector<SqueeProgram>& out, std::string& err)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) { err = "can not read " + path; return false; }
    const std::vector<uint8_t> d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    out.clear();
    for (size_t i = 0; i + 5 < d.size(); ++i) { // every dump in the file: F0 0F 02 <channel> 01 (one program) / 02 (40)
        if (d[i] != 0xF0 || d[i + 1] != 0x0F || d[i + 2] != 0x02 || (d[i + 4] != 1 && d[i + 4] != 2)) continue;
        const int n = d[i + 4] == 2 ? 40 : 1;
        size_t at = i + 5;
        for (int k = 0; k < n && at + 204 <= d.size(); ++k, at += 204) {
            SqueeProgram p;
            for (int b = 0; b < 102; ++b) p.data[size_t(b)] = uint8_t((d[at + 2 * size_t(b)] & 15) | ((d[at + 2 * size_t(b) + 1] & 15) << 4));
            for (int c = 0; c < 6; ++c) p.name += (p.data[size_t(c)] >= 32 && p.data[size_t(c)] < 127) ? char(p.data[size_t(c)]) : ' ';
            while (!p.name.empty() && p.name.back() == ' ') p.name.pop_back();
            out.push_back(p);
        }
        i = at - 1;
    }
    if (out.empty()) { err = "no programs in " + path; return false; }
    return true;
}

/* ------------------------------------------------------------ the synth */

void SqueeSynth::Prepare()
{
    std::call_once(gOnce, [] {
        gWaves = new std::vector<Wave>(buildWaves());
        gSampled = new std::vector<std::vector<Zone>>(loadSampled());
    });
}

int SqueeSynth::SampledWaves()
{
    Prepare();
    int n = 0;
    for (const auto& zs : *gSampled) n += !zs.empty();
    return n;
}

int SqueeSynth::Active() const
{
    int n = 0;
    for (const Voice& v : v_) n += v.key >= 0;
    return n;
}

void SqueeSynth::Kill()
{
    for (Voice& v : v_) v = Voice{};
    nHeld_ = 0;
}

void SqueeSynth::ReleaseAll()
{
    for (Voice& v : v_)
        if (v.key >= 0) { v.held = v.sustained = false; for (int e = 0; e < 4; ++e) releaseEnv(v, e); }
    nHeld_ = 0;
}

void SqueeSynth::Control(int cc, int value)
{
    const float x = float(value) / 127.f;
    if (cc == 1) wheel_ = x;
    else if (cc == 2) breath_ = x;
    else if (cc == 4) pedal_ = x;
    else if (cc == 120) Kill();
    else if (cc == 123) ReleaseAll();
    else if (cc == 64) {
        sustain_ = value >= 64;
        if (!sustain_)
            for (Voice& v : v_)
                if (v.key >= 0 && v.sustained && !v.held) { v.sustained = false; for (int e = 0; e < 4; ++e) releaseEnv(v, e); }
    }
}

void SqueeSynth::startEnv(Voice& v, int e, bool restart)
{
    Env& en = v.env[e];
    if (restart) en.v = 0;
    en.stage = 0;
    en.left = 0; // the first segment starts on the next step
}

void SqueeSynth::releaseEnv(Voice& v, int e)
{
    if (params_ && params_->Get(P::kCycle) >= .5f) return; // cycle: the envelopes run their whole course
    Env& en = v.env[e];
    if (en.stage >= 1 && en.stage <= 4) { en.stage = 4; en.left = 0; } // to the release on the next step
}

// stages: 0..2 toward L1, L2, L3 (T1-T3), 3 sustain at L3, 4 release (T4) to 0, 5 done
void SqueeSynth::stepEnv(Voice& v, int e, int n, int rate)
{
    Env& en = v.env[e];
    const P& p = *params_;
    const int b = P::Env(e);
    // after the release: done, or the second release's tail (stage 6)
    auto next = [&](int st) { return st == 4 ? (p.Get(P::kRel2 + e) >= .5f && en.to > 0 ? 6 : 5) : st == 6 ? 5 : st + 1; };
    while (n > 0) {
        if (en.stage == 5) { en.v = 0; return; }
        if (en.stage == 3) {
            if (p.Get(P::kCycle) >= .5f) { en.stage = 4; en.left = 0; continue; }
            return; // sustain
        }
        if (en.left <= 0) { // start the segment toward its level
            float ms = 0, to = 0;
            const float vel = v.vel;
            const float keyDecay = std::exp(-.00094f * p.Get(b + P::kKeyDecay) * std::max(0.f, float(v.key) - 40.f)); // (measured: shorter decays above key 40)
            const float lvScale = 1 - p.Get(b + P::kVelLevel) / 63.f * (1 - velCurve(vel));
            if (en.stage == 0) { ms = envMs(p.Get(b + P::kT1)) * std::exp(-.108f * p.Get(b + P::kT1Vel) * vel); /* measured */ to = p.Get(b + P::kL1) / 63.f * lvScale; }
            else if (en.stage == 1) { ms = envMs(p.Get(b + P::kT2)) * keyDecay; to = p.Get(b + P::kL2) / 63.f * lvScale; }
            else if (en.stage == 2) { ms = envMs(p.Get(b + P::kT3)) * keyDecay; to = p.Get(b + P::kL3) / 63.f * lvScale; }
            else if (en.stage == 4) {
                ms = envMs(p.Get(b + P::kT4));
                to = 0;
                if (p.Get(P::kRel2 + e) >= .5f) { // second release: slower down to level 24, then a fixed tail
                    if (en.v > kRel2Level) { ms *= 1.6f * (en.v - kRel2Level) / std::max(en.v, 1e-3f); to = kRel2Level; }
                    else { en.stage = 6; continue; }
                }
            } else { ms = kRel2TailMs * std::min(en.v, kRel2Level) / kRel2Level; to = 0; } // stage 6: the tail
            en.from = en.v;
            en.to = to;
            en.total = en.left = std::max(1, int(ms * .001f * float(rate)));
            if (ms <= 0) { en.v = to; en.left = 0; en.stage = next(en.stage); continue; }
        }
        const int k = std::min(n, en.left);
        en.left -= k;
        n -= k;
        en.v = en.to + (en.from - en.to) * float(en.left) / float(en.total);
        if (en.left <= 0) { en.v = en.to; en.stage = next(en.stage); }
    }
}

void SqueeSynth::startVoice(Voice& v, int key, float vel, bool legato)
{
    const P& p = *params_;
    const bool envRestart = p.Get(P::kEnvRestart) >= .5f || v.key < 0;
    v.target = float(key);
    if (!legato || p.Get(P::kGlide) <= 0) v.pitch = float(key);
    v.key = key;
    v.vel = vel;
    v.held = true;
    v.sustained = false;
    v.age = ++clock_;
    if (legato) return; // mono legato: glide on, envelopes keep going
    for (int e = 0; e < 4; ++e) startEnv(v, e, envRestart);
    for (int o = 0; o < 3; ++o) {
        const int wi = int(p.Get(P::Osc(o) + P::kWave));
        const bool oneShot = (*gWaves)[size_t(wi)].kind != Wave::Cycle ||
                             (p.Get(P::kWaveSet) >= .5f && !(*gSampled)[size_t(wi)].empty() && (*gSampled)[size_t(wi)][0].w.kind != Wave::Cycle);
        v.shot[o] = nullptr;
        if (p.Get(P::kOscRestart) >= .5f || oneShot) v.ph[o] = 0;
        else v.ph[o] = double(lcg(rnd_) >> 8) / double(1 << 24);
        v.done[o] = false;
    }
    for (int l = 0; l < 3; ++l) {
        if (p.Get(P::Lfo(l) + P::kLReset) >= .5f) v.lfoPh[l] = 0;
        v.lfoT[l] = 0;
        v.lfoHz[l] = lfoHz(p.Get(P::Lfo(l) + P::kLFreq)) * (p.Get(P::Lfo(l) + P::kLHuman) >= .5f ? 1 + frand(rnd_) * .12f : 1.f);
    }
}

void SqueeSynth::NoteOn(int key, float velocity)
{
    if (!params_ || !gWaves) return;
    const P& p = *params_;
    if (nHeld_ < 16) heldKeys_[nHeld_++] = key;
    if (p.Get(P::kMono) >= .5f) {
        Voice& v = v_[0];
        for (int i = 1; i < kVoices; ++i) if (v_[i].key >= 0) v_[i] = Voice{};
        const bool legato = v.key >= 0 && v.held;
        startVoice(v, key, velocity, legato);
        return;
    }
    Voice* use = nullptr;
    if (p.Get(P::kVoiceRestart) >= .5f) // the same key: its voice again
        for (Voice& v : v_) if (v.key == key) { use = &v; break; }
    if (!use) for (Voice& v : v_) if (v.key < 0) { use = &v; break; }
    if (!use) { // steal: the oldest released, else the oldest
        for (Voice& v : v_) if (!v.held && (!use || v.age < use->age)) use = &v;
        if (!use) for (Voice& v : v_) if (!use || v.age < use->age) use = &v;
        *use = Voice{};
    }
    startVoice(*use, key, velocity, false);
}

void SqueeSynth::NoteOff(int key)
{
    if (!params_) return;
    for (int i = 0; i < nHeld_; ++i)
        if (heldKeys_[i] == key) { for (int j = i; j + 1 < nHeld_; ++j) heldKeys_[j] = heldKeys_[j + 1]; --nHeld_; break; }
    if (params_->Get(P::kMono) >= .5f) {
        Voice& v = v_[0];
        if (v.key != key) return;
        if (nHeld_ > 0) { startVoice(v, heldKeys_[nHeld_ - 1], v.vel, true); return; } // back to the key still held
    }
    for (Voice& v : v_)
        if (v.key == key && v.held) {
            v.held = false;
            if (sustain_) { v.sustained = true; continue; }
            for (int e = 0; e < 4; ++e) releaseEnv(v, e);
        }
}

void SqueeSynth::Render(float* out, int frames, int rate)
{
    if (!params_ || !gWaves) return;
    const P& p = *params_;
    const std::vector<Wave>& waves = *gWaves;
    const bool sampled = params_->Get(P::kWaveSet) >= .5f;
    constexpr int kBlock = 32;
    const float sr = float(rate);
    const float vol = std::pow(10.f, p.Get(P::kVolume) / 20.f) * 1.73f; // (Volume 0 dB: the original's level)
    const float sat = p.Get(P::kSaturation) / 100.f;
    const bool sync = p.Get(P::kSync) >= .5f, am = p.Get(P::kAM) >= .5f, muffle = p.Get(P::kMuffle) >= .5f;
    const float rr = p.Get(P::kRes), resLift = 1 + .127f * std::min(rr, 16.f) / 16.f + .02f * std::clamp(rr - 16.f, 0.f, 8.f) / 8.f; // (the original's peak sits up to 2.4 semitones above)
    const float res = resK(p.Get(P::kRes)), passGain = (1 + res) * std::pow(10.f, resPassDb(p.Get(P::kRes)) / 20.f);
    const float bendSt = bend_ * p.Get(P::kBendRange);
    const float glideSec = glideMs(p.Get(P::kGlide)) * .001f;
    for (Voice& v : v_) {
        if (v.key < 0) continue;
        for (int at = 0; at < frames; at += kBlock) {
            const int n = std::min(kBlock, frames - at);
            for (int e = 0; e < 4; ++e) stepEnv(v, e, n, rate);
            if (v.env[3].stage == 5) { v.key = -1; break; } // the amp envelope ended
            // glide
            if (v.pitch != v.target) {
                const float stepSt = glideSec > 0 ? float(n) / (glideSec * sr) * 12.f : 1e9f;
                v.pitch = v.pitch < v.target ? std::min(v.target, v.pitch + stepSt) : std::max(v.target, v.pitch - stepSt);
            }
            // sources
            float src[P::kSources] = {};
            for (int l = 0; l < 3; ++l) {
                const int b = P::Lfo(l);
                v.lfoPh[l] += v.lfoHz[l] * float(n) / sr;
                if (v.lfoPh[l] >= 1) { v.lfoPh[l] -= std::floor(v.lfoPh[l]); v.lfoNoise[l] = frand(rnd_); }
                const float ph = v.lfoPh[l];
                float w = 0;
                switch (int(p.Get(b + P::kLWave))) {
                case 0: w = ph < .5f ? 4 * ph - 1 : 3 - 4 * ph; break;
                case 1: w = 2 * ph - 1; break;
                case 2: w = ph < .5f ? 1.f : -1.f; break;
                default: w = v.lfoNoise[l]; break;
                }
                const float dly = lfoRampSec(p.Get(b + P::kLDelay));
                v.lfoT[l] += float(n) / sr;
                const float ramp = dly > 0 ? std::min(1.f, v.lfoT[l] / dly) : 1.f;
                const float l1 = p.Get(b + P::kLL1), l2 = p.Get(b + P::kLL2);
                float depth = l1 + (l2 - l1) * ramp;
                const int ms = int(p.Get(b + P::kLMod));
                if (ms != P::kSrcOff && ms >= 3) depth = std::clamp(depth + 63.f * (ms == 11 ? wheel_ : ms == 13 ? breath_ : ms == 12 ? pedal_ : ms == 14 ? press_ : ms == 7 ? v.vel : 0.f), 0.f, 63.f);
                src[l] = w * depth / 63.f * .5f; // (an LFO swings half as far as an envelope reaches)
            }
            for (int e = 0; e < 4; ++e) src[3 + e] = v.env[e].v;
            src[7] = v.vel;
            src[8] = v.vel * v.vel;
            src[9] = float(v.key) / 127.f;
            src[10] = (float(v.key) - 60.f) / 63.f;
            src[11] = wheel_;
            src[12] = pedal_;
            src[13] = breath_;
            src[14] = press_;
            src[15] = 0;
            auto mod = [&](int s, int a) { const int si = int(p.Get(s)); return si >= 0 && si < P::kSources ? src[si] * p.Get(a) : 0.f; };
            // oscillators: increment, level
            double inc[3];
            float gain[3];
            const Wave* wv[3];
            int mip[3];
            for (int o = 0; o < 3; ++o) {
                const int b = P::Osc(o);
                const int wi = int(p.Get(b + P::kWave));
                const float semis = v.pitch + (p.Get(b + P::kOct) - 3) * 12 + p.Get(b + P::kSemi) + p.Get(b + P::kFine) / 32.f + bendSt +
                                    (mod(b + P::kPSrc1, b + P::kPAmt1) + mod(b + P::kPSrc2, b + P::kPAmt2)) * .485f; // (63: about 2.5 octaves)
                wv[o] = &waves[size_t(wi)];
                if (sampled && !(*gSampled)[size_t(wi)].empty()) { // the sampled set: the zone for this pitch (a sample keeps the one it started on)
                    const std::vector<Zone>& zs = (*gSampled)[size_t(wi)];
                    if (zs[0].w.kind == Wave::Cycle) wv[o] = zoneFor(zs, semis);
                    else {
                        bool mine = false;
                        for (const Zone& z : zs) mine |= v.shot[o] == &z.w;
                        if (!mine) v.shot[o] = zoneFor(zs, semis);
                        wv[o] = static_cast<const Wave*>(v.shot[o]);
                    }
                }
                const double hz = 440.0 * std::exp2((double(semis) - 69.0) / 12.0);
                if (wv[o]->kind == Wave::Cycle) {
                    inc[o] = hz / sr;
                    const double allowed = .45 / std::max(inc[o], 1e-9);
                    int k = 0;
                    while (k < Wave::kMips - 1 && double(256 >> k) > allowed) ++k;
                    mip[o] = k;
                } else {
                    inc[o] = hz / wv[o]->rootHz * wv[o]->rate / sr;
                    mip[o] = 0;
                }
                float lv = p.Get(b + P::kLevel) + mod(b + P::kASrc1, b + P::kAAmt1) + mod(b + P::kASrc2, b + P::kAAmt2);
                gain[o] = p.Get(b + P::kOn) >= .5f ? levelAmp(kOscAmp, lv) : 0.f;
            }
            // filter
            const float u = p.Get(P::kCutoff) + p.Get(P::kKeyTrack) / 63.f * v.pitch +
                            mod(P::kFSrc1, P::kFAmt1) + mod(P::kFSrc2, P::kFAmt2);
            const float g = std::tan(kPi * std::min(cutoffHz(u) * resLift, sr * .45f) / sr), G = g / (1 + g);
            // amp, pan
            const float amp = levelAmp(kEnvAmp, v.env[3].v * p.Get(P::kFinal)); // (envelope 4 in its levels, the final level scaling it)
            const float pan = std::clamp((p.Get(P::kPan) - 8.f) / 7.f + mod(P::kPanSrc, P::kPanAmt) / 63.f, -1.f, 1.f);
            const float gl = std::sqrt(.5f * (1 - pan)), gr = std::sqrt(.5f * (1 + pan));
            float* o2 = out + 2 * at;
            for (int i = 0; i < n; ++i) {
                float y[3];
                bool wrapped0 = false;
                for (int o = 0; o < 3; ++o) {
                    const Wave& w = *wv[o];
                    float s = 0;
                    if (w.kind == Wave::Cycle) {
                        const std::vector<float>& t = w.mip[mip[o]];
                        const double x = v.ph[o] * Wave::kN;
                        const int i0 = int(x) & (Wave::kN - 1);
                        const float f = float(x - std::floor(x));
                        s = t[size_t(i0)] + (t[size_t((i0 + 1) & (Wave::kN - 1))] - t[size_t(i0)]) * f;
                        v.ph[o] += inc[o];
                        if (v.ph[o] >= 1) { v.ph[o] -= std::floor(v.ph[o]); if (o == 0) wrapped0 = true; }
                    } else if (!v.done[o]) {
                        const size_t len = w.data.size();
                        size_t i0 = size_t(v.ph[o]);
                        if (i0 + 1 >= len) {
                            if (w.kind == Wave::Loop) { v.ph[o] = std::fmod(v.ph[o], double(len - 1)); i0 = size_t(v.ph[o]); }
                            else { v.done[o] = true; y[o] = 0; continue; }
                        }
                        const float f = float(v.ph[o] - double(i0));
                        s = w.data[i0] + (w.data[i0 + 1] - w.data[i0]) * f;
                        v.ph[o] += inc[o];
                    }
                    y[o] = s;
                    if (o == 1 && sync && wrapped0) v.ph[1] = 0; // osc 2 restarts with osc 1's cycle
                }
                if (am) y[1] *= y[0]; // osc 1 modulates osc 2's amplitude
                float x = y[0] * gain[0] + y[1] * gain[1] + y[2] * gain[2];
                // 4-pole low pass: a zero-delay feedback ladder (the feedback solved for this sample), a soft clip in it
                float* s = v.lad[0];
                const float G2 = G * G, G4 = G2 * G2, Gm = 1 - G;
                const float S = Gm * (G2 * G * s[0] + G2 * s[1] + G * s[2] + s[3]);
                const float y4 = (G4 * x + S) / (1 + res * G4);
                float in = x - res * (std::fabs(y4) < 1.5f ? y4 : std::tanh(y4 / 3) * 3); // (soft only when it overloads)
                for (int k = 0; k < 4; ++k) {
                    const float vv = (in - s[k]) * G;
                    const float yk = vv + s[k];
                    s[k] = yk + vv;
                    in = yk;
                }
                float yv = in * passGain;
                if (sat > 0) yv = std::tanh(yv * (1 + sat * 3)) / (1 + sat * 1.2f);
                yv *= amp * vol;
                o2[2 * i] += yv * gl;
                o2[2 * i + 1] += yv * gr;
            }
        }
    }
    if (muffle) // the era's warm, dull top end
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) { muffle_[c] += .35f * (out[2 * i + c] - muffle_[c]); out[2 * i + c] = muffle_[c]; }
}

} // namespace daw
