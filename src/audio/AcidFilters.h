#pragma once
// Acid's three resonant low passes, one channel each (Acid uses one, HexWave two per voice).
// x: the input, fc: the cutoff (Hz; at full resonance the peak), r: resonance 0..1, sr: the rate.
//   Ladder:  four one-pole stages (TPT), the input saturating, resonance up to self-oscillation
//   Diode:   the diode ladder (coupled stages, the first capacitor half the others), a 150 Hz high
//            pass in the resonance loop; stops short of self-oscillation
//   Circuit: the diode core with the high passes of the classic box's circuit around it (Tim
//            Stinchcombe's analysis): in the signal path and in the resonance loop
// Audio thread only.

namespace daw {

struct LadderLP {
    float s[4] = {};
    float cFc = -1, cSr = -1, cG = 0; // cached: the prewarp for the cutoff / rate
    void Reset() { *this = LadderLP(); }
    float Process(float x, float fc, float r, float sr);
};

struct DiodeLP {
    float d[5] = {}, in = 0; // its four nodes and the feedback high pass; the last input
    float cR = -1, cK = 0, cFs = -1, cSr = -1, cG = 0, cGh = 0; // cached: k for r, the prewarps for the stage frequency / rate
    float lu[5][5] = {}, fm[5][5] = {}; // cached: the system eliminated (upper rows, the multipliers) while k and the prewarps stay
    bool luOk = false;
    void Reset() { *this = DiodeLP(); }
    float Process(float x, float fc, float r, float sr);
};

struct CircuitLP {
    // the core's four nodes, its last input current, the high passes (one-pole sections) in the
    // signal path and in the resonance loop
    float node[4] = {}, u = 0, fwd[5] = {}, loop[6] = {};
    float cSr = -1, gcFwd[5] = {}, gcLoop[6] = {}, cFs = -1, cG = 0; // cached: the sections' gains for the rate, the core's prewarp
    float cK = -1, lu[4][4] = {}, fm[4][4] = {}; // cached: the system eliminated (upper rows, the multipliers) for K and the prewarps
    bool luOk = false;
    void Reset() { *this = CircuitLP(); }
    float Process(float x, float fc, float r, float sr);
};

} // namespace daw
