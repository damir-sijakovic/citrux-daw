#pragma once
// Wavetable 2: the wavetable synth grown up (the plain Wavetable instrument stays as it is).
//  - three wavetable oscillators (A, B, C): position, a warp (sync, bend, mirror, PWM, FM from the other
//    oscillator, quantize, fold) and its amount, level, octave / semitone / fine, pan, start phase
//    and its randomness, unison 1-8 with detune and stereo spread
//  - a modulation oscillator (its pitch from the note) that ring- or phase-modulates each of them
//  - a sub oscillator (sine / triangle / square, 1 or 2 octaves down) and noise (dark .. bright)
//  - two filters (LP 12, LP 24 ladder, band, high, notch, comb, inverted comb, formant), each with drive,
//    in series or parallel; filter 1 follows the key
//  - the amp envelope and two more ADSRs, two LFOs (seven shapes, Hz or tempo-synced, free or
//    restarted per note), a 16-step stepper (drawn steps, glide)
//  - a mod matrix: 8 slots, each a source (envelopes, LFOs, velocity, mod wheel, key, random per
//    note) to a destination (pitch, the oscillators' positions / warps / levels, cutoffs ...)
//  - 16 voices, velocity, bend range, Poly / Legato / Porta time as on Wavetable
// Tables: the built-ins and .wav tables of Wavetable, a table made from any audio file (one cycle
// of its pitch at 64 points along it: "audio:<path>"), or one drawn with harmonic bars (a start and
// an end set, morphing: "drawn:<levels>"). See Wavetable.h.
#include "audio/Effects.h" // ParamInfo
#include "audio/Wavetable.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace daw {

struct Wt2Params {
    enum {
        // oscillator A, then B (the same layout: kOscB + offset)
        kPos, kWarp, kWarpAmt, kLevel, kOctave, kSemi, kFine, kPan, kUnison, kUniDetune, kUniSpread, kPhase, kRandPhase, kOscCount,
        kOscA = 0, kOscB = kOscCount,
        kSubLevel = 2 * kOscCount, kSubWave, kSubOct, kNoiseLevel, kNoiseColor,
        kF1Type, kF1Cutoff, kF1Res, kF1Drive, kF1Key,
        kF2Type, kF2Cutoff, kF2Res, kF2Drive, kFRouting,
        kAAtt, kADec, kASus, kARel,       // amp envelope
        kE2Att, kE2Dec, kE2Sus, kE2Rel,   // envelope 2
        kE3Att, kE3Dec, kE3Sus, kE3Rel,   // envelope 3
        kL1Wave, kL1Sync, kL1Rate, kL1Div, kL1Retrig,
        kL2Wave, kL2Sync, kL2Rate, kL2Div, kL2Retrig,
        kMatrix,                          // kSlots x (source, destination, amount)
        kSlots = 8,
        kVolume = kMatrix + 3 * kSlots, kVelocity, kBendRange, kPoly, kLegato, kPorta,
        // added later (songs save the parameters in this order: new ones go last)
        kOscC,                                            // oscillator C (the same layout as A and B)
        kRingA = kOscC + kOscCount, kPhaseModA,           // per oscillator (kRingA + 2 * osc): the mod osc's ring / phase modulation
        kModWave = kRingA + 6, kModPitch, kModFine,       // the modulation oscillator
        kStepCount, kStepSync, kStepRate, kStepDiv, kStepGlide, kStepRetrig, kStep1, // the stepper: kSteps values -100..100
        kSteps = 16,
        kCount = kStep1 + kSteps
    };
    static constexpr int kOscs = 3;
    static int OscBase(int o) { return o == 0 ? kOscA : o == 1 ? kOscB : kOscC; }
    enum Source { SrcOff, SrcEnv2, SrcEnv3, SrcLfo1, SrcLfo2, SrcVelocity, SrcModWheel, SrcKey, SrcRandom, SrcAmpEnv, SrcStepper, kSources };
    enum Dest {
        DstPitch, DstAPos, DstAWarp, DstAPitch, DstALevel, DstADetune, DstBPos, DstBWarp, DstBPitch, DstBLevel, DstBDetune,
        DstSub, DstNoise, DstF1Cutoff, DstF1Res, DstF1Drive, DstF2Cutoff, DstF2Res, DstAmp, DstPan, DstLfo1Rate, DstLfo2Rate,
        DstCPos, DstCWarp, DstCPitch, DstCLevel, DstCDetune, DstModPitch, DstStepRate, kDests
    };
    enum Warp { WarpOff, WarpSync, WarpBendPlus, WarpBendMinus, WarpBendBoth, WarpMirror, WarpPwm, WarpFm, WarpQuantize, WarpFold };
    enum Filter { FOff, FLp12, FLp24, FBand, FHigh, FNotch, FCombPlus, FCombMinus, FFormant };
    static constexpr int kTabs = 9; // Osc A, Osc B, Osc C, Mod osc / Sub / Noise, Filters, Env / LFO, Stepper, Matrix, Voice
    struct Row { int tab; const char* heading; int param; }; // a heading (param -1) or a parameter
    static const std::vector<Row>& Layout();
    static const std::vector<ParamInfo>& Params();
    static int Slot(int k, int field) { return kMatrix + 3 * k + field; } // field 0 source, 1 destination, 2 amount

    Wt2Params() { Reset(); }
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped (choices rounded)
    void Reset();             // a saw through LP 12, matrix slot 1 = Env 2 -> Filter 1 cutoff (amount 0)

    std::string table[kOscs]; // table ids of A, B and C (UI thread; the audio side gets the data via Engine)

    std::string presetName = "INIT"; // UI thread: the preset's name (shown, saved with the song)
    std::string presetFile;          // UI thread: the .preset it came from (< > step through its folder)

private:
    std::atomic<float> p_[kCount];
};

class Wt2Synth {
public:
    static constexpr int kVoices = 16, kMaxUnison = 8, kCombLen = 2048;
    void Start(); // UI thread, before the channel plays: the comb filters' delay lines (only Wavetable 2 channels pay)
    void SetParams(const Wt2Params* p) { params_ = p; }
    // under the engine lock; returns the previous table so the caller frees it outside the audio thread
    std::shared_ptr<const Wavetable> SetTable(int osc, std::shared_ptr<const Wavetable> t) { table_[osc].swap(t); return t; }
    void NoteOn(int key, float velocity, int from = -1, float glideSec = 0); // from >= 0: glide
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float wheel) { bend_ = wheel; } // -1..1 of the bend range (plus semitones / range from effects)
    void SetModWheel(float v) { modWheel_ = v; } // 0..1
    int Active() const;
    void Render(float* out, int frames, int rate, double bpm); // adds into interleaved stereo

private:
    struct Env { float v = 0; int stage = 0; }; // 0 off, 1 attack, 2 decay, 3 sustain, 4 release
    struct FilterState {
        float svf[2][2] = {};       // left / right
        float lad[2][4] = {};
        float fmt[3][2][2] = {};    // formant: three band passes
        float* comb = nullptr;      // kCombLen per channel (2 x)
        int combPos = 0;
        void clear();
    };
    static constexpr int kOscs = Wt2Params::kOscs;
    struct Voice {
        int key = 0;
        bool held = false;
        Env amp, e2, e3;
        float vel = 1, rnd = 0;
        float pitch = 60, target = 60, glide = 0;
        float phase[kOscs][kMaxUnison] = {};
        float mphase[kOscs] = {};   // the FM warp's modulator (the other oscillator, plain)
        float modPh = 0;            // the modulation oscillator
        double step = 0;            // the stepper, in steps
        float lfo[2] = {};          // LFO phases
        float lfoSh[2][2] = {};     // S&H / smooth random: the current and the next value
        float pos[kOscs] = {-1, -1, -1}; // last position (ramped per chunk)
        float subPh = 0, noiseLp = 0;
        float ampMod = -1, panL = 1, panR = 1; // the last chunk's (ramped from, no clicks)
        FilterState f[2];
        uint32_t age = 0;
    };
    float random(); // -1..1
    void startVoice(Voice& v);
    void gate(Voice& v, bool on); // start / release all three envelopes
    void monoNoteOn(int key, float velocity, int from, float glideSec);
    void monoNoteOff(int key);
    int held_[16] = {};
    int nHeld_ = 0;
    const Wt2Params* params_ = nullptr;
    std::shared_ptr<const Wavetable> table_[kOscs];
    Voice voices_[kVoices];
    std::vector<float> comb_; // kVoices x 2 filters x 2 channels x kCombLen
    float bend_ = 0, modWheel_ = 0;
    double freeLfo_[2] = {};  // free-running LFO phases (Retrig off: a new note starts there)
    double freeStep_ = 0;     // the free-running stepper
    uint32_t counter_ = 0, rand_ = 0x2545f491u;
};

} // namespace daw
