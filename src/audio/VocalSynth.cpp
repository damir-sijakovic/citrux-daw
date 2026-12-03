#include "audio/VocalSynth.h"
#include "audio/MbrolaGlue.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace daw {

namespace {

constexpr int kMaxBuf = 48000 * 3; // 3 s at up to 48 kHz
constexpr float kVowelMs = 1200;   // the vowel as synthesized (it loops while held)

// a phoneme class: the names voices use for it (SAMPA spellings differ), the first known wins
enum PClass { kA, kU, kI, kO, kE, kSchwa, kClasses };
const std::vector<std::vector<const char*>> kClassNames = {
    {"A:", "A", "a:", "a", "{"}, {"u:", "u", "U"}, {"i:", "i", "I"}, {"o:", "@U", "oU", "O:", "O", "o"}, {"e:", "E", "e", "EI", "{"}, {"@", "V", "6", "3:"}};

struct Sound {
    const char* name;
    const char* onset; // a consonant before it (nullptr: none)
    int pre;           // a vowel class sung briefly first (-1: none)
    int vowel;         // the vowel class (-1: `hum` instead)
    const char* hum;   // a sustained consonant instead of a vowel (m, n)
    const char* coda;  // a consonant at the end (nullptr: none)
};
const Sound kSounds[] = {
    {"Random syllables", nullptr, -1, kA, nullptr, nullptr}, // (each note: a random onset and vowel)
    {"Aah", nullptr, -1, kA, nullptr, nullptr},
    {"Ooh", nullptr, -1, kU, nullptr, nullptr},
    {"Eeh", nullptr, -1, kI, nullptr, nullptr},
    {"Oh", nullptr, -1, kO, nullptr, nullptr},
    {"Eh", nullptr, -1, kE, nullptr, nullptr},
    {"Uh", nullptr, -1, kSchwa, nullptr, nullptr},
    {"Mmm (hum)", nullptr, -1, -1, "m", nullptr},
    {"Nnn (hum)", nullptr, -1, -1, "n", nullptr},
    {"La", "l", -1, kA, nullptr, nullptr},
    {"Loo", "l", -1, kU, nullptr, nullptr},
    {"Da", "d", -1, kA, nullptr, nullptr},
    {"Doo", "d", -1, kU, nullptr, nullptr},
    {"Ba", "b", -1, kA, nullptr, nullptr},
    {"Ma", "m", -1, kA, nullptr, nullptr},
    {"Wah", "w", -1, kA, nullptr, nullptr},
    {"Ya", "j", -1, kA, nullptr, nullptr},
    {"Ha (breathy)", "h", -1, kA, nullptr, nullptr},
    {"Ahm", nullptr, -1, kA, nullptr, "m"},
    {"Ooh-Aah", nullptr, kU, kA, nullptr, nullptr},
    {"Doo-wah", "d", kU, kA, nullptr, nullptr},
};
constexpr int kNumSounds = int(sizeof kSounds / sizeof kSounds[0]);
const char* const kRandomOnsets[] = {"l", "d", "b", "m", "n", "w", "j", "h", "t", "k", "p", "g", "s", "f", "v", "z", "r", "D", "T", "S", "dZ", "tS"};

std::vector<const char*> soundNames()
{
    std::vector<const char*> v;
    for (const Sound& s : kSounds) v.push_back(s.name);
    return v;
}

float msOf(const char* ph) // a consonant's length
{
    if (!ph) return 0;
    if (!std::strcmp(ph, "s") || !std::strcmp(ph, "S") || !std::strcmp(ph, "f") || !std::strcmp(ph, "h")) return 95;
    return 70;
}
} // namespace

const std::vector<ParamInfo>& VocalParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Sound", K::Choice, 0, float(kNumSounds - 1), 1, "", soundNames()},
        {"Formant", K::Linear, -12, 12, 0, "st"},
        {"Vibrato", K::Linear, 0, 100, 25, "ct"},
        {"Vibrato rate", K::Linear, 1, 10, 5.2f, "Hz"},
        {"Vibrato delay", K::Linear, 0, 1000, 300, "ms"},
        {"Drift", K::Linear, 0, 50, 8, "ct"},
        {"Attack", K::Log, 1, 1000, 25, "ms"},
        {"Release", K::Log, 10, 3000, 250, "ms"},
        {"Poly", K::Toggle, 0, 1, 1},
        {"Volume", K::Linear, 0, 150, 100, "%"},
    };
    return ps;
}

void VocalParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

void VocalParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

VocalSynth::VocalSynth()
{
    for (Voice& v : voices_) v.buf.assign(kMaxBuf, 0.f);
    queue_.reserve(64);
    scratch_.assign(kMaxBuf, 0);
    thread_ = std::thread([this] { worker(); });
}

VocalSynth::~VocalSynth()
{
    {
        std::lock_guard<std::mutex> lock(m_);
        quit_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    mbv_close(mb_);
}

bool VocalSynth::SetVoice(const std::string& path, std::string& error)
{
    MbVoice* nv = nullptr;
    if (!path.empty()) {
        char err[512] = "";
        nv = mbv_open(path.c_str(), err, sizeof err);
        if (!nv) { error = err; return false; }
    }
    MbVoice* old;
    {
        std::lock_guard<std::mutex> lock(m_); // the worker is not using it meanwhile
        old = mb_;
        mb_ = nv;
        dbRate_ = nv ? mbv_rate(nv) : 16000;
        queue_.clear();
        path_ = path;
    }
    for (Voice& v : voices_) v.state.store(0); // (the audio thread drops them)
    mbv_close(old);
    return true;
}

std::string VocalSynth::VoiceName() const
{
    return path_.empty() ? std::string() : std::filesystem::path(path_).filename().string();
}

std::string VocalSynth::Phonemes() const
{
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(m_));
    if (!mb_) return {};
    char b[2048];
    mbv_phonemes(mb_, b, sizeof b);
    return b;
}

void VocalSynth::worker()
{
    std::unique_lock<std::mutex> lock(m_);
    while (true) {
        cv_.wait(lock, [this] { return quit_ || !queue_.empty(); });
        if (quit_) return;
        const Job j = queue_.front();
        queue_.erase(queue_.begin());
        if (j.voice < 0 || j.voice >= kVoices) continue;
        Voice& v = voices_[j.voice];
        if (v.gen.load() != j.gen || !mb_) continue; // stolen meanwhile / no voice
        synthesize(v, j);
    }
}

// m_ held (the worker): the note's sound into v.buf, its loop and release points
void VocalSynth::synthesize(Voice& v, const Job& j)
{
    auto pick = [&](int cls) -> const char* {
        if (cls < 0 || cls >= kClasses) return nullptr;
        for (const char* n : kClassNames[size_t(cls)])
            if (mbv_has(mb_, n)) return n;
        return nullptr;
    };
    auto known = [&](const char* ph) { return ph && mbv_has(mb_, ph) ? ph : nullptr; };
    const Sound& s = kSounds[std::clamp(j.sound, 0, kNumSounds - 1)];
    const char* onset = known(s.onset);
    const char* pre = pick(s.pre);
    const char* vowel = s.vowel >= 0 ? pick(s.vowel) : known(s.hum);
    const char* coda = known(s.coda);
    if (j.sound == VocalParams::kRandomSound) { // a random syllable: onset (sometimes none) and vowel
        uint32_t r = j.seed;
        auto rnd = [&](int n) { r = r * 1664525u + 1013904223u; return int((r >> 8) % uint32_t(n)); };
        onset = rnd(5) == 0 ? nullptr : known(kRandomOnsets[rnd(int(sizeof kRandomOnsets / sizeof kRandomOnsets[0]))]);
        vowel = pick(rnd(kClasses));
        coda = nullptr;
    }
    if (!vowel) vowel = pick(kSchwa);
    if (!vowel) vowel = pick(kA);
    if (!vowel) { v.state.store(0); return; } // a voice without vowels?
    const char* names[8];
    float lens[8];
    int n = 0;
    names[n] = "_"; lens[n++] = 40;
    if (onset) { names[n] = onset; lens[n++] = msOf(onset); }
    if (pre) { names[n] = pre; lens[n++] = 200; }
    const int vowelIndex = n;
    names[n] = vowel; lens[n++] = kVowelMs;
    if (coda) { names[n] = coda; lens[n++] = 90; }
    // where the vowel is in the output (the first phoneme's first half is not synthesized)
    float startMs = -lens[0] / 2;
    for (int i = 0; i < vowelIndex; ++i) startMs += lens[i];
    const int got = mbv_synth(mb_, names, lens, n, j.f0, scratch_.data(), std::min(kMaxBuf, int(scratch_.size())));
    if (got <= 0) { v.state.store(0); return; }
    for (int i = 0; i < got; ++i) v.buf[size_t(i)] = scratch_[size_t(i)] / 32768.f;
    const float r = float(dbRate_) / 1000.f;
    v.len = got;
    v.period = float(dbRate_) / j.f0;
    { // the period as sung (autocorrelation in the vowel's middle, near the one asked for)
        const int a = int((startMs + 400) * r), w = int(std::min(4.f * v.period + 64, 2048.f));
        const int lo = int(v.period * .9f), hi = int(v.period * 1.1f) + 1;
        if (a > 0 && a + w + hi < got) {
            float best = -1e30f;
            int bt = 0;
            std::vector<float> c(size_t(hi + 2), 0.f);
            for (int t = std::max(2, lo - 1); t <= hi + 1; ++t) {
                double sum = 0;
                for (int i = 0; i < w; ++i) sum += double(v.buf[size_t(a + i)]) * v.buf[size_t(a + i + t)];
                c[size_t(t)] = float(sum);
            }
            for (int t = std::max(3, lo); t <= hi; ++t)
                if (c[size_t(t)] > best) { best = c[size_t(t)]; bt = t; }
            if (bt > 0) {
                const float y0 = c[size_t(bt - 1)], y1 = c[size_t(bt)], y2 = c[size_t(bt + 1)];
                const float den = y0 - 2 * y1 + y2;
                v.period = float(bt) + (std::fabs(den) > 1e-12f ? .5f * (y0 - y2) / den : 0.f);
            }
        }
    }
    const float vs = startMs * r, ve = (startMs + kVowelMs) * r;
    v.vowelA = int(vs + 300 * r);                       // the loop: the steady middle of the vowel
    v.loopLen = std::max(1.0, double(std::round(600 * r / v.period))) * v.period; // whole periods: no click
    v.tailAt = int(ve - 110 * r);                       // a release goes on from here
    if (v.vowelA + v.loopLen > v.tailAt) v.loopLen = std::max(1.0, double(std::floor((v.tailAt - v.vowelA) / v.period))) * v.period;
    v.vowelB = int(v.vowelA + v.loopLen);
    v.synthF0 = float(dbRate_) / v.period; // as measured: the playback rate tunes from this
    v.pos = std::max(0.f, (lens[0] / 2 - 5) * r); // the silence before the sound is skipped (the note starts at once)
    if (v.gen.load() == j.gen) v.state.store(2, std::memory_order_release);
}

void VocalSynth::NoteOn(int key, float velocity)
{
    if (!params_) return;
    const bool poly = params_->Get(VocalParams::kPoly) >= .5f;
    if (!poly) for (Voice& v : voices_) if (v.state.load() && v.held) { v.held = false; v.released = true; }
    // a free voice, else the oldest
    Voice* pick = nullptr;
    int index = 0;
    for (int i = 0; i < kVoices; ++i)
        if (voices_[i].state.load() == 0) { pick = &voices_[i]; index = i; break; }
    if (!pick) {
        index = 0;
        for (int i = 1; i < kVoices; ++i)
            if (voices_[i].order < voices_[index].order) index = i;
        pick = &voices_[index];
    }
    Voice& v = *pick;
    v.state.store(1);
    const uint32_t gen = v.gen.load() + 1;
    v.gen.store(gen);
    v.key = key;
    v.vel = velocity;
    v.held = true;
    v.released = false;
    v.pos = 0;
    v.xf = 0;
    v.env = 0;
    v.relEnv = 1;
    v.age = 0;
    v.order = ++counter_;
    v.hz = 440.f * std::exp2((key - 69) / 12.f);
    const float fr = std::exp2(params_->Get(VocalParams::kFormant) / 12.f);
    const float f0 = std::clamp(v.hz / fr, 55.f, 600.f); // what MBROLA sings (the playback rate does the rest)
    seed_ = seed_ * 1664525u + 1013904223u;
    const Job j{index, gen, f0, int(params_->Get(VocalParams::kSound)), seed_};
    if (m_.try_lock()) { // the worker may be synthesizing: then the note waits a block (Render retries)
        if (queue_.size() < queue_.capacity()) queue_.push_back(j);
        m_.unlock();
        cv_.notify_one();
    } else if (pendingN_ < kVoices) pending_[pendingN_++] = j;
}

void VocalSynth::NoteOff(int key)
{
    for (Voice& v : voices_)
        if (v.state.load() && v.held && v.key == key) { v.held = false; v.released = true; }
}

void VocalSynth::ReleaseAll()
{
    for (Voice& v : voices_)
        if (v.state.load() && v.held) { v.held = false; v.released = true; }
}

void VocalSynth::Kill()
{
    for (Voice& v : voices_) { v.state.store(0); v.gen.fetch_add(1); }
    pendingN_ = 0;
}

int VocalSynth::Active() const
{
    int n = pendingN_;
    for (const Voice& v : voices_) n += v.state.load() != 0;
    return n;
}

void VocalSynth::Render(float* out, int frames, int rate, bool offline)
{
    if (!params_) return;
    if (offline) { // an export: every note on time (no device waits, so the worker may take its time)
        if (pendingN_ > 0) {
            std::lock_guard<std::mutex> lock(m_);
            for (int i = 0; i < pendingN_; ++i)
                if (queue_.size() < queue_.capacity()) queue_.push_back(pending_[i]);
            pendingN_ = 0;
            cv_.notify_one();
        }
        for (int spin = 0; spin < 4000; ++spin) { // at most ~0.2 s
            bool waiting = false;
            for (const Voice& v : voices_) waiting |= v.state.load(std::memory_order_acquire) == 1;
            if (!waiting) break;
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
    }
    if (pendingN_ > 0 && m_.try_lock()) { // notes that could not be queued last time
        for (int i = 0; i < pendingN_; ++i)
            if (queue_.size() < queue_.capacity()) queue_.push_back(pending_[i]);
        pendingN_ = 0;
        m_.unlock();
        cv_.notify_one();
    }
    const float sr = float(rate);
    const float vibDepth = params_->Get(VocalParams::kVibDepth) / 100.f; // semitones
    const float vibRate = params_->Get(VocalParams::kVibRate);
    const float vibDelay = params_->Get(VocalParams::kVibDelay) / 1000.f;
    const float driftAmt = params_->Get(VocalParams::kDrift) / 100.f;
    const float attack = params_->Get(VocalParams::kAttack) / 1000.f;
    const float release = params_->Get(VocalParams::kRelease) / 1000.f;
    const float vol = params_->Get(VocalParams::kVolume) / 100.f * 1.6f;
    // slow random drift (the whole channel, like a singer's pitch wandering)
    driftClock_ += frames / sr;
    if (driftClock_ > .35) {
        driftClock_ = 0;
        seed_ = seed_ * 1664525u + 1013904223u;
        driftTarget_ = (float(seed_ >> 8) / 16777216.f * 2 - 1) * driftAmt;
    }
    drift_ += (driftTarget_ - drift_) * std::min(1.f, frames / sr * 3);
    const float dbRate = float(dbRate_);
    for (Voice& v : voices_) {
        if (v.state.load(std::memory_order_acquire) != 2) continue;
        const float* b = v.buf.data();
        // vibrato for this block (after its delay, fading in)
        const float vibIn = std::clamp(float(v.age - vibDelay) / .4f, 0.f, 1.f);
        const float vib = vibDepth * vibIn * std::sin(float(6.2831853 * vibRate * v.age));
        const double step = dbRate / sr * (v.hz / v.synthF0) * std::exp2((bend_ + vib + drift_) / 12.0);
        const float aStep = 1.f / std::max(1.f, attack * sr), rStep = 1.f / std::max(1.f, release * sr);
        for (int i = 0; i < frames; ++i) {
            auto jump = [&](double delta) { // a crossfade from where it was (10 ms) hides the seam
                v.pos += delta;
                v.xfOfs = -delta;
                v.xfLen = v.xf = std::max(1, int(.01f * sr));
            };
            if (v.released && v.pos >= v.vowelA - v.period && v.pos < v.tailAt) { // a release: on to the ending, in step with the period
                jump(std::ceil((v.tailAt - v.pos) / v.period) * v.period);
                v.released = false;
            }
            if (v.held && v.pos >= v.vowelA + v.loopLen) jump(-v.loopLen); // held: the vowel loops (whole periods)
            auto at = [&](double p) {
                const int i0 = std::clamp(int(p), 0, v.len - 2);
                const float fr = float(p - i0);
                return b[i0] + (b[i0 + 1] - b[i0]) * fr;
            };
            if (int(v.pos) + 1 >= v.len) { v.state.store(0); break; }
            float x = at(v.pos);
            if (v.xf > 0) {
                const float w = float(v.xf) / float(v.xfLen); // the old place fades out
                x = x * (1 - w) + at(v.pos + v.xfOfs) * w;
                --v.xf;
            }
            v.env = std::min(1.f, v.env + aStep);
            if (!v.held) v.relEnv = std::max(0.f, v.relEnv - rStep);
            if (v.relEnv <= 0) { v.state.store(0); break; }
            const float y = x * v.env * v.relEnv * v.vel * vol;
            out[2 * i] += y;
            out[2 * i + 1] += y;
            v.pos += step;
        }
        v.age += frames / sr;
    }
}

} // namespace daw
