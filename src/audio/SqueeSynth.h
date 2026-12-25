#pragma once
// Squee: an 80s digital-wavetable synth in the style of the classic three-oscillator machines of
// that era (ESQ-1 / SQ-80 class): three oscillators on 75 waves (single cycles, noise loops and
// one-shot attacks, all made here from their descriptions: none is sampled from any instrument),
// each with its own amplifier and two pitch / two level modulations; sync and AM; a 4-pole
// low pass with key tracking and two modulations; four envelopes (3 levels, 4 times, velocity,
// key-scaled decay; envelope 4 is the amp), three LFOs (delay, depth source), pan with its
// modulation, mono / glide, cycle mode; saturation after the filter, an optional muffle.
// Parameters keep the classic machines' own numbers (levels -63..63, times 0..63, cutoff 0..127),
// so program dumps of those synths (.syx, 1 or 40 programs) load into it as they are.
#include "audio/Effects.h" // ParamInfo
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace daw {

struct SqueeParams {
    // envelopes 1..4 (10 each)
    enum { kL1, kL2, kL3, kT1, kT2, kT3, kT4, kVelLevel, kT1Vel, kKeyDecay, kEnvCount };
    // LFOs 1..3 (8 each)
    enum { kLWave, kLFreq, kLL1, kLL2, kLDelay, kLMod, kLReset, kLHuman, kLfoCount };
    // oscillators 1..3 (14 each)
    enum { kOct, kSemi, kFine, kWave, kPSrc1, kPAmt1, kPSrc2, kPAmt2, kLevel, kOn, kASrc1, kAAmt1, kASrc2, kAAmt2, kOscCount };
    static constexpr int Env(int e) { return e * kEnvCount; }
    static constexpr int Lfo(int l) { return 40 + l * kLfoCount; }
    static constexpr int Osc(int o) { return 64 + o * kOscCount; }
    static constexpr int kCutoff = 106, kRes = 107, kKeyTrack = 108, kFSrc1 = 109, kFAmt1 = 110, kFSrc2 = 111, kFAmt2 = 112;
    static constexpr int kFinal = 113, kPan = 114, kPanSrc = 115, kPanAmt = 116;
    static constexpr int kSync = 117, kAM = 118, kMono = 119, kGlide = 120, kVoiceRestart = 121, kEnvRestart = 122, kOscRestart = 123, kCycle = 124;
    static constexpr int kSaturation = 125, kMuffle = 126, kBendRange = 127, kVolume = 128;
    static constexpr int kRel2 = 129; // 129..132: envelope 1..4 second release (the T4 flag of a program dump)
    static constexpr int kPatchCount = kSaturation; // what a program dump sets (and kRel2..kRel2 + 3)
    static constexpr bool IsPatch(int i) { return i < kPatchCount || (i >= kRel2 && i < kRel2 + 4); }
    static constexpr int kWaveSet = 133; // 0: the built-in waves, 1: a sampled set in citrux-files/squee/waves (where present)
    static constexpr int kCount = 134;
    static constexpr int kWaves = 75, kSources = 16, kSrcOff = 15;
    static constexpr int kTabs = 7; // Osc 1, Osc 2, Osc 3, Filter / Amp, Envelopes, LFOs, Voice

    struct Row { int tab; const char* heading; int param; }; // a heading (param -1) or a parameter
    static const std::vector<Row>& Layout();
    static const std::vector<ParamInfo>& Params();
    static const std::vector<const char*>& WaveNames();
    static const std::vector<const char*>& SourceNames();

    SqueeParams() { Reset(); }
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v);
    void Reset(); // a plain saw through the filter, Volume -6 dB

    // a 102-byte program (the classic dump format, decoded from its nybbles) into the parameters
    void ApplyProgram(const uint8_t* d);
    // program `index` (0 = the first) of a .syx bank; sets bankFile. False (and err) if it has none such
    bool LoadProgram(const std::string& path, int index, std::string& err);
    std::string patchName = "INIT"; // UI thread: the program's name (shown, saved with the song)
    std::string bankFile;           // UI thread: the .syx it came from (its programs in the patch list)
    int program = -1;               // UI thread: its number in that bank (0 = the first), -1 = edited / none

private:
    std::atomic<float> p_[kCount];
};

// program dumps (.syx): every single (1) or all-program (40) dump found in the file
struct SqueeProgram {
    std::string name;
    std::array<uint8_t, 102> data{};
};
bool ReadSqueeBank(const std::string& path, std::vector<SqueeProgram>& out, std::string& err);

class SqueeSynth {
public:
    static constexpr int kVoices = 16;
    static void Prepare(); // UI thread, before the first Squee plays: the waves (built once, shared), the sampled set if present
    static int SampledWaves(); // how many of the 75 waves the sampled set has (0: none)
    void SetParams(const SqueeParams* p) { params_ = p; }
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float wheel) { bend_ = wheel; }
    void Control(int cc, int value); // 1 wheel, 2 breath, 4 pedal, 64 sustain
    void SetPressure(float v) { press_ = v; }
    int Active() const;
    void Render(float* out, int frames, int rate); // adds into interleaved stereo

private:
    struct Env { float v = 0, from = 0, to = 0; int stage = 0, left = 0, total = 0; };
    struct Voice {
        int key = -1;
        bool held = false, sustained = false;
        float vel = 1, pitch = 60, target = 60, glideRate = 0;
        Env env[4];
        float lfoPh[3] = {}, lfoNoise[3] = {}, lfoHz[3] = {}, lfoT[3] = {};
        double ph[3] = {};          // cycle phase (0..1) or sample position
        bool done[3] = {};          // a one-shot wave ended
        const void* shot[3] = {};   // the sampled zone a sample wave started on (kept for the note)
        float lad[2][4] = {};       // filter (left / right share the mono voice: one used)
        float out = 0;
        uint64_t age = 0;
    };
    void startEnv(Voice& v, int e, bool restart);
    void releaseEnv(Voice& v, int e);
    void stepEnv(Voice& v, int e, int n, int rate);
    void startVoice(Voice& v, int key, float vel, bool legato);

    const SqueeParams* params_ = nullptr;
    Voice v_[kVoices];
    float bend_ = 0, wheel_ = 0, breath_ = 0, pedal_ = 0, press_ = 0;
    bool sustain_ = false;
    uint64_t clock_ = 0;
    uint32_t rnd_ = 0x5eed1234u;
    float muffle_[2] = {};
    int heldKeys_[16] = {};
    int nHeld_ = 0;
};

} // namespace daw
