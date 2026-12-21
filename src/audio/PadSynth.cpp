#include "audio/PadSynth.h"
#include "audio/SpectralFft.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <random>
#include <string>

namespace daw {

namespace {

std::vector<std::string> partialNames(const char* prefix)
{
    std::vector<std::string> v;
    for (int i = 1; i <= PadParams::kPartials; ++i) v.push_back(prefix + std::to_string(i));
    return v;
}

constexpr int kFirstKey = 12; // the loops' notes: C0, C1 .. C8 (MIDI 12, 24 .. 108)

} // namespace

const std::vector<ParamInfo>& PadParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<std::string> names = partialNames("Partial "), namesB = partialNames("B partial ");
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v;
        for (int i = 0; i < kPartials; ++i) v.push_back({names[size_t(i)].c_str(), K::Linear, 0, 100, 100.f / float(i + 1), "%"}); // a saw
        v.push_back({"Width", K::Log, 1, 400, 40, "ct"});
        v.push_back({"Width scale", K::Linear, 0, 200, 100, "%"});
        v.push_back({"Profile", K::Choice, 0, 2, 0, "", {"Gauss", "Flat", "Twin"}});
        v.push_back({"Stretch", K::Linear, -100, 100, 0, "%"});
        v.push_back({"Brightness", K::Linear, -100, 100, 0, "%"});
        v.push_back({"Odd / even", K::Linear, -100, 100, 0, "%"});
        v.push_back({"Stereo", K::Linear, 0, 100, 100, "%"});
        v.push_back({"Length", K::Choice, 0, 2, 1, "", {"Short", "Medium", "Long"}});
        v.push_back({"Attack", K::Log, 1, 10000, 400, "ms"});
        v.push_back({"Decay", K::Log, 5, 10000, 1000, "ms"});
        v.push_back({"Sustain", K::Linear, 0, 100, 100, "%"});
        v.push_back({"Release", K::Log, 5, 10000, 1200, "ms"});
        v.push_back({"Velocity", K::Linear, 0, 100, 40, "%"});
        v.push_back({"Volume", K::Linear, -24, 6, -6, "dB"});
        v.push_back({"Morph", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Morph env", K::Linear, -100, 100, 0, "%"});
        v.push_back({"Morph time", K::Log, 5, 20000, 3000, "ms"});
        for (int i = 0; i < kPartials; ++i) v.push_back({namesB[size_t(i)].c_str(), K::Linear, 0, 100, i % 2 ? 0.f : 100.f / float(i + 1), "%"}); // a square
        return v;
    }();
    return ps;
}

void PadParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice) v = std::round(v);
    const bool usedB = UsesB();
    if (p_[i].exchange(v, std::memory_order_relaxed) != v && (IsSound(i) || UsesB() != usedB)) rev_.fetch_add(1, std::memory_order_relaxed);
}

void PadParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
    rev_.fetch_add(1, std::memory_order_relaxed);
}

void PadParams::SetShape(const char* name, bool b)
{
    const int first = b ? kB1 : kH1;
    const std::string s = name;
    for (int i = 0; i < kPartials; ++i) {
        const int n = i + 1;
        float v = 0;
        if (s == "sine") v = n == 1 ? 100.f : 0.f;
        else if (s == "saw") v = 100.f / float(n);
        else if (s == "square") v = n % 2 ? 100.f / float(n) : 0.f;
        else if (s == "organ") v = (n == 1 || n == 2 || n == 3 || n == 4 || n == 6 || n == 8) ? 80.f : 0.f;
        else if (s == "choir") { // a vowel ("ah" on a low note): bumps around partials 3-4 and 8-9
            const float f1 = std::exp(-std::pow((float(n) - 3.5f) / 1.3f, 2.f)), f2 = std::exp(-std::pow((float(n) - 8.5f) / 1.8f, 2.f));
            v = std::min(100.f, 30.f / float(n) + 100.f * f1 + 55.f * f2);
        } else if (s == "glass") v = (n == 1 ? 100.f : n == 3 ? 55.f : n == 5 ? 40.f : n == 8 ? 30.f : n == 12 ? 20.f : n == 16 ? 12.f : 0.f);
        else if (s == "clear") v = 0;
        else return;
        Set(first + i, std::round(v));
    }
}

PadSynth::~PadSynth()
{
    if (thread_.joinable()) {
        { std::lock_guard<std::mutex> lock(mutex_); quit_ = true; }
        wake_.notify_all();
        thread_.join();
    }
    delete cur_;
    delete pending_.exchange(nullptr);
    delete retired_.exchange(nullptr);
}

void PadSynth::Start(int rate)
{
    rate_ = rate;
    if (!thread_.joinable()) thread_ = std::thread([this] { loop(); });
    wake_.notify_all();
}

// The builder: when the sound's parameters or the rate change, new loops (the old ones play meanwhile).
void PadSynth::loop()
{
    uint32_t built = 0;
    int builtRate = 0;
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait_for(lock, std::chrono::milliseconds(40));
            if (quit_) return;
        }
        delete retired_.exchange(nullptr);
        if (!params_) continue;
        const int rate = rate_.load();
        const uint32_t rev = params_->Revision();
        if (rate <= 0 || (rev == built && rate == builtRate)) continue;
        busy_ = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(30)); // a slider being dragged: settle first
        const uint32_t rev2 = params_->Revision();
        Tables* t = build(*params_, rate, rev2);
        delete pending_.exchange(t); // one the audio thread had not taken yet: never played
        built = rev2;
        builtRate = rate;
        busy_ = false;
    }
}

PadSynth::Tables* PadSynth::build(const PadParams& p, int rate, uint32_t rev) const
{
    constexpr int N = PadParams::kPartials;
    const int len = int(p.Get(PadParams::kLength));
    const int n = rate <= 50000 ? (1 << (16 + len)) : (1 << (17 + len)); // ~1.4 / 2.7 / 5.5 s
    const int sets = p.UsesB() ? 2 : 1;
    auto* t = new Tables;
    t->rate = rate;
    t->n = n;
    t->sets = sets;
    t->rev = rev;
    t->data.assign(size_t(sets) * PadSynth::kTables * 2 * size_t(n), 0.f);

    // the partials: levels (Brightness, Odd / even) and frequency ratios (Stretch), as in Additive
    const float stretch = p.Get(PadParams::kStretch) / 100.f, bright = p.Get(PadParams::kBright) / 100.f;
    const float oddEven = p.Get(PadParams::kOddEven) / 100.f;
    const float widthCt = p.Get(PadParams::kWidth), scale = p.Get(PadParams::kWidthScale) / 100.f;
    const int profile = int(p.Get(PadParams::kProfile));
    const float stereo = p.Get(PadParams::kStereo) / 100.f;
    float level[2][N], ratio[N];
    for (int i = 0; i < N; ++i) {
        const float h = float(i + 1);
        float a = std::pow(h, bright);
        if (i > 0) a *= (i + 1) % 2 == 0 ? 1.f - std::max(0.f, -oddEven) : 1.f - std::max(0.f, oddEven);
        level[0][i] = p.Get(PadParams::kH1 + i) / 100.f * a;
        level[1][i] = p.Get(PadParams::kB1 + i) / 100.f * a;
        ratio[i] = std::pow(h, 1.f + .12f * stretch);
    }

    SpectralFft fft;
    fft.Init(n);
    std::vector<float> amps[2] = {std::vector<float>(size_t(n / 2)), std::vector<float>(size_t(n / 2))}, shape;
    std::vector<std::complex<float>> buf(static_cast<size_t>(n));
    std::mt19937 rng(1234567u);
    std::uniform_real_distribution<float> uni(0.f, 1.f);
    const float binHz = float(rate) / float(n);
    float norm[2] = {0, 0};
    double cross = 0, powA = 0, powB = 0; // A and B alike: from C3's spectra
    for (int tb = 0; tb < PadSynth::kTables; ++tb) {
        // the loop's note; its partials kept below the Nyquist limit when played half an octave up
        const float f0 = 440.f * std::exp2((float(kFirstKey + 12 * tb) - 69.f) / 12.f);
        const float top = .45f * float(rate) / 1.4142f;
        for (int set = 0; set < sets; ++set) {
        std::vector<float>& amp = amps[set];
        std::fill(amp.begin(), amp.end(), 0.f);
        for (int i = 0; i < N; ++i) {
            const float f = f0 * ratio[i];
            if (level[set][i] <= 0 || f >= top) continue;
            // the band: Width cents at the first partial, times (partial number)^(scale - 1) in cents
            const float bwCt = widthCt * std::pow(float(i + 1), scale - 1.f);
            const float bw = std::max(binHz * .5f, (std::exp2(bwCt / 1200.f) - 1.f) * f);
            const float lo = f - 3 * bw, hi = f + 3 * bw;
            const int k0 = std::max(1, int(lo / binHz)), k1 = std::min(n / 2 - 1, int(hi / binHz) + 1);
            const float fade = std::clamp((top - f) / (.15f * top), 0.f, 1.f);
            // the band's shape over the bins, then scaled to the partial's power (a narrow band between
            // two bins is as loud as one on a bin)
            shape.clear();
            float pw = 0;
            for (int k = k0; k <= k1; ++k) {
                const float x = (float(k) * binHz - f) / bw;
                float g;
                if (profile == 1) g = std::fabs(x) <= .5f ? 1.f : std::exp(-std::pow((std::fabs(x) - .5f) * 8.f, 2.f)); // flat, soft edges
                else if (profile == 2) g = std::exp(-std::pow((x - .5f) * 4.f, 2.f)) + std::exp(-std::pow((x + .5f) * 4.f, 2.f)); // twin peaks
                else g = std::exp(-x * x * 2.f);                                                                     // gauss
                shape.push_back(g);
                pw += g * g;
            }
            if (pw <= 0) continue;
            const float sc = level[set][i] * fade / std::sqrt(pw);
            for (int k = k0; k <= k1; ++k) amp[size_t(k)] += sc * shape[size_t(k - k0)];
        }
        }
        // random phases (left; right: Stereo of the way to other random phases; A and B the same ones),
        // one inverse FFT each
        std::vector<float> phL(size_t(n / 2)), phR(size_t(n / 2));
        for (int k = 0; k < n / 2; ++k) {
            phL[size_t(k)] = uni(rng) * 6.2831853f;
            phR[size_t(k)] = phL[size_t(k)] + stereo * uni(rng) * 6.2831853f;
        }
        for (int set = 0; set < sets; ++set)
            for (int c = 0; c < 2; ++c) {
                const std::vector<float>& amp = amps[set];
                std::fill(buf.begin(), buf.end(), std::complex<float>(0, 0));
                const auto& ph = c ? phR : phL;
                for (int k = 1; k < n / 2; ++k)
                    if (amp[size_t(k)] > 0) buf[size_t(k)] = std::polar(amp[size_t(k)], ph[size_t(k)]);
                fft.Run(buf.data(), true);
                float* d = const_cast<float*>(t->Get(set, tb, c));
                for (int s = 0; s < n; ++s) d[s] = buf[size_t(s)].real();
            }
        if (tb == 3) { // the loudness from C3's loop (all partials in): every loop of the set scaled by it
            for (int set = 0; set < sets; ++set) {
                double sum = 0;
                const float* d = t->Get(set, tb, 0);
                for (int s = 0; s < n; ++s) sum += double(d[s]) * d[s];
                norm[set] = float(std::sqrt(sum / n));
            }
            if (sets == 2)
                for (int k = 1; k < n / 2; ++k) {
                    cross += double(amps[0][size_t(k)]) * amps[1][size_t(k)];
                    powA += double(amps[0][size_t(k)]) * amps[0][size_t(k)];
                    powB += double(amps[1][size_t(k)]) * amps[1][size_t(k)];
                }
        }
    }
    for (int set = 0; set < sets; ++set) {
        const float g = norm[set] > 0 ? .25f / norm[set] : 0.f;
        float* d = const_cast<float*>(t->Get(set, 0, 0));
        for (size_t k = 0; k < size_t(PadSynth::kTables) * 2 * size_t(n); ++k) d[k] *= g;
    }
    t->corr = powA > 0 && powB > 0 ? float(cross / std::sqrt(powA * powB)) : 0.f;
    return t;
}

void PadSynth::NoteOn(int key, float velocity)
{
    if (!params_) return;
    Voice* v = nullptr;
    for (Voice& x : voices_)
        if (x.stage && x.key == key) { v = &x; break; }
    if (!v)
        for (Voice& x : voices_)
            if (!x.stage) { v = &x; break; }
    if (!v) {
        for (Voice& x : voices_)
            if (x.stage == 3 && (!v || x.age < v->age)) v = &x;
        if (!v) v = &*std::min_element(std::begin(voices_), std::end(voices_), [](const Voice& a, const Voice& b) { return a.age < b.age; });
    }
    if (!v->stage) { // a fresh voice: from a random point of the loop (every note sounds a little different)
        seed_ = seed_ * 1664525u + 1013904223u;
        v->pos = double(seed_ >> 8) / double(1u << 24) * double(cur_ ? cur_->n : 65536);
        v->env = 0;
    }
    v->morphT = 0;
    v->key = key;
    v->vel = std::clamp(velocity, 0.f, 1.f);
    v->held = true;
    v->stage = 1;
    v->age = ++counter_;
}

void PadSynth::NoteOff(int key)
{
    for (Voice& v : voices_)
        if (v.stage && v.held && v.key == key) { v.held = false; v.stage = 3; }
}

void PadSynth::ReleaseAll()
{
    for (Voice& v : voices_)
        if (v.stage) { v.held = false; v.stage = 3; }
}

void PadSynth::Kill()
{
    for (Voice& v : voices_) v.stage = 0;
}

int PadSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.stage != 0;
    return n;
}

void PadSynth::Render(float* out, int frames, int rate, bool offline)
{
    if (!params_) return;
    const PadParams& p = *params_;
    if (rate != rate_.load()) rate_ = rate; // the builder looks every 40 ms
    if (offline) // an export: the loops of these settings first
        for (int w = 0; w < 400; ++w) {
            Tables* t = pending_.load();
            const bool fresh = (cur_ && cur_->rev == p.Revision() && cur_->rate == rate) || (t && t->rev == p.Revision() && t->rate == rate);
            if (fresh && !busy_.load()) break;
            wake_.notify_all();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    if (!retired_.load())
        if (Tables* t = pending_.exchange(nullptr)) { retired_.store(cur_); cur_ = t; }
    const Tables* T = cur_;
    if (!T || T->rate <= 0) return;

    const float sr = float(rate);
    const float norm = std::pow(10.f, p.Get(PadParams::kVolume) / 20.f);
    const float att = 1.f / std::max(1.f, p.Get(PadParams::kAttack) / 1000.f * sr);
    const float dec = 1.f - std::exp(-1.f / std::max(1.f, p.Get(PadParams::kDecay) / 1000.f * sr / 4.f));
    const float sus = p.Get(PadParams::kSustain) / 100.f;
    const float rel = 1.f - std::exp(-1.f / std::max(1.f, p.Get(PadParams::kRelease) / 1000.f * sr / 4.f));
    const float velS = p.Get(PadParams::kVelocity) / 100.f;
    const float morph = p.Get(PadParams::kMorph) / 100.f, morphEnv = p.Get(PadParams::kMorphEnv) / 100.f;
    const float morphStep = float(frames) / std::max(1.f, p.Get(PadParams::kMorphTime) / 1000.f * sr);
    const float corr = T->corr;
    // A's and B's weights at Morph position m: the blend kept as loud as A or B alone
    const auto weights = [&](float m, float& wa, float& wb) {
        if (T->sets < 2) m = 0;
        const float pw = (1 - m) * (1 - m) + m * m + 2 * m * (1 - m) * corr;
        const float k = 1.f / std::sqrt(std::max(.25f, pw));
        wa = (1 - m) * k;
        wb = m * k;
    };
    const double n = double(T->n);
    const int mask = T->n - 1;
    for (Voice& v : voices_) {
        if (!v.stage) continue;
        const float key = float(v.key) + bend_;
        const int tb = std::clamp(int(std::floor((key - float(kFirstKey) + 6.f) / 12.f)), 0, kTables - 1);
        const double step = std::exp2(double(key - float(kFirstKey + 12 * tb)) / 12.0) * double(T->rate) / double(rate);
        const float* L = T->Get(0, tb, 0);
        const float* R = T->Get(0, tb, 1);
        const float* LB = T->sets > 1 ? T->Get(1, tb, 0) : L;
        const float* RB = T->sets > 1 ? T->Get(1, tb, 1) : R;
        const float g0 = (1 - velS + velS * v.vel) * norm;
        // Morph: where this voice is at the block's start and end (glided in between)
        const float t1 = std::min(1.f, v.morphT + morphStep);
        float wa, wb, wa1, wb1;
        weights(std::clamp(morph + morphEnv * v.morphT, 0.f, 1.f), wa, wb);
        weights(std::clamp(morph + morphEnv * t1, 0.f, 1.f), wa1, wb1);
        v.morphT = t1;
        const bool useB = wb > 0 || wb1 > 0;
        const float dwa = (wa1 - wa) / float(std::max(1, frames)), dwb = (wb1 - wb) / float(std::max(1, frames));
        if (v.pos >= n) v.pos = std::fmod(v.pos, n);
        for (int s = 0; s < frames; ++s) {
            switch (v.stage) {
            case 1: v.env += att; if (v.env >= 1) { v.env = 1; v.stage = 2; } break;
            case 2: v.env += (sus - v.env) * dec; break;
            case 3: v.env -= v.env * rel; if (v.env < 1e-4f) v.stage = 0; break;
            }
            // cubic (Catmull-Rom) read of the loop
            const int i = int(v.pos);
            const float fr = float(v.pos - double(i));
            const int i0 = (i - 1) & mask, i1 = i & mask, i2 = (i + 1) & mask, i3 = (i + 2) & mask;
            auto cub = [fr](float a, float b, float c, float d) {
                return b + .5f * fr * (c - a + fr * (2 * a - 5 * b + 4 * c - d + fr * (3 * (b - c) + d - a)));
            };
            const float gl = v.env * g0;
            float l = cub(L[i0], L[i1], L[i2], L[i3]) * wa, r = cub(R[i0], R[i1], R[i2], R[i3]) * wa;
            if (useB) {
                l += cub(LB[i0], LB[i1], LB[i2], LB[i3]) * wb;
                r += cub(RB[i0], RB[i1], RB[i2], RB[i3]) * wb;
            }
            wa += dwa;
            wb += dwb;
            out[2 * s] += l * gl;
            out[2 * s + 1] += r * gl;
            v.pos += step;
            if (v.pos >= n) v.pos -= n;
            if (!v.stage) break;
        }
    }
}

} // namespace daw
