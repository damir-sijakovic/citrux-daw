#pragma once
// Dexed instrument: the DX7 sound engine of Dexed (msfa by Google / Pascal Gauthier, Apache 2.0, and
// Dexed's "Mark I" and "OPL" engines, GPL 3) playing DX7 voices: 16 voices, the DX7's LFO, pitch
// envelope, keyboard scaling, everything a voice holds. A voice is the 155 bytes of a DX7 single
// voice (the layout of Dx7Voice::d) plus the operator on/off mask.
#include "audio/Effects.h" // ParamInfo
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class Dx7Note; // msfa (global namespace)
class FmCore;
class Lfo;
class Controllers;
class TuningState;

namespace daw {

struct DexedParams {
    enum { kEngine, kVolume, kBendRange, kWheelRange, kWheelPitch, kWheelAmp, kWheelEg, kPoly, kLegato, kPortaTime, kCount };
    enum Engine { Modern, MarkI, Opl };

    DexedParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();             // the settings and the init voice

    // UI thread (the audio side gets a copy through Engine::SendDexedVoice)
    std::array<uint8_t, 156> voice{};
    std::string name;
    static std::array<uint8_t, 156> InitVoice(); // the DX7's INIT VOICE: one sine (operator 1)

private:
    std::atomic<float> p_[kCount];
};

// The voices of one channel. Audio thread only (SetVoice under the engine lock).
class DexedSynth {
public:
    static constexpr int kVoices = 16;
    static void Init(int rate); // msfa's tables (once, at the engine's rate)
    DexedSynth();
    ~DexedSynth();
    DexedSynth(const DexedSynth&) = delete;
    DexedSynth& operator=(const DexedSynth&) = delete;

    void SetParams(const DexedParams* p) { params_ = p; }
    void SetVoice(const std::array<uint8_t, 156>& v); // sounding notes take it over (like editing on a DX7)
    void NoteOn(int key, int velocity, int from = -1, float glideSec = 0); // from >= 0: glide from that note (a note effect)
    void NoteOff(int key);
    void Sustain(bool on);
    void ModWheel(int value);    // 0..127
    void PitchBend(int value14); // 0..16383
    void SetMasterTune(float semitones); // the master Pitch (any amount, not limited by the bend range)
    void ReleaseAll();
    void Kill();
    int Active() const;
    void Render(float* out, int frames); // adds into interleaved stereo

private:
    struct Voice {
        std::unique_ptr<::Dx7Note> note;
        int key = -1;
        bool keydown = false, sustained = false, live = false;
        uint32_t seq = 0;
        int portaCc = -1; // gliding: the DX7 porta rate for it (-1: none)
    };
    static int portaRate(int semis, double seconds); // the DX7 rate (0..127) that glides `semis` in about `seconds`
    void applyControllers();
    void block(float* mono); // 64 samples

    const DexedParams* params_ = nullptr;
    std::array<uint8_t, 156> patch_{};
    Voice voices_[kVoices];
    std::unique_ptr<::Controllers> ctrls_;
    std::unique_ptr<::Lfo> lfo_;
    std::unique_ptr<::FmCore> engines_[3];
    std::shared_ptr<::TuningState> tuning_;
    bool sustain_ = false;
    int wheel_ = 0, bend_ = 0x2000;
    uint32_t seq_ = 0;
    float pending_[64] = {};
    int pendingPos_ = 64; // samples of pending_ already played
};

} // namespace daw
