#include "audio/ChipSynth.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace daw {

namespace {

constexpr double kPi = 3.14159265358979;

// 32 steps of 4 bits: the triangle, the wave shapes (as a wave channel's RAM would hold them)
const uint8_t kTri[32] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
const uint8_t kWaves[ChipParams::kWaves][32] = {
    {0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15},           // saw
    {8, 9, 11, 12, 13, 14, 15, 15, 15, 15, 15, 14, 13, 12, 11, 9, 8, 6, 4, 3, 2, 1, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6},        // sine
    {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},     // square
    {8, 13, 15, 13, 9, 7, 9, 12, 13, 11, 7, 4, 5, 8, 9, 7, 8, 9, 7, 4, 3, 6, 9, 10, 8, 3, 1, 2, 6, 8, 6, 2},             // organ
    {15, 15, 14, 12, 9, 6, 4, 3, 3, 4, 6, 8, 9, 9, 8, 7, 6, 6, 7, 8, 8, 7, 5, 3, 1, 0, 0, 1, 3, 6, 10, 13},              // bass
    {4, 5, 6, 7, 8, 9, 10, 11, 11, 10, 9, 8, 7, 6, 5, 4, 4, 5, 6, 7, 8, 9, 10, 11, 11, 10, 9, 8, 7, 6, 5, 4},            // soft triangle (an octave up, quieter)
    {15, 15, 15, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},                // narrow pulse
    {8, 14, 15, 11, 6, 6, 10, 13, 10, 5, 3, 6, 9, 9, 6, 4, 5, 8, 9, 7, 5, 6, 8, 8, 6, 5, 6, 7, 7, 6, 6, 7},              // vocal-ish
};
const int kChords[10][4] = {{0, 0, 0, 0}, {0, 4, 7, 0}, {0, 3, 7, 0}, {0, 12, 0, 12}, {0, 7, 0, 7}, {0, 4, 7, 11}, {0, 3, 7, 10}, {0, 5, 7, 0}, {0, 3, 6, 0}, {0, 7, 12, 7}};
const int kChordLen[10] = {1, 3, 3, 2, 2, 4, 4, 3, 3, 3};
// the 2A03's noise periods (CPU cycles, NTSC)
const int kNesNoise[16] = {4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068};
// the AY's 16 volume levels (logarithmic)
const float kAyVol[16] = {0, .0137f, .0205f, .0291f, .0423f, .0618f, .0847f, .1369f, .1691f, .2647f, .3527f, .4499f, .5704f, .6873f, .8482f, 1.f};

inline float blep(double t, double dt)
{
    if (t < dt) { const double x = t / dt; return float(x + x - x * x - 1); }
    if (t > 1 - dt) { const double x = (t - 1) / dt; return float(x * x + x + x + 1); }
    return 0;
}

// a stepped table (n steps of 0..15) at phase p, its step edges smoothed (PolyBLEP): -1..1
float stepped(const uint8_t* T, int n, double p, double dt)
{
    const double pos = p * n;
    const int i = int(pos) % n;
    const double fr = pos - std::floor(pos), dts = std::min(dt * n, .5);
    auto v = [](int x) { return float(x) / 7.5f - 1; };
    float y = v(T[i]);
    const int prev = (i + n - 1) % n, next = (i + 1) % n;
    if (fr < dts) y += .5f * (v(T[i]) - v(T[prev])) * blep(fr, dts);
    else if (fr > 1 - dts) y += .5f * (v(T[next]) - v(T[i])) * blep(fr, dts);
    return y;
}

} // namespace

/* ------------------------------------------------------------ parameters */

const std::vector<ParamInfo>& ChipParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        static std::vector<std::string> rates;
        for (int i = 0; i < 16; ++i) rates.push_back(std::to_string(i) + (i == 0 ? " (highest)" : i == 15 ? " (lowest)" : ""));
        std::vector<const char*> rp;
        for (const auto& r : rates) rp.push_back(r.c_str());
        return std::vector<ParamInfo>{
            {"Chip", K::Choice, 0, 3, 0, "", {"2A03", "DMG", "SN76489", "AY-3-8910"}},
            {"Channel", K::Choice, 0, 4, 0, "", {"Pulse", "Triangle", "Wave", "Noise", "Buzzer"}},
            {"Duty", K::Choice, 0, 3, 2, "", {"12.5 %", "25 %", "50 %", "75 %"}},
            {"Wave", K::Choice, 0, kWaves - 1, 0, "", {"Saw", "Sine", "Square", "Organ", "Bass", "Soft triangle", "Narrow pulse", "Vocal"}},
            {"Noise mode", K::Choice, 0, 1, 0, "", {"Long (hiss)", "Short (metallic)"}},
            {"Noise rate", K::Choice, 0, 15, 8, "", rp},
            {"Noise by key", K::Toggle, 0, 1, 1},
            {"Buzzer", K::Choice, 0, 2, 0, "", {"Saw down", "Saw up", "Triangle"}},
            {"Volume", K::Linear, 0, 15, 12, ""},
            {"Attack", K::Linear, 0, 60, 0, "fr"},
            {"Decay", K::Linear, 0, 60, 0, "fr"},
            {"Sustain", K::Linear, 0, 15, 15, ""},
            {"Release", K::Linear, 0, 60, 2, "fr"},
            {"Arpeggio", K::Choice, 0, 9, 0, "", {"Off", "Major", "Minor", "Octave", "Power", "Major 7", "Minor 7", "Sus4", "Diminished", "5th + oct"}},
            {"Arp speed", K::Linear, 1, 8, 1, "fr"},
            {"Sweep", K::Linear, -48, 48, 0, "st"},
            {"Sweep time", K::Linear, 1, 120, 10, "fr"},
            {"Vibrato", K::Linear, 0, 100, 0, "ct"},
            {"Vibrato rate", K::Linear, 1, 12, 6, "Hz"},
            {"Vibrato delay", K::Linear, 0, 120, 20, "fr"},
            {"Duty sweep", K::Linear, 0, 30, 0, "fr"},
            {"Frame rate", K::Choice, 0, 1, 0, "", {"60 Hz", "50 Hz (PAL)"}},
            {"Tuning", K::Choice, 0, 1, 0, "", {"Exact", "Chip clock"}},
            {"Console filter", K::Toggle, 0, 1, 1},
            {"Poly", K::Toggle, 0, 1, 1},
            {"Output", K::Linear, -24, 6, -6, "dB"},
        };
    }();
    return ps;
}

void ChipParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void ChipParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

/* ------------------------------------------------------------ notes */

void ChipSynth::NoteOn(int key, float velocity)
{
    if (!params_) return;
    const bool poly = params_->Get(ChipParams::kPoly) >= .5f;
    Voice* v = nullptr;
    if (!poly) { // chip mode: one channel, the last note
        int n = 0;
        for (int i = 0; i < nHeld_; ++i)
            if (held_[i] != key) held_[n++] = held_[i];
        nHeld_ = std::min(n, 15);
        held_[nHeld_++] = key;
        v = &voices_[0];
        for (int i = 1; i < kVoices; ++i) if (voices_[i].stage) voices_[i].stage = 3;
    } else {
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
    }
    if (!v->stage) { v->phase = 0; v->level = 0; v->lfsr = 1; }
    v->key = key;
    v->vel = std::clamp(velocity, 0.f, 1.f);
    v->held = true;
    v->stage = 1;
    v->frame = -1;
    v->arpStep = 0;
    v->pitchOfs = 0;
    v->duty = int(params_->Get(ChipParams::kDuty));
    v->frameClock = 0; // the first frame now
    v->age = ++counter_;
}

void ChipSynth::NoteOff(int key)
{
    if (params_ && params_->Get(ChipParams::kPoly) < .5f) {
        int n = 0;
        for (int i = 0; i < nHeld_; ++i)
            if (held_[i] != key) held_[n++] = held_[i];
        nHeld_ = n;
        Voice& v = voices_[0];
        if (!v.stage || v.key != key) return;
        if (nHeld_ > 0) { v.key = held_[nHeld_ - 1]; return; } // back to a key still held (no new attack)
        v.held = false;
        v.stage = 3;
        return;
    }
    for (Voice& v : voices_)
        if (v.stage && v.stage != 3 && v.held && v.key == key) { v.held = false; v.stage = 3; }
}

void ChipSynth::ReleaseAll()
{
    nHeld_ = 0;
    for (Voice& v : voices_)
        if (v.stage && v.stage != 3) { v.held = false; v.stage = 3; }
}

void ChipSynth::Kill()
{
    nHeld_ = 0;
    for (Voice& v : voices_) { v.stage = 0; v.level = 0; }
}

int ChipSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.stage != 0;
    return n;
}

float ChipSynth::white()
{
    seed_ = seed_ * 1664525u + 1013904223u;
    return float(seed_ >> 8) / 8388608.f - 1.f;
}

/* ------------------------------------------------------------ sound */

// One frame (1/60 or 1/50 s): the envelope's 4-bit steps, the arpeggio, the sweep, the duty sweep.
void ChipSynth::frameTick(Voice& v, const ChipParams& p)
{
    ++v.frame;
    const int f = v.frame;
    const float peak = std::max(1.f, std::round(p.Get(ChipParams::kVolume) * (.5f + .5f * v.vel)));
    const float sus = std::min(std::round(p.Get(ChipParams::kSustain)), peak);
    const int att = int(std::lround(p.Get(ChipParams::kAttack))), dec = int(std::lround(p.Get(ChipParams::kDecay)));
    const int rel = int(std::lround(p.Get(ChipParams::kRelease)));
    switch (v.stage) {
    case 1: // attack: up to the peak in Attack frames
        v.level = att <= 0 ? peak : std::min(peak, v.level + peak / float(att));
        if (v.level >= peak) { v.level = peak; v.stage = 2; }
        break;
    case 2: // decay: a step down every Decay frames, to Sustain
        if (dec > 0 && f % dec == 0 && v.level > sus) v.level -= 1;
        break;
    case 3: // release: a step down every Release frames
        if (rel <= 0) v.level = 0;
        else if (f % rel == 0) v.level -= 1;
        if (v.level <= 0) { v.level = 0; v.stage = 0; }
        break;
    }
    const int arp = std::clamp(int(p.Get(ChipParams::kArp)), 0, 9);
    if (arp > 0) {
        const int sp = std::max(1, int(std::lround(p.Get(ChipParams::kArpSpeed))));
        v.arpStep = (f / sp) % kChordLen[arp];
    } else v.arpStep = 0;
    const float sweep = p.Get(ChipParams::kSweep), st = std::max(1.f, std::round(p.Get(ChipParams::kSweepTime)));
    v.pitchOfs = sweep * std::min(1.f, float(f) / st);
    const int ds = int(std::lround(p.Get(ChipParams::kDutySweep)));
    if (ds > 0 && f > 0 && f % ds == 0) v.duty = (v.duty + 1) % 4;
}

float ChipSynth::sample(Voice& v, const ChipParams& p, double hz, double sr)
{
    const int chip = int(p.Get(ChipParams::kChip)), ch = int(p.Get(ChipParams::kChannel));
    const double dt = std::min(hz / sr, .45);
    float y = 0;
    switch (ch) {
    case ChipParams::kPulse: {
        static const double kDuty[4] = {.125, .25, .5, .75};
        const double d = kDuty[std::clamp(v.duty, 0, 3)]; // (every chip may use every duty: hybrids allowed)
        double p2 = v.phase + (1 - d);
        if (p2 >= 1) p2 -= 1;
        y = (v.phase < d ? 1.f : -1.f) + blep(v.phase, dt) - blep(p2, dt);
        break;
    }
    case ChipParams::kTriangle: y = stepped(kTri, 32, v.phase, dt); break;
    case ChipParams::kWaveCh: y = stepped(kWaves[std::clamp(int(p.Get(ChipParams::kWave)), 0, ChipParams::kWaves - 1)], 32, v.phase, dt); break;
    case ChipParams::kBuzzerCh: {
        static uint8_t down[16], up[16], tri[32];
        static bool made = false;
        if (!made) { for (int i = 0; i < 16; ++i) { down[i] = uint8_t(15 - i); up[i] = uint8_t(i); } for (int i = 0; i < 32; ++i) tri[i] = uint8_t(i < 16 ? i : 31 - i); made = true; }
        const int b = int(p.Get(ChipParams::kBuzzer));
        y = b == 0 ? stepped(down, 16, v.phase, dt) : b == 1 ? stepped(up, 16, v.phase, dt) : stepped(tri, 32, v.phase, dt);
        break;
    }
    default: { // noise: a shift register clocked at the chip's rate (averaged inside a sample)
        int r = int(p.Get(ChipParams::kNoiseRate));
        if (p.Get(ChipParams::kNoiseKey) >= .5f) r = std::clamp(15 - (v.key - 36) / 4, 0, 15);
        double f;
        switch (chip) {
        case ChipParams::kDMG: f = 524288.0 / std::pow(2.0, r * .5) / ((r & 1) ? 1.5 : 1.0); break;
        case ChipParams::kSN: f = 3579545.0 / 16 / (16.0 * std::pow(2.0, r / 4.0)); break;
        case ChipParams::kAY: f = 1773400.0 / 16 / (1 + r * 2); break;
        default: f = 1789773.0 / kNesNoise[r]; break;
        }
        const bool shortMode = int(p.Get(ChipParams::kNoiseMode)) == 1;
        auto step = [&] {
            uint32_t& s = v.lfsr;
            uint32_t fb;
            switch (chip) {
            case ChipParams::kDMG: fb = (s ^ (s >> 1)) & 1; s = (s >> 1) | (fb << 14); if (shortMode) s = (s & ~(1u << 6)) | (fb << 6); break;
            case ChipParams::kSN:
                if (shortMode) { s = (s >> 1) | ((s & 1) << 15); if (!(s & 0xffff)) s = 0x8000; } // periodic: one bit going round
                else { fb = (s ^ (s >> 3)) & 1; s = (s >> 1) | (fb << 15); }
                break;
            case ChipParams::kAY: fb = (s ^ (s >> 3)) & 1; s = (s >> 1) | (fb << 16); if (shortMode) s &= 0x7f | (1u << 16); break;
            default: fb = (s ^ (s >> (shortMode ? 6 : 1))) & 1; s = (s >> 1) | (fb << 14); break;
            }
            if (!s) s = 1;
            return (s & 1) ? 1.f : -1.f;
        };
        v.noisePhase += f / sr;
        int n = 0;
        float sum = 0;
        while (v.noisePhase >= 1 && n < 64) { v.noisePhase -= 1; sum += step(); ++n; }
        if (n > 0) v.noiseOut = sum / float(n);
        y = v.noiseOut;
        break;
    }
    }
    v.phase += dt;
    if (v.phase >= 1) v.phase -= 1;
    return y;
}

void ChipSynth::Render(float* out, int frames, int rate)
{
    if (!params_ || rate <= 0) return;
    const ChipParams& p = *params_;
    const double sr = rate;
    const int chip = int(p.Get(ChipParams::kChip));
    const double frameLen = sr / (int(p.Get(ChipParams::kFrameRate)) ? 50.0 : 60.0);
    const bool chipTuning = int(p.Get(ChipParams::kTuning)) == 1;
    const int arp = std::clamp(int(p.Get(ChipParams::kArp)), 0, 9);
    const float vibDepth = p.Get(ChipParams::kVibDepth) / 100.f, vibRate = p.Get(ChipParams::kVibRate);
    const int vibDelay = int(std::lround(p.Get(ChipParams::kVibDelay)));
    const float outGain = std::pow(10.f, p.Get(ChipParams::kOutVolume) / 20.f) * .6f; // (8 voices: some headroom)
    const bool filter = p.Get(ChipParams::kFilter) >= .5f;
    const float hpK = float(1 - std::exp(-2 * kPi * (chip == ChipParams::kDMG ? 30.0 : 90.0) / sr));
    const float lpK = float(1 - std::exp(-2 * kPi * 14000.0 / sr));
    const int ch = int(p.Get(ChipParams::kChannel));
    auto chipHz = [&](double hz) { // the frequency the chip's integer divider can make
        if (!chipTuning || ch == ChipParams::kNoise) return hz;
        switch (chip) {
        case ChipParams::kDMG: { // 131072 / (2048 - x), the wave channel an octave lower per step
            const double base = ch == ChipParams::kWaveCh ? 65536.0 : 131072.0;
            const double x = std::clamp(std::round(2048 - base / hz), 0.0, 2047.0);
            return base / (2048 - x);
        }
        case ChipParams::kSN: { const double n = std::clamp(std::round(3579545.0 / (32 * hz)), 1.0, 1023.0); return 3579545.0 / (32 * n); }
        case ChipParams::kAY: { const double n = std::clamp(std::round(1773400.0 / (16 * hz)), 1.0, 4095.0); return 1773400.0 / (16 * n); }
        default: { // 2A03: clock / (16 (t + 1)), the triangle / 32
            const double div = ch == ChipParams::kTriangle ? 32.0 : 16.0;
            const double t = std::clamp(std::round(1789773.0 / (div * hz) - 1), 8.0, 2047.0);
            return 1789773.0 / (div * (t + 1));
        }
        }
    };
    auto gainOf = [&](float level) { // the chip's volume curve for a 4-bit level
        const int l = std::clamp(int(std::lround(level)), 0, 15);
        if (chip == ChipParams::kSN) return l == 0 ? 0.f : std::pow(10.f, -2.f * float(15 - l) / 20.f); // 2 dB steps
        if (chip == ChipParams::kAY) return kAyVol[l];
        return float(l) / 15.f;
    };
    for (int i = 0; i < frames; ++i) {
        float mix = 0;
        for (Voice& v : voices_) {
            if (!v.stage) continue;
            v.frameClock -= 1;
            if (v.frameClock <= 0) { // a frame: envelope, arpeggio, sweep, duty
                v.frameClock += frameLen;
                frameTick(v, p);
                if (!v.stage) continue;
            }
            float semis = float(v.key) + bend_ + v.pitchOfs + float(arp > 0 ? kChords[arp][v.arpStep] : 0);
            if (vibDepth > 0 && v.frame > vibDelay) // vibrato, updated per frame as on the consoles
                semis += vibDepth * std::sin(float(2 * kPi) * vibRate * float(v.frame - vibDelay) * float(frameLen / sr));
            const double hz = chipHz(440.0 * std::exp2((double(semis) - 69) / 12));
            mix += sample(v, p, hz, sr) * gainOf(v.level);
        }
        if (filter) { // the console's output: a DC-blocking high pass, a gentle low pass
            hpL_ += (mix - hpL_) * hpK;
            mix -= hpL_;
            lpL_ += (mix - lpL_) * lpK;
            mix = lpL_;
        }
        const float o = mix * outGain;
        out[2 * i] += o;
        out[2 * i + 1] += o;
    }
}

} // namespace daw
