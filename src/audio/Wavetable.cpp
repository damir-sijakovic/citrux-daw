#include "audio/Wavetable.h"
#include "audio/Sampler.h" // LoadWav
#include "ui/Fft.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>

namespace daw {

namespace {

constexpr float kPi = 3.14159265358979f;
using Spectrum = std::vector<std::complex<float>>; // [h] = harmonic h (1..1024), x(t) = sum 2 Re(c e^(i 2 pi h t))

// a frame from N samples of one cycle -> its harmonics 1..1024 (DC dropped)
Spectrum analyse(const float* x, int n)
{
    std::vector<std::complex<float>> a(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) a[size_t(i)] = x[i];
    FftInPlace(a);
    Spectrum s(1025);
    for (int h = 1; h <= 1024 && h < n / 2; ++h) s[size_t(h)] = a[size_t(h)] / float(n);
    return s;
}

// harmonics up to maxH -> len samples of one cycle
void synthesize(const Spectrum& s, int maxH, int len, float* out)
{
    std::vector<std::complex<float>> a(static_cast<size_t>(len));
    for (int h = 1; h <= maxH && h < len / 2 && h < int(s.size()); ++h) {
        a[size_t(h)] = std::conj(s[size_t(h)]);       // inverse transform via the forward one: conj in,
        a[size_t(len - h)] = s[size_t(h)];            // conj out (the mirrored bin is the conjugate)
    }
    FftInPlace(a);
    for (int i = 0; i < len; ++i) out[i] = a[size_t(i)].real(); // conj(sum) real part = real part
}

std::shared_ptr<Wavetable> build(const std::string& name, const std::string& id, const std::vector<Spectrum>& frames)
{
    auto t = std::make_shared<Wavetable>();
    t->name = name;
    t->id = id;
    t->frames = int(frames.size());
    int off = 0;
    for (int k = 0; k < Wavetable::kLevels; ++k) {
        const int harmonics = 1024 >> k;
        t->len[size_t(k)] = std::clamp(4 * harmonics, 256, 4096); // >= 4 samples per period of the top harmonic
        t->offset[size_t(k)] = off;
        off += t->len[size_t(k)] + 1; // + the wrap-around sample (interpolation without a modulo)
    }
    t->stride = off;
    t->data.assign(size_t(t->frames) * size_t(off), 0.f);
    float peak = 1e-9f;
    for (int f = 0; f < t->frames; ++f)
        for (int k = 0; k < Wavetable::kLevels; ++k) {
            float* c = t->data.data() + size_t(f) * size_t(off) + size_t(t->offset[size_t(k)]);
            const int len = t->len[size_t(k)];
            synthesize(frames[size_t(f)], 1024 >> k, len, c);
            c[len] = c[0];
            if (k == 0)
                for (int i = 0; i < len; ++i) peak = std::max(peak, std::fabs(c[i]));
        }
    const float g = .9f / peak; // the whole table to the same peak (the frames keep their relative levels)
    for (float& v : t->data) v *= g;
    return t;
}

// one cycle sampled at n points (fine enough that the kept 1024 harmonics hardly alias)
Spectrum fromFunction(const std::function<float(float)>& f, int n = 16384)
{
    std::vector<float> x(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) x[size_t(i)] = f(float(i) / float(n));
    return analyse(x.data(), n);
}

Spectrum fromAmplitudes(const std::function<float(int)>& amp) // sine harmonics with these amplitudes
{
    Spectrum s(1025);
    for (int h = 1; h <= 1024; ++h) s[size_t(h)] = std::complex<float>(0, -.5f * amp(h)); // A sin = 2 Re(-iA/2 e^(i..))
    return s;
}

Spectrum mix(const Spectrum& a, const Spectrum& b, float t)
{
    Spectrum s(a.size());
    for (size_t h = 0; h < s.size(); ++h) s[h] = a[h] * (1 - t) + b[h] * t;
    return s;
}

// a row of frames morphing through the given key shapes, evenly spaced
std::vector<Spectrum> morph(const std::vector<Spectrum>& keys, int frames)
{
    std::vector<Spectrum> out;
    for (int f = 0; f < frames; ++f) {
        const float pos = float(f) / float(frames - 1) * float(keys.size() - 1);
        const int i = std::min(int(pos), int(keys.size()) - 2);
        out.push_back(mix(keys[size_t(i)], keys[size_t(i + 1)], pos - float(i)));
    }
    return out;
}

// every frame to the same loudness (RMS), so moving through the table doesn't change the level
std::vector<Spectrum> evenLevel(std::vector<Spectrum> frames)
{
    for (Spectrum& f : frames) {
        float e = 0;
        for (const auto& c : f) e += std::norm(c);
        if (e > 1e-12f)
            for (auto& c : f) c /= std::sqrt(e);
    }
    return frames;
}

float sawOf(float p) { return 2 * (p - std::floor(p)) - 1; }
float foldOf(float x) { return std::asin(std::sin(x)) * (2 / kPi); } // triangle wavefolder, -1..1

const std::vector<std::string>& builtinNames()
{
    static const std::vector<std::string> n = {"Basic shapes", "PWM", "Sync", "Vowels", "Harmonics", "Saw stack",
                                                "Junkyard", "Crude Math I", "Crude Math II", "Crude Math III", "Nickel", "Graphite"};
    return n;
}

std::shared_ptr<Wavetable> makeBuiltin(const std::string& name)
{
    const std::string id = "builtin:" + name;
    std::vector<Spectrum> frames;
    if (name == "Basic shapes") { // sine -> triangle -> saw -> square
        const Spectrum sine = fromAmplitudes([](int h) { return h == 1 ? 1.f : 0.f; });
        const Spectrum tri = fromAmplitudes([](int h) { return h % 2 ? 8 / (kPi * kPi * h * h) * ((h / 2) % 2 ? -1.f : 1.f) : 0.f; });
        const Spectrum saw = fromAmplitudes([](int h) { return 2 / (kPi * h) * (h % 2 ? 1.f : -1.f); });
        const Spectrum sq = fromAmplitudes([](int h) { return h % 2 ? 4 / (kPi * h) : 0.f; });
        frames = morph({sine, tri, saw, sq}, 64);
    } else if (name == "PWM") { // pulse width 50 % -> 3 %
        for (int f = 0; f < 64; ++f) {
            const float w = .5f - .47f * float(f) / 63.f;
            frames.push_back(fromFunction([w](float t) { return t < w ? 1.f : -1.f; }));
        }
    } else if (name == "Sync") { // a saw hard-synced to the cycle, its own frequency 1x -> 6x
        for (int f = 0; f < 64; ++f) {
            const float r = 1 + 5 * float(f) / 63.f;
            frames.push_back(fromFunction([r](float t) { const float p = t * r; return 2 * (p - std::floor(p)) - 1; }));
        }
    } else if (name == "Vowels") { // formants of a, e, i, o, u on a 110 Hz voice (they move with the pitch)
        static const float vf[5][3] = {{800, 1150, 2900}, {400, 1600, 2700}, {270, 2300, 3000}, {450, 800, 2830}, {325, 700, 2530}};
        static const float va[3] = {1, .5f, .25f};
        std::vector<Spectrum> keys;
        for (const auto& v : vf)
            keys.push_back(fromAmplitudes([&v](int h) {
                const float hz = 110.f * float(h);
                float a = 0;
                for (int k = 0; k < 3; ++k) a += va[k] * std::exp(-std::pow((hz - v[k]) / (60.f + .08f * v[k]), 2.f));
                return a / std::sqrt(float(h)) + .02f / float(h);
            }));
        frames = morph(keys, 64);
    } else if (name == "Harmonics") { // frame k: harmonics 1..k+1, adding one at a time
        for (int f = 0; f < 64; ++f)
            frames.push_back(fromAmplitudes([f](int h) { return h <= f + 1 ? 1.f / std::sqrt(float(h)) : 0.f; }));
    } else if (name == "Saw stack") { // a saw with its octaves / fifths faded in
        for (int f = 0; f < 64; ++f) {
            const float t = float(f) / 63.f;
            frames.push_back(fromFunction([t](float x) {
                auto saw = [](float p) { return 2 * (p - std::floor(p)) - 1; };
                return saw(x) + t * .7f * saw(2 * x + .1f) + t * t * .5f * saw(3 * x + .3f) + t * t * t * .4f * saw(4 * x + .6f);
            }));
        }
    } else if (name == "Junkyard") { // metallic clang: FM at 3x and 11x, wavefolded harder, ringing at 17x
        for (int f = 0; f < 64; ++f) {
            const float k = float(f) / 63.f;
            frames.push_back(fromFunction([k](float t) {
                const float w = 2 * kPi * t;
                const float y = std::sin(w + k * 6 * std::sin(3 * w) + k * 3 * std::sin(11 * w + 1));
                return foldOf(y * (1 + 3.5f * k) * kPi / 2) * (1 - .4f * k + .4f * k * std::cos(17 * w));
            }));
        }
        frames = evenLevel(frames);
    } else if (name == "Crude Math I") { // a saw quantized into fewer and fewer steps (48 -> 2), then folded over
        for (int f = 0; f < 64; ++f) {
            const float k = float(f) / 63.f;
            const float steps = std::round(48 * std::pow(2.f / 48.f, k));
            frames.push_back(fromFunction([k, steps](float t) {
                const float q = std::floor(t * steps) / steps * 2 - 1;
                return foldOf(q * (1 + 2 * k) * kPi / 2);
            }));
        }
        frames = evenLevel(frames);
    } else if (name == "Crude Math II") { // saw x saw: a second saw synced at 1x -> 8x rings against an octave saw
        for (int f = 0; f < 64; ++f) {
            const float r = 1 + 7 * float(f) / 63.f;
            frames.push_back(fromFunction([r](float t) { return sawOf(2 * t) * sawOf(r * t) + .3f * sawOf(t); }));
        }
        frames = evenLevel(frames);
    } else if (name == "Crude Math III") { // phase warp: a sine chirping through the cycle (t^(1..6), 1x -> 4x), driven
        for (int f = 0; f < 64; ++f) {
            const float k = float(f) / 63.f;
            frames.push_back(fromFunction([k](float t) {
                const float y = std::sin(2 * kPi * (1 + 3 * k) * std::pow(t, 1 + 5 * k));
                return std::tanh((1.5f + 3 * k) * y);
            }));
        }
        frames = evenLevel(frames);
    } else if (name == "Nickel") { // bright, metallic: a resonant peak sweeping from harmonic 3 to 64, odd ones pushed
        for (int f = 0; f < 64; ++f) {
            const float c = 3 * std::pow(64.f / 3.f, float(f) / 63.f);
            Spectrum sp(1025);
            for (int h = 1; h <= 1024; ++h) {
                const float x = (float(h) - c) / (.15f * c + 1);
                const float a = (1 / std::pow(float(h), .7f)) * (1 + 6 * std::exp(-x * x)) * (h % 2 ? 1.f : .55f);
                sp[size_t(h)] = std::polar(.5f * a, kPi * float(h * h) / 96.f); // Schroeder phases: the same sound, far less spiky
            }
            frames.push_back(sp);
        }
        frames = evenLevel(frames);
    } else if (name == "Graphite") { // dark, grinding: two saws drifting apart (a moving comb), driven, low-passed
        for (int f = 0; f < 64; ++f) {
            const float k = float(f) / 63.f;
            Spectrum sp = fromFunction([k](float t) { return std::tanh((1.5f + 4 * k) * (sawOf(t) + .8f * sawOf(t + .02f + .46f * k)) * .5f); });
            for (size_t h = 1; h < sp.size(); ++h) sp[h] /= std::sqrt(1 + std::pow(float(h) / 30.f, 2.f));
            frames.push_back(sp);
        }
        frames = evenLevel(frames);
    } else return nullptr;
    return build(name, id, frames);
}

// frame size from a Serum "clm " chunk ("<!>2048 ...")
int clmFrameSize(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    std::vector<char> d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    for (size_t i = 12; i + 8 <= d.size();) {
        uint32_t sz;
        std::memcpy(&sz, &d[i + 4], 4);
        if (std::memcmp(&d[i], "clm ", 4) == 0 && i + 8 + 7 <= d.size() && std::memcmp(&d[i + 8], "<!>", 3) == 0)
            return std::atoi(std::string(&d[i + 11], std::min<size_t>(sz > 3 ? sz - 3 : 0, 8)).c_str());
        i += 8 + sz + (sz & 1);
    }
    return 0;
}

// No "clm " chunk: Serum / Vital tables use 2048-sample frames, WaveEdit banks (E352 and the
// WaveEdit Online library) are 64 frames of 256 = 16384 samples. Other sizes: each frame is one
// cycle, so with the right size the last sample of every frame runs back into its first.
int guessFrameSize(const SampleData& s)
{
    const size_t ch = size_t(std::max(1, s.channels)), len = s.frames;
    auto at = [&](size_t i) { return s.data[i * ch]; };
    if (len < 512 || len % 256) return 2048;
    if (len == 64 * 256) return 256; // the WaveEdit bank size (Serum / Vital write a "clm " chunk)
    double step = 0; // the typical sample-to-sample change
    for (size_t i = 1; i < len; ++i) step += std::fabs(at(i) - at(i - 1));
    step /= double(len - 1);
    auto wrapError = [&](size_t n) { // mean jump from each frame's end back to its start
        double e = 0;
        const size_t frames = len / n;
        for (size_t f = 0; f < frames; ++f) e += std::fabs(at(f * n + n - 1) - at(f * n));
        return e / double(frames);
    };
    const double e256 = wrapError(256);
    if (len % 2048 != 0) return e256 < 4 * step + 1e-6 ? 256 : 2048;
    const double e2048 = wrapError(2048);
    return e256 < 4 * step + 1e-6 && e256 < e2048 ? 256 : 2048;
}

std::shared_ptr<Wavetable> loadFile(const std::string& path, std::string& error)
{
    auto s = LoadWav(path, error);
    if (!s) return nullptr;
    int n = clmFrameSize(path);
    if (n < 16 || n > 16384 || (n & (n - 1))) n = guessFrameSize(*s);
    if (s->frames < size_t(n)) { // shorter than one frame: the whole file is one cycle
        n = 1;
        while (size_t(n * 2) <= s->frames) n *= 2;
        if (n < 16) { error = "too short for a wavetable: " + path; return nullptr; }
    }
    const int frames = std::min(int(s->frames / size_t(n)), 256);
    std::vector<float> cycle(static_cast<size_t>(n));
    std::vector<Spectrum> spectra;
    for (int f = 0; f < frames; ++f) {
        for (int i = 0; i < n; ++i) { // mono: the channels averaged
            float v = 0;
            for (int c = 0; c < s->channels; ++c) v += s->data[(size_t(f) * size_t(n) + size_t(i)) * size_t(s->channels) + size_t(c)];
            cycle[size_t(i)] = v / float(s->channels);
        }
        spectra.push_back(analyse(cycle.data(), n));
    }
    return build(s->name, path, spectra);
}

// "drawn:" tables: the start bars morphing into the end bars over 32 frames
std::shared_ptr<Wavetable> makeDrawn(const std::string& id, std::string& error)
{
    std::vector<int> a, b;
    if (!ParseDrawnTableId(id, a, b)) { error = "not a drawn table: " + id; return nullptr; }
    auto spec = [](const std::vector<int>& lv) {
        return fromAmplitudes([&](int h) { return h <= kDrawnHarmonics ? float(lv[size_t(h - 1)]) / 100.f : 0.f; });
    };
    const bool same = a == b;
    return build("Drawn", id, same ? std::vector<Spectrum>{spec(a)} : morph({spec(a), spec(b)}, 32));
}

// "audio:" tables: the sound's period found by autocorrelation, then one cycle at up to 64 points
// along it, each resampled to 2048 samples; no clear pitch: 2048-sample frames one after another
std::shared_ptr<Wavetable> makeFromAudio(const std::string& id, std::string& error)
{
    const std::string path = id.substr(6);
    auto s = LoadWav(path, error);
    if (!s) return nullptr;
    const size_t chs = size_t(std::max(1, s->channels));
    std::vector<float> x(s->frames);
    for (size_t i = 0; i < s->frames; ++i) {
        float v = 0;
        for (size_t c = 0; c < chs; ++c) v += s->data[i * chs + c];
        x[i] = v / float(chs);
    }
    // the sounding part (above -40 dB of the peak)
    float peak = 0;
    for (float v : x) peak = std::max(peak, std::fabs(v));
    if (peak < 1e-6f) { error = "silent: " + path; return nullptr; }
    size_t b0 = 0, b1 = x.size();
    while (b0 < b1 && std::fabs(x[b0]) < peak * .01f) ++b0;
    while (b1 > b0 && std::fabs(x[b1 - 1]) < peak * .01f) --b1;
    const int rate = std::max(8000, s->rate);
    const int minLag = std::max(2, rate / 2000), maxLag = rate / 30;
    // the normalised difference (McLeod): the first strong peak after the lag-0 lobe
    auto period = [&](size_t at, int lo, int hi, float& clarity) -> float {
        const int win = std::min<int>(2 * maxLag, int(b1 - at) - hi);
        clarity = 0;
        if (win < 64) return 0;
        std::vector<float> nsdf(size_t(hi + 2), 0.f);
        for (int lag = lo; lag <= hi + 1; ++lag) {
            double ac = 0, m = 0;
            for (int i = 0; i < win; ++i) {
                const float u = x[at + size_t(i)], w = x[at + size_t(i + lag)];
                ac += u * w;
                m += u * u + w * w;
            }
            nsdf[size_t(lag)] = m > 0 ? float(2 * ac / m) : 0;
        }
        float best = 0;
        for (int lag = lo + 1; lag <= hi; ++lag) best = std::max(best, nsdf[size_t(lag)]);
        for (int lag = lo + 1; lag <= hi; ++lag) {
            const float c = nsdf[size_t(lag)];
            if (c >= .9f * best && c >= nsdf[size_t(lag - 1)] && c >= nsdf[size_t(lag + 1)]) {
                const float l = nsdf[size_t(lag - 1)], r = nsdf[size_t(lag + 1)], den = l - 2 * c + r; // parabolic refinement
                clarity = c;
                return float(lag) + (std::fabs(den) > 1e-9f ? .5f * (l - r) / den : 0.f);
            }
        }
        return 0;
    };
    const std::string name = std::filesystem::path(path).stem().string();
    float clarity = 0;
    const size_t probe = b0 + (b1 - b0) / 4;
    const float p0 = b1 - b0 > size_t(4 * maxLag) ? period(probe, minLag, maxLag, clarity) : 0;
    std::vector<Spectrum> frames;
    constexpr int N = 2048;
    std::vector<float> cyc(N);
    if (p0 > 0 && clarity > .6f) {
        std::vector<std::pair<Spectrum, float>> found; // a cycle and its loudness (pauses and noisy bits are dropped below)
        const int count = int(std::clamp<size_t>((b1 - b0) / size_t(p0 * 2), 1, 64));
        float per = p0;
        for (int f = 0; f < count; ++f) {
            size_t at = b0 + size_t(double(b1 - b0 - size_t(2.5f * p0)) * f / std::max(1, count - 1));
            float cl = 0; // follow the pitch as it drifts
            const float pf = period(at, std::max(minLag, int(per * .8f)), std::min(maxLag, int(per * 1.25f) + 1), cl);
            if (pf > 0 && cl > .5f) per = pf;
            else continue; // no clear pitch here (a pause, a consonant)
            for (size_t k = 0; k < size_t(per) && at + size_t(per) + 2 < b1 && !(x[at] <= 0 && x[at + 1] > 0); ++k) ++at; // to an upward zero crossing
            if (at + size_t(per) + 2 >= x.size()) break;
            double e = 0;
            for (int i = 0; i < N; ++i) {
                const float q = float(at) + per * float(i) / float(N);
                const size_t qi = size_t(q);
                cyc[size_t(i)] = x[qi] + (x[qi + 1] - x[qi]) * (q - float(qi));
                e += double(cyc[size_t(i)]) * cyc[size_t(i)];
            }
            found.emplace_back(analyse(cyc.data(), N), float(std::sqrt(e / N)));
        }
        float loudest = 0;
        for (const auto& f : found) loudest = std::max(loudest, f.second);
        for (auto& f : found)
            if (f.second >= .05f * loudest) frames.push_back(std::move(f.first));
    }
    if (frames.empty()) { // no pitch: the sound in 2048-sample frames, up to 256 of them
        const size_t len = b1 - b0;
        if (len < size_t(N)) { error = "too short for a wavetable: " + path; return nullptr; }
        const int count = int(std::min<size_t>(len / N, 256));
        for (int f = 0; f < count; ++f) {
            std::copy(x.begin() + long(b0 + size_t(f) * N), x.begin() + long(b0 + size_t(f + 1) * N), cyc.begin());
            frames.push_back(analyse(cyc.data(), N));
        }
    }
    return build(name, id, evenLevel(frames));
}

std::mutex cacheMutex;
std::map<std::string, std::weak_ptr<const Wavetable>> cache;

} // namespace

int Wavetable::LevelFor(float maxHarmonics)
{
    int k = 0;
    while (k < kLevels - 1 && float(1024 >> k) > maxHarmonics) ++k;
    return k;
}

std::string WavetableDefaultId() { return "builtin:Basic shapes"; }

std::vector<WavetableInfo> WavetableList(const std::string& root)
{
    namespace fs = std::filesystem;
    std::vector<WavetableInfo> out;
    for (const std::string& n : builtinNames()) out.push_back({n, "builtin:" + n});
    std::vector<WavetableInfo> files;
    std::error_code ec;
    const fs::path dir = fs::path(root) / "resources" / "wavetables";
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::string ext = it->path().extension().string();
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".wav" || !it->is_regular_file(ec)) continue;
        std::string rel = fs::relative(it->path(), dir, ec).replace_extension().generic_string();
        files.push_back({rel, it->path().string()});
    }
    std::sort(files.begin(), files.end(), [](const WavetableInfo& a, const WavetableInfo& b) { return a.name < b.name; });
    out.insert(out.end(), files.begin(), files.end());
    return out;
}

std::shared_ptr<const Wavetable> WavetableGet(const std::string& root, const std::string& id, std::string& error)
{
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        if (auto it = cache.find(id); it != cache.end())
            if (auto t = it->second.lock()) return t;
    }
    std::shared_ptr<Wavetable> t;
    if (id.rfind("drawn:", 0) == 0) t = makeDrawn(id, error);
    else if (id.rfind("audio:", 0) == 0) t = makeFromAudio(id, error);
    else if (id.rfind("builtin:", 0) == 0) {
        t = makeBuiltin(id.substr(8));
        if (!t) error = "no built-in wavetable '" + id.substr(8) + "'";
    } else {
        std::string path = id;
        if (!std::filesystem::exists(path)) // a song from another machine: try the same name here
            for (const WavetableInfo& w : WavetableList(root))
                if (std::filesystem::path(w.id).filename() == std::filesystem::path(id).filename()) path = w.id;
        t = loadFile(path, error);
    }
    if (!t) return nullptr;
    std::lock_guard<std::mutex> lock(cacheMutex);
    for (auto it = cache.begin(); it != cache.end();) it = it->second.expired() ? cache.erase(it) : std::next(it); // (drawn tables come and go)
    cache[id] = t;
    return t;
}

std::string DrawnTableId(const std::vector<int>& start, const std::vector<int>& end)
{
    std::string s = "drawn:";
    for (int k = 0; k < 2; ++k) {
        const auto& v = k ? end : start;
        if (k) s += '|';
        for (int i = 0; i < kDrawnHarmonics; ++i) s += (i ? "," : "") + std::to_string(i < int(v.size()) ? std::clamp(v[size_t(i)], 0, 100) : 0);
    }
    return s;
}

bool ParseDrawnTableId(const std::string& id, std::vector<int>& start, std::vector<int>& end)
{
    if (id.rfind("drawn:", 0) != 0) return false;
    start.assign(kDrawnHarmonics, 0);
    end.assign(kDrawnHarmonics, 0);
    const size_t bar = id.find('|');
    auto parse = [](const std::string& part, std::vector<int>& v) {
        size_t i = 0, at = 0;
        while (i < v.size() && at <= part.size()) {
            const size_t c = part.find(',', at);
            v[i++] = std::clamp(std::atoi(part.substr(at, c == std::string::npos ? std::string::npos : c - at).c_str()), 0, 100);
            if (c == std::string::npos) break;
            at = c + 1;
        }
    };
    parse(id.substr(6, bar == std::string::npos ? std::string::npos : bar - 6), start);
    if (bar != std::string::npos) parse(id.substr(bar + 1), end);
    else end = start;
    return true;
}

std::string DefaultDrawnTableId()
{
    std::vector<int> a(kDrawnHarmonics), b(kDrawnHarmonics);
    for (int h = 1; h <= kDrawnHarmonics; ++h) {
        a[size_t(h - 1)] = int(std::lround(100.0 / h));
        b[size_t(h - 1)] = h % 2 ? int(std::lround(100.0 / h)) : 0;
    }
    return DrawnTableId(a, b);
}

} // namespace daw
