#include "audio/AcidFilters.h"
#include <algorithm>
#include <cmath>

namespace daw {

namespace {
// Gaussian elimination split in two: Factor eliminates the matrix (diagonally dominant: no pivoting)
// once, keeping the multipliers; Solve applies them to a right-hand side and back-substitutes. The
// same arithmetic, in the same order, as eliminating the augmented matrix each sample.
template <int N> void factor(float M[N][N], float fm[N][N])
{
    for (int c = 0; c < N; ++c)
        for (int i = c + 1; i < N; ++i) {
            const float f = M[i][c] / M[c][c];
            fm[i][c] = f;
            if (f == 0) continue;
            for (int j = c; j < N; ++j) M[i][j] -= f * M[c][j];
        }
}
template <int N> void solve(const float U[N][N], const float fm[N][N], float* rhs, float* y)
{
    for (int c = 0; c < N; ++c)
        for (int i = c + 1; i < N; ++i)
            if (fm[i][c] != 0) rhs[i] -= fm[i][c] * rhs[c];
    for (int i = N - 1; i >= 0; --i) {
        float v = rhs[i];
        for (int j = i + 1; j < N; ++j) v -= U[i][j] * y[j];
        y[i] = v / U[i][i];
    }
}
} // namespace

// The ladder: the cutoff each sample, a zero-delay feedback solved for the stages' input, which
// saturates softly; resonance 4 = self-oscillation (k up to 3.95)
float LadderLP::Process(float x, float fc, float r, float sr)
{
    const float k = r * 3.95f;
    if (fc != cFc || sr != cSr) { cFc = fc; cSr = sr; cG = std::tan(3.14159265f * fc / sr); }
    const float g = cG, G = g / (1 + g);
    const float S = (G * G * G * s[0] + G * G * s[1] + G * s[2] + s[3]) / (1 + g);
    float u = (x * .8f - k * S) / (1 + k * G * G * G * G);
    u = std::tanh(u * 1.3f) / 1.3f;
    float y = u;
    for (float& st : s) { // one-pole stages (TPT)
        const float v = (y - st) * G;
        y = v + st;
        st = y + v;
    }
    return y * (1 + k * .35f); // some of the level the resonance takes back
}

// The diode ladder, linear (the input saturating), solved implicitly (trapezoidal, prewarped) each
// sample. Nodes y1..y4 joined by diode pairs (conductance 1), y4 to ground through one more pair; the
// input current u = x - k (y4 - l) into node 1, whose capacitor is half the others; l: y4 low-passed
// at 150 Hz, so the feedback is high-passed. It resonates at sqrt(2) x the stage frequency and would
// oscillate at k = 17 (more with the high pass); k stays below that.
float DiodeLP::Process(float x, float fc, float r, float sr)
{
    constexpr int N = 5;
    if (r != cR) { cR = r; cK = 16.5f * std::pow(r, .7f); luOk = false; } // (the resonance comes in a little earlier on the knob)
    const float k = cK;
    // the cutoff knob = the resonance frequency at full resonance; up to 2.5 x lower resonance (the
    // diode ladder's poles spread far apart: without this it would be dull at low resonance)
    const float fStage = std::min(fc * (1 + 1.5f * (1 - r)) / 1.41421356f, sr * .42f);
    if (fStage != cFs || sr != cSr) {
        if (sr != cSr) cGh = std::tan(3.14159265f * 150.f / sr);
        cFs = fStage; cSr = sr; cG = std::tan(3.14159265f * fStage / sr);
        luOk = false;
    }
    const float G = cG, Gh = cGh;
    float A[N][N] = {{-2, 2, 0, -2 * k, 2 * k}, // node 1 (x 2: half the capacitance)
                     {1, -2, 1, 0, 0},
                     {0, 1, -2, 1, 0},
                     {0, 0, 1, -2, 0},
                     {0, 0, 0, 1, -1}}; // the high pass's low pass
    const float D[N] = {G, G, G, G, Gh};
    const float xin = std::tanh(x * .8f * 1.3f) / 1.3f;
    // (I - D A) y' = (I + D A) y + D b (x + x'), b = (2, 0, 0, 0, 0)
    if (!luOk) {
        for (int i = 0; i < N; ++i)
            for (int j = 0; j < N; ++j) lu[i][j] = (i == j ? 1.f : 0.f) - D[i] * A[i][j];
        factor<N>(lu, fm);
        luOk = true;
    }
    float rhs[N];
    for (int i = 0; i < N; ++i) {
        float s = d[i];
        for (int j = 0; j < N; ++j) s += D[i] * A[i][j] * d[j];
        rhs[i] = s + (i == 0 ? D[0] * 2 * (in + xin) : 0.f);
    }
    solve<N>(lu, fm, rhs, d);
    in = xin;
    return d[3] * (1 + .3f * k); // the level resonance takes back (the bass stays: the feedback is high-passed)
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
inline float secGain(const Sec& q, float sr) { const float g = std::tan(q.p / (2 * sr)); return g / (1 + g); }
inline void secAffine(const Sec& q, float s, float Gc, float& a, float& b) // low pass: Gc x + (1 - Gc) s
{
    if (q.z < 0) { a = 1 - Gc; b = -(1 - Gc) * s; }
    else { const float c = (q.z - q.p) / q.p; a = 1 + c * Gc; b = c * (1 - Gc) * s; }
}
inline float secRun(const Sec& q, float& s, float x, float Gc)
{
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
float CircuitLP::Process(float x, float fc, float r, float sr)
{
    // 18.7 at full resonance would just oscillate with high cutoffs; the box stops short of it
    const float K = 18.7f * .9f * r;
    // the cutoff knob = the resonance frequency (sqrt(2) x the stage frequency); fixed, as in the circuit
    const float fStage = std::min(fc / 1.41421356f, sr * .42f);
    if (sr != cSr) {
        cSr = sr;
        for (int i = 0; i < 5; ++i) gcFwd[i] = secGain(kFwd[i], sr);
        for (int i = 0; i < 6; ++i) gcLoop[i] = secGain(kLoop[i], sr);
        cFs = -1;
        luOk = false;
    }
    if (fStage != cFs) { cFs = fStage; cG = std::tan(3.14159265f * fStage / sr); luOk = false; }
    if (K != cK) { cK = K; luOk = false; }
    const float G = cG;
    float xin = x;
    for (int i = 0; i < 5; ++i) xin = secRun(kFwd[i], fwd[i], xin, gcFwd[i]);
    xin = std::tanh(xin * kFwdGain * .8f * 1.3f) / 1.3f;
    // the loop's high passes: out = la * y4 + lb
    float la = 1, lb = 0;
    for (int i = 0; i < 6; ++i) {
        float a, b;
        secAffine(kLoop[i], loop[i], gcLoop[i], a, b);
        la *= a;
        lb = a * lb + b;
    }
    // u = xin - K (la y4 + lb) into node 1. Trapezoidal: (I - G A) y' = (I + G A) y + G b (u + u_prev)
    constexpr int N = 4;
    const float A[N][N] = {{-2, 2, 0, 0}, {1, -2, 1, 0}, {0, 1, -2, 1}, {0, 0, 1, -2}};
    if (!luOk) { // (la: the sections' gains only, so fixed for the rate)
        for (int i = 0; i < N; ++i)
            for (int j = 0; j < N; ++j) lu[i][j] = (i == j ? 1.f : 0.f) - G * A[i][j];
        lu[0][3] += G * 2 * K * la;
        factor<N>(lu, fm);
        luOk = true;
    }
    float rhs[N];
    for (int i = 0; i < N; ++i) {
        float s = node[i];
        for (int j = 0; j < N; ++j) s += G * A[i][j] * node[j];
        rhs[i] = s;
    }
    rhs[0] += G * 2 * (xin - K * lb + u);
    solve<N>(lu, fm, rhs, node);
    const float y = node[3];
    float fb = y;
    for (int i = 0; i < 6; ++i) fb = secRun(kLoop[i], loop[i], fb, gcLoop[i]);
    u = xin - K * fb;
    return y * 1.25f * (1 + .55f * K); // the level the resonance takes (the passband falls 20 dB)
}

} // namespace daw
