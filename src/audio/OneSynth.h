#pragma once
// One: a classic two-oscillator virtual-analog synth that plays Synth1 (.sy1) patches. The engine is
// oxo_synth2's (vendor/oxo_synth2, MIT: a clean-room recreation of that freeware synth, tuned against
// renders of it): osc 1 (sine / saw / pulse / triangle, detune, FM, sub) and osc 2 (saw / pulse /
// triangle / noise, pitch, sync, ring mod), a mod envelope, a filter (LP 12 / 24, HP, BP, LP DL) with
// saturation and its ADSR, the amp ADSR, two LFOs, unison, mono / legato / portamento, an
// arpeggiator, and its own effect, EQ, delay and chorus. 99 parameters in that synth's order (a
// .sy1 file's line numbers) plus Volume.
// Values here: the patch's own integers, but a choice counts from 0 (its first entry), so the
// Instrument window, presets and automation treat them like any other instrument's.
// Only OneSynth.cpp includes the engine (C++20): this header is C++17.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace daw {

struct OneParams {
    static constexpr int kPatch = 99;          // a .sy1 patch's parameters
    static constexpr int kVolume = kPatch;     // not part of a patch
    static constexpr int kCount = kPatch + 1;
    static constexpr int kTabs = 6;            // Osc, Filter, Amp, Mod, Voice, Effects
    static constexpr int kBendRange = 40;      // (the engine's numbers, also ours: not a choice)
    struct Row { int tab; const char* heading; int param; }; // a heading (param -1) or a parameter
    static const std::vector<Row>& Layout();
    static const std::vector<ParamInfo>& Params();
    static bool Automatable(int i);

    OneParams() { Reset(); }
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // rounded, clamped
    void Reset();             // the init patch (a plain saw), Volume 0 dB
    int Native(int i) const;  // as a .sy1 file has it
    void SetNative(int i, int v);
    // the readout: semitones, Hz, note values ... (some depend on other settings: tempo sync, effect type)
    std::string Text(int i, float v) const;
    std::string Text(int i) const { return Text(i, Get(i)); }
    std::string Name(int i) const; // a row's name (the effect's knobs are named after what they do)

    // .sy1 files (UI thread): a whole patch at once (the engine switches to it smoothly)
    bool LoadSy1(const std::string& path, std::string& err);
    bool SaveSy1(const std::string& path, std::string& err) const;
    uint32_t PatchRevision() const { return patchRev_.load(std::memory_order_relaxed); }
    void PatchLoaded() { patchRev_.fetch_add(1, std::memory_order_relaxed); }
    std::string patchName = "INIT"; // UI thread: the patch's name (shown, saved with the song)
    std::string patchFile;          // UI thread: the .sy1 it came from (Previous / Next step through its folder)

private:
    std::atomic<float> p_[kCount];
    std::atomic<uint32_t> patchRev_{0};
};

// .sy1 banks: every folder with .sy1 files in it (resources/sy1, ~/Documents/citrux-files/sy1 ...)
struct Sy1Bank {
    std::string name;                // its folder (below the root it was found in)
    std::vector<std::string> files;  // its .sy1 files, sorted
};
std::vector<Sy1Bank> FindSy1Banks(const std::vector<std::string>& roots);
std::string Sy1PatchName(const std::string& path); // a file's patch name (its first line), as UTF-8
std::string Sy1NameToUtf8(const std::string& raw);  // old banks: Shift-JIS (Japanese) or Windows-1252

class OneSynth {
public:
    OneSynth() = default;
    ~OneSynth();
    OneSynth(const OneSynth&) = delete;
    OneSynth& operator=(const OneSynth&) = delete;
    void SetParams(const OneParams* p) { params_ = p; }
    void Start(int rate); // UI thread: the engine (made the first time; a channel that is never One costs nothing)
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float wheel) { bend_ = wheel; } // -1..1 of the patch's bend range
    void Control(int cc, int value);             // mod wheel, sustain ... (the patch's controller routing)
    int Active() const;
    // adds into interleaved stereo; bpm / beat / playing: tempo-synced delay, LFOs and arpeggiator
    void Render(float* out, int frames, int rate, double bpm, double beat, bool playing);

private:
    struct Impl;
    const OneParams* params_ = nullptr;
    std::atomic<Impl*> impl_{nullptr};
    float bend_ = 0, sentBend_ = 0;
};

} // namespace daw
