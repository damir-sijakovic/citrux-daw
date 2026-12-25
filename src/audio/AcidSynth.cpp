#include "audio/AcidSynth.h"
#include <algorithm>
#include <cmath>

namespace daw {

/* ------------------------------------------------------------ parameters */

const std::vector<ParamInfo>& AcidParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Wave", K::Choice, 0, 1, 0, "", {"Saw", "Square"}},
        {"Tuning", K::Linear, -12, 12, 0, "st"},
        {"Cutoff", K::Log, 60, 8000, 500, "Hz"},
        {"Resonance", K::Linear, 0, 100, 65, "%"},
        {"Env mod", K::Linear, 0, 100, 55, "%"},
        {"Decay", K::Log, 30, 3000, 350, "ms"},
        {"Accent", K::Linear, 0, 100, 60, "%"},
        {"Slide time", K::Log, 10, 500, 60, "ms"},
        {"Drive", K::Linear, 0, 100, 0, "%"},
        {"Volume", K::Linear, -24, 6, -6, "dB"},
        {"Filter", K::Choice, 0, 2, 0, "", {"Ladder", "Diode", "Circuit"}},
    };
    return ps;
}

void AcidParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void AcidParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

/* ------------------------------------------------------------ the voice */

void AcidSynth::trigger(bool accent)
{
    stage_ = 1;
    fenv_ = 1;
    accent_ = accent;
}

void AcidSynth::NoteOn(int key, float velocity, int from, float glideSec)
{
    if (!params_) return;
    const bool accent = velocity * 127.f >= float(kAccentVel) - .5f;
    const bool wasHeld = nHeld_ > 0;
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = std::min(n, 15);
    held_[nHeld_++] = key;

    const bool sounding = stage_ == 1 || stage_ == 2;
    if (sounding && (from >= 0 || wasHeld)) { // a slide: the pitch moves, the envelopes go on
        target_ = float(key);
        slideSec_ = from >= 0 ? glideSec : params_->Get(AcidParams::kSlide) / 1000.f;
        accent_ = accent;
        key_ = key;
        return;
    }
    if (stage_ == 0) pitch_ = float(from >= 0 ? from : key); // (a release in progress: from where it is, no click)
    if (from < 0) pitch_ = float(key);
    target_ = float(key);
    slideSec_ = from >= 0 ? glideSec : 0;
    key_ = key;
    trigger(accent);
}

void AcidSynth::NoteOff(int key)
{
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = n;
    if (key != key_ || stage_ == 0 || stage_ == 3) return;
    if (nHeld_ > 0) { // back to the last key still held: a slide
        key_ = held_[nHeld_ - 1];
        target_ = float(key_);
        slideSec_ = params_ ? params_->Get(AcidParams::kSlide) / 1000.f : .06f;
    } else stage_ = 3;
}

void AcidSynth::ReleaseAll()
{
    nHeld_ = 0;
    if (stage_ == 1 || stage_ == 2) stage_ = 3;
}

void AcidSynth::Kill()
{
    nHeld_ = 0;
    stage_ = 0;
    amp_ = fenv_ = accCap_ = 0;
    for (float& s : s_) s = 0;
    for (float& d : d_) d = 0;
    for (float& v : c_) v = 0;
    for (float& v : cFwd_) v = 0;
    for (float& v : cLoop_) v = 0;
    dc_ = dIn_ = cU_ = 0;
}

namespace {
// PolyBLEP: the step of a discontinuity, smoothed over one sample on each side
inline float blep(double t, double dt)
{
    if (t < dt) { const double x = t / dt; return float(x + x - x * x - 1); }
    if (t > 1 - dt) { const double x = (t - 1) / dt; return float(x * x + x + x + 1); }
    return 0;
}
} // namespace

// The diode ladder, linear (the input saturating), solved implicitly (trapezoidal, prewarped) each
// sample. Nodes y1..y4 joined by diode pairs (conductance 1), y4 to ground through one more pair; the
// input current u = x - k (y4 - l) into node 1, whose capacitor is half the others; l: y4 low-passed
// at 150 Hz, so the feedback is high-passed. It resonates at sqrt(2) x the stage frequency and would
// oscillate at k = 17 (more with the high pass); k stays below that.
float AcidSynth::diode(float x, float fc, float r, float sr)
{
    constexpr int N = 5;
    const float k = 16.5f * std::pow(r, .7f); // (the resonance comes in a little earlier on the knob)
    // the cutoff knob = the resonance frequency at full resonance; up to 2.5 x lower resonance (the
    // diode ladder's poles spread far apart: without this it would be dull at low resonance)
    const float fStage = std::min(fc * (1 + 1.5f * (1 - r)) / 1.41421356f, sr * .42f);
    const float G = std::tan(3.14159265f * fStage / sr), Gh = std::tan(3.14159265f * 150.f / sr);
    float A[N][N] = {{-2, 2, 0, -2 * k, 2 * k}, // node 1 (x 2: half the capacitance)
                     {1, -2, 1, 0, 0},
                     {0, 1, -2, 1, 0},
                     {0, 0, 1, -2, 0},
                     {0, 0, 0, 1, -1}}; // the high pass's low pass
    const float D[N] = {G, G, G, G, Gh};
    const float xin = std::tanh(x * .8f * 1.3f) / 1.3f;
    // (I - D A) y' = (I + D A) y + D b (x + x'), b = (2, 0, 0, 0, 0)
    float M[N][N + 1];
    for (int i = 0; i < N; ++i) {
        float rhs = d_[i];
        for (int j = 0; j < N; ++j) {
            M[i][j] = (i == j ? 1.f : 0.f) - D[i] * A[i][j];
            rhs += D[i] * A[i][j] * d_[j];
        }
        M[i][N] = rhs + (i == 0 ? D[0] * 2 * (dIn_ + xin) : 0.f);
    }
    for (int c = 0; c < N; ++c) { // Gaussian elimination (the matrix is diagonally dominant: no pivoting)
        for (int i = c + 1; i < N; ++i) {
            const float f = M[i][c] / M[c][c];
            if (f == 0) continue;
            for (int j = c; j <= N; ++j) M[i][j] -= f * M[c][j];
        }
    }
    for (int i = N - 1; i >= 0; --i) {
        float v = M[i][N];
        for (int j = i + 1; j < N; ++j) v -= M[i][j] * d_[j];
        d_[i] = v / M[i][i];
    }
    dIn_ = xin;
    return d_[3] * (1 + .3f * k); // the level resonance takes back (the bass stays: the feedback is high-passed)
}

namespace {
// A one-pole section (TPT) whose output is affine in its input for the current state: out = a x + b.
// p: the corner (rad/s); z: a zero (rad/s) for a shelf (s + z) / (s + p), or < 0 for a high pass s / (s + p).
struct Sec { float p, z; };
constexpr float kFwdGain = 1.06f;
// The signal path: 1.06 s^3 (s+109.9)(s+34.0) / ((s+578.1)(s+97.5)(s+38.5)(s+20.0)(s+4.45))
constexpr Sec kFwd[5] = {{578.1f, -1}, {97.5f, 109.9f}, {38.5f, -1}, {20.0f, 34.0f}, {4.45f, -1}};
// The resonance loop: s^4 (s+46.5)(s+4.40) / ((s+578.1)(s+97.5)(s+38.5)(s+20.0)(s+7.41)(s+4.45))
constexpr Sec kLoop[6] = {{578.1f, -1}, {97.5f, -1}, {38.5f, -1}, {20.0f, -1}, {7.41f, 46.5f}, {4.45f, 4.40f}};
inline void secAffine(const Sec& q, float s, float sr, float& a, float& b)
{
    const float g = std::tan(q.p / (2 * sr)), Gc = g / (1 + g); // low pass: Gc x + (1 - Gc) s
    if (q.z < 0) { a = 1 - Gc; b = -(1 - Gc) * s; }
    else { const float c = (q.z - q.p) / q.p; a = 1 + c * Gc; b = c * (1 - Gc) * s; }
}
inline float secRun(const Sec& q, float& s, float x, float sr)
{
    const float g = std::tan(q.p / (2 * sr)), Gc = g / (1 + g);
    const float v = (x - s) * Gc, lp = v + s;
    s = lp + v;
    return q.z < 0 ? x - lp : x + (q.z - q.p) / q.p * lp;
}
} // namespace

// The Circuit filter: the diode core (as diode() above, which matches the circuit's own core: Tim
// Stinchcombe, "Diode ladder filters", H(s) = -1 / (s^4 + 6.727 s^3 + 14.142 s^2 + 9.514 s + 1)) with
// the rest of his model of the whole filter around it: the high passes of the coupling capacitors in
// the signal path and in the resonance loop, and the loop gain 18.7 k (k: the resonance pot, 0..1).
// The loop's high passes are solved with the core (their output is affine in the core's output), so
// the whole loop is zero-delay. Linear but for the input saturating.
float AcidSynth::circuit(float x, float fc, float r, float sr)
{
    // 18.7 at full resonance would just oscillate with high cutoffs; the box stops short of it
    const float K = 18.7f * .9f * r;
    // the cutoff knob = the resonance frequency (sqrt(2) x the stage frequency); fixed, as in the circuit
    const float fStage = std::min(fc / 1.41421356f, sr * .42f);
    const float G = std::tan(3.14159265f * fStage / sr);
    float xin = x;
    for (int i = 0; i < 5; ++i) xin = secRun(kFwd[i], cFwd_[i], xin, sr);
    xin = std::tanh(xin * kFwdGain * .8f * 1.3f) / 1.3f;
    // the loop's high passes: out = la * y4 + lb
    float la = 1, lb = 0;
    for (int i = 0; i < 6; ++i) {
        float a, b;
        secAffine(kLoop[i], cLoop_[i], sr, a, b);
        la *= a;
        lb = a * lb + b;
    }
    // u = xin - K (la y4 + lb) into node 1. Trapezoidal: (I - G A) y' = (I + G A) y + G b (u + u_prev)
    constexpr int N = 4;
    const float A[N][N] = {{-2, 2, 0, 0}, {1, -2, 1, 0}, {0, 1, -2, 1}, {0, 0, 1, -2}};
    float M[N][N + 1];
    for (int i = 0; i < N; ++i) {
        float rhs = c_[i];
        for (int j = 0; j < N; ++j) {
            M[i][j] = (i == j ? 1.f : 0.f) - G * A[i][j];
            rhs += G * A[i][j] * c_[j];
        }
        M[i][N] = rhs;
    }
    M[0][3] += G * 2 * K * la;
    M[0][N] += G * 2 * (xin - K * lb + cU_);
    for (int c = 0; c < N; ++c)
        for (int i = c + 1; i < N; ++i) {
            const float f = M[i][c] / M[c][c];
            if (f == 0) continue;
            for (int j = c; j <= N; ++j) M[i][j] -= f * M[c][j];
        }
    for (int i = N - 1; i >= 0; --i) {
        float v = M[i][N];
        for (int j = i + 1; j < N; ++j) v -= M[i][j] * c_[j];
        c_[i] = v / M[i][i];
    }
    const float y = c_[3];
    float fb = y;
    for (int i = 0; i < 6; ++i) fb = secRun(kLoop[i], cLoop_[i], fb, sr);
    cU_ = xin - K * fb;
    return y * 1.25f * (1 + .55f * K); // the level the resonance takes (the passband falls 20 dB)
}

void AcidSynth::Render(float* out, int frames, int rate)
{
    if (!params_ || stage_ == 0 || rate <= 0) return;
    const AcidParams& p = *params_;
    const float sr = float(rate);
    const bool square = int(p.Get(AcidParams::kWave)) == AcidParams::kSquare;
    const float tuning = p.Get(AcidParams::kTuning);
    const float cutoff = p.Get(AcidParams::kCutoff);
    const float k = p.Get(AcidParams::kResonance) / 100.f * 3.95f; // 4: self-oscillation
    const float envMod = p.Get(AcidParams::kEnvMod) / 100.f * 4.5f; // octaves
    const float accAmt = p.Get(AcidParams::kAccent) / 100.f;
    const float drive = 1 + p.Get(AcidParams::kDrive) / 100.f * 5;
    const float vol = std::pow(10.f, p.Get(AcidParams::kVolume) / 20);
    auto per = [&](float sec) { return std::exp(-1.f / std::max(1.f, sec * sr)); }; // a one-pole fall per sample
    // the filter envelope falls over Decay (an accented note: short and strong)
    const float fdec = per(p.Get(AcidParams::kDecay) / 1000.f / 3), fdecAcc = per(.2f / 3);
    // the accent sweep: an accented note's filter envelope charges a capacitor whose voltage opens
    // the filter too. Resonance turns it (as on the classic box, where one knob does both): low, the
    // envelope goes straight through (a quick bright stab); high, through the capacitor, which charges
    // slowly (the cutoff peaks some 40 ms after the note: the "wow") and drains slowly, so accents in
    // a row build up.
    const float reso = p.Get(AcidParams::kResonance) / 100.f;
    const int filter = int(p.Get(AcidParams::kFilter));
    const float accCharge = 1 - per(.004f + .06f * reso);
    const float accLeak = 1 - per(.1f + .2f * reso), accLeakOff = 1 - per(.03f + .05f * reso); // (after the accent: faster)
    const float accDirect = accAmt * (1 - reso) * 2, accSweep = accAmt * (1.2f + 4.5f * reso); // octaves
    const float att = 1.f / std::max(1.f, .003f * sr); // 3 ms
    const float rel = per(.008f);                      // 8 ms
    const float slideK = slideSec_ > 0 ? 1 - per(slideSec_ / 3) : 1.f;
    const float dcK = 1 - per(.05f);

    for (int i = 0; i < frames; ++i) {
        // envelopes
        switch (stage_) {
        case 1: amp_ += att; if (amp_ >= 1) { amp_ = 1; stage_ = 2; } break;
        case 2: break;
        case 3: amp_ *= rel; if (amp_ < 1e-4f) { Kill(); return; } break;
        }
        fenv_ *= accent_ ? fdecAcc : fdec;
        const float a = accent_ ? fenv_ : 0.f; // what charges the capacitor (through a diode: it only charges up)
        if (a > accCap_) accCap_ += (a - accCap_) * accCharge;
        else accCap_ -= accCap_ * (accent_ && stage_ != 3 ? accLeak : accLeakOff); // (released: faster)
        // oscillator (slide: exponential, as a capacitor)
        pitch_ += (target_ - pitch_) * slideK;
        const double hz = 440.0 * std::pow(2.0, (pitch_ + tuning + bend_ - 69) / 12.0);
        const double dt = std::min(hz / sr, .45);
        float x;
        if (!square) x = float(2 * phase_ - 1) - blep(phase_, dt);
        else {
            const double p2 = phase_ + .5 - (phase_ >= .5 ? 1 : 0);
            x = (phase_ < .5 ? 1.f : -1.f) + blep(phase_, dt) - blep(p2, dt);
        }
        phase_ += dt;
        if (phase_ >= 1) phase_ -= 1;
        // filter: cutoff + envelope + accent sweep; a zero-delay 4-pole ladder, the input saturating
        const float oct = envMod * fenv_ + accDirect * a + accSweep * accCap_;
        const float fc = std::clamp(cutoff * std::exp2(oct), 20.f, sr * .45f);
        float y;
        if (filter == AcidParams::kCircuit) y = circuit(x, fc, reso, sr);
        else if (filter == AcidParams::kDiode) y = diode(x, fc, reso, sr);
        else {
        const float g = std::tan(3.14159265f * fc / sr), G = g / (1 + g);
        const float S = (G * G * G * s_[0] + G * G * s_[1] + G * s_[2] + s_[3]) / (1 + g);
        float u = (x * .8f - k * S) / (1 + k * G * G * G * G);
        u = std::tanh(u * 1.3f) / 1.3f;
        y = u;
        for (float& s : s_) { // one-pole stages (TPT)
            const float v = (y - s) * G;
            y = v + s;
            s = y + v;
        }
        y *= 1 + k * .35f; // some of the level the resonance takes back
        }
        if (drive > 1) y = std::tanh(y * drive) / std::tanh(drive) * .9f + y * .1f;
        dc_ += (y - dc_) * dcK; // the DC of a square / resonance
        y -= dc_;
        const float gain = amp_ * vol * (accent_ ? 1 + accAmt * .9f : 1.f);
        out[2 * i] += y * gain;
        out[2 * i + 1] += y * gain;
    }
}

} // namespace daw
