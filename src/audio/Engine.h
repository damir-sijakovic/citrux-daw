#pragma once
// The engine: 32 rack channels, one mixer strip per channel.
//
// A SoundFont channel has its own TinySoundFont instance of its own .sf2 (a file used by
// several channels is loaded once: tsf_copy shares the sample data),
// or, when a sample is loaded into it, a Sampler that plays instead of the SoundFont,
// so each channel renders into its own buffer -> fader / pan / mute / solo / meter ->
// master bus -> ALSA. UI and MIDI threads only push events; the audio thread applies
// them at the start of each period.
#include <array>
#include "audio/Effects.h"
#include "audio/HexSynth.h"
#include "audio/MonoSynth.h"
#include "audio/DrumSynth.h"
#include "audio/StringSynth.h"
#include "audio/GuitarSynth.h"
#include "audio/PadSynth.h"
#include "audio/OneSynth.h"
#include "audio/AcidSynth.h"
#include "audio/OldtimerSynth.h"
#include "audio/NoiseGen.h"
#include "audio/ChipSynth.h"
#include "audio/DrumSampler.h"
#include "audio/VocalSynth.h"
#include "audio/GranularSynth.h"
#include "audio/AdditiveSynth.h"
#include "audio/SpectralSynth.h"
#include "audio/Slicer.h"
#include "audio/WtSynth.h"
#include "audio/Wt2Synth.h"
#include "audio/SqueeSynth.h"
#include "audio/DexedSynth.h"
#include "audio/Sampler.h"
#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct tsf;
struct _snd_pcm;

namespace daw {

constexpr int kChannels = 32;
constexpr int kDrumChannel = 9; // MIDI channel 10
constexpr int kMasterFx = kChannels; // effect chain index of the master bus ("channel 00")
constexpr int kMaxBuses = 4;          // send buses
constexpr int kBusFx = kMasterFx + 1; // effect chain index of send bus b: kBusFx + b
constexpr int kFxChains = kBusFx + kMaxBuses;

struct Preset {
    int bank = 0, program = 0;
    std::string name;
};

// The amplitude envelope of a SoundFont channel: the preset's own (default) or this ADSR.
struct SfParams {
    enum { kEnvelope, kAttack, kDecay, kSustain, kRelease, kCount };
    SfParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();

private:
    std::atomic<float> p_[kCount];
};

// One mixer strip. Written by the UI, read by the audio thread (and the other way for meters).
struct Strip {
    std::atomic<float> gain{1.f};  // linear, 0..2 (+6 dB)
    std::atomic<float> pan{0.f};   // -1..1
    std::atomic<bool> mute{false}, solo{false};
    std::atomic<float> peakL{0.f}, peakR{0.f}; // post-fader, decaying (audio thread)
    // channels: a send to each send bus (linear 0..1, 0 = off); post-fader, or with pre: taken
    // after the channel's effects, before the fader, pan and mute (a muted channel still feeds its
    // buses; another channel's solo still silences them)
    std::atomic<float> send[kMaxBuses] = {};
    std::atomic<bool> pre{false};
    // where the channel's audio goes: -1 its own strip (fader, pan, sends, into the master); an Audio
    // Clip: 0 = straight into the master, 1..32 = into that channel's input (before its effects)
    std::atomic<int> route{-1};
};

// Compiled song for the sequencer: note-ons sorted by beat, plus the loop end.
struct SeqNote {
    double beat, length;
    uint8_t ch, key, vel;
};
// An automation lane, resolved for the audio thread (see Automation.h).
struct SeqLane {
    enum Kind : uint8_t { Volume, Pan, Send, Fx, Mono, Wavetable, Hex, Fm, SfEnv, Slicer, Drums, String, Acid, Oldtimer, NoiseGen, Chip, Vocal, Granular, Additive, Spectral, Guitar, Pad, One, Wt2, Squee } kind = Volume;
    int ch = 0;          // channel (Volume / Pan: -1 master, kBusFx + b a bus); Fx: the chain
    int index = 0;       // Fx: effect index in the chain; Send: the bus
    int param = 0;
    std::string fxType;  // Fx: the effect's TypeId (a reordered chain must not drive another effect)
    std::vector<std::pair<double, float>> points;
};
struct Sequence {
    std::vector<SeqNote> notes;
    std::vector<SeqLane> lanes; // Song mode only
    double loopStart = 0, loopEnd = 16; // playback wraps from loopEnd to loopStart
};

// A note played live (MIDI / keys / mouse) while recording.
struct RecEvent {
    bool on;
    uint8_t ch, key, vel;
    double beat; // song position when it happened
};

class Engine {
public:
    Engine();
    ~Engine();

    // Opens the audio device and starts the render thread (falls back to a silent
    // clock-driven thread when no device is available, so everything else still works).
    void StartDevice();
    void StopDevice();
    // Settings: the ALSA output ("default" or a device name) and its buffer; RestartDevice applies them
    void SetDeviceOptions(const std::string& device, int bufferMs) { device_ = device.empty() ? "default" : device; bufferMs_ = bufferMs; }
    const std::string& Device() const { return device_; }
    int BufferMs() const { return bufferMs_; }
    void RestartDevice();
    struct AudioDeviceInfo { std::string name, description; };
    static std::vector<AudioDeviceInfo> OutputDevices(); // ALSA playback devices ("default" first)

    // SoundFonts are per channel (UI thread). A file is loaded once and shared by the channels
    // that use it; the default is what a new SoundFont channel starts with.
    struct SoundFontFile {
        std::string path;
        tsf* base = nullptr;
        std::vector<Preset> presets; // sorted by bank, program
        ~SoundFontFile();
    };
    std::shared_ptr<const SoundFontFile> OpenSoundFont(const std::string& path, std::string& error);
    bool SetChannelSoundFont(int ch, const std::string& path, std::string& error); // the channel's program is kept
    void ClearChannelSoundFont(int ch);
    bool HasSoundFont(int ch) const { return ch >= 0 && ch < kChannels && uiSf_[ch] != nullptr; }
    std::string ChannelSoundFont(int ch) const { return HasSoundFont(ch) ? uiSf_[ch]->path : std::string(); }
    const std::vector<Preset>& Presets(int ch) const; // of the channel's SoundFont (empty if none)
    const Preset* FindPreset(int ch, int bank, int program) const;
    void SetDefaultSoundFont(const std::string& path) { defaultSf_ = path; }
    const std::string& DefaultSoundFont() const { return defaultSf_; }
    SfParams sf[kChannels]; // the SoundFont channels' envelopes

    // Event API (any thread).
    void NoteOn(int ch, int key, int vel, bool recordable = true);
    void NoteOff(int ch, int key, bool recordable = true);
    void Controller(int ch, int cc, int value);
    void PitchBend(int ch, int value14); // 0..16383, center 8192
    void SetProgram(int ch, int bank, int program);
    void AllNotesOff(); // panic
    // PANIC: all notes off and every audio effect silenced (delay lines, reverb tails, feedback
    // loops cleared; settings kept). Stop and the like use AllNotesOff, so tails ring out there.
    void Panic();
    // Renders `seq` from beat 0 to endBeat (then up to tailSeconds of release / echoes, trailing
    // silence trimmed) into a 24-bit stereo WAV, faster than real time: the audio device pauses
    // meanwhile; the metronome is off; the position, transport and device come back as they were.
    // UI thread. seconds: the length written.
    bool ExportWav(const std::string& path, std::shared_ptr<const Sequence> seq, double endBeat, double tailSeconds,
                   std::string& error, double* seconds = nullptr);
    // Sample preview (the browser): plays a file once at its own rate, straight to the output
    // (no channel, no effects). A new preview replaces the playing one; Panic stops it.
    bool PlayPreview(const std::string& path, std::string& error);
    void StopPreview();
    bool Previewing() const { return previewOn_.load(std::memory_order_relaxed); }

    // Sampler (UI thread). A channel with a sample plays it instead of its SoundFont preset;
    // ClearSample turns it back into a SoundFont channel.
    bool LoadSample(int ch, const std::string& path, std::string& error);
    void ClearSample(int ch);
    // HexWave synth channel (settings in hex[ch]); SoundFont presets and samples switch it off.
    void SetHexSynth(int ch);
    bool IsHexSynth(int ch) const { return ch >= 0 && ch < kChannels && hexMode_[ch].load(std::memory_order_relaxed); }
    HexParams hex[kChannels];
    // Mono synth channel (settings in mono[ch]); like HexWave, presets and samples switch it off.
    void SetMonoSynth(int ch);
    bool IsMono(int ch) const { return ch >= 0 && ch < kChannels && monoMode_[ch].load(std::memory_order_relaxed); }
    MonoParams mono[kChannels];
    // String (plucked-string waveguide) channel, settings in strings[ch]
    void SetStringSynth(int ch);
    bool IsString(int ch) const { return ch >= 0 && ch < kChannels && stringMode_[ch].load(std::memory_order_relaxed); }
    StringParams strings[kChannels];
    // Guitar (Revitar 2's string model) channel, settings in guitar[ch]
    void SetGuitar(int ch);
    bool IsGuitar(int ch) const { return ch >= 0 && ch < kChannels && guitarMode_[ch].load(std::memory_order_relaxed); }
    GuitarParams guitar[kChannels];
    // Pad (FFT-built loops of wide partials) channel, settings in pad[ch]
    void SetPad(int ch);
    bool IsPad(int ch) const { return ch >= 0 && ch < kChannels && padMode_[ch].load(std::memory_order_relaxed); }
    PadParams pad[kChannels];
    // One (a Synth1-style synth on oxo_synth2's engine: plays .sy1 patches), settings in one[ch]
    void SetOne(int ch);
    bool IsOne(int ch) const { return ch >= 0 && ch < kChannels && oneMode_[ch].load(std::memory_order_relaxed); }
    OneParams one[kChannels];
    // Wavetable 2 (warps, sub / noise, two filters, three envelopes, two LFOs, a mod matrix), settings in wt2[ch]
    void SetWt2(int ch);
    void SetWt2Table(int ch, int osc, std::shared_ptr<const Wavetable> t); // osc 0 = A, 1 = B
    bool IsWt2(int ch) const { return ch >= 0 && ch < kChannels && wt2Mode_[ch].load(std::memory_order_relaxed); }
    Wt2Params wt2[kChannels];
    // Squee (three oscillators on 75 waves, a 4-pole filter, four envelopes, three LFOs; loads .syx program dumps), settings in squee[ch]
    void SetSquee(int ch);
    bool IsSquee(int ch) const { return ch >= 0 && ch < kChannels && squeeMode_[ch].load(std::memory_order_relaxed); }
    SqueeParams squee[kChannels];
    // Acid (bass-line synth) channel, settings in acid[ch]
    void SetAcidSynth(int ch);
    bool IsAcid(int ch) const { return ch >= 0 && ch < kChannels && acidMode_[ch].load(std::memory_order_relaxed); }
    AcidParams acid[kChannels];
    // Oldtimer (three-oscillator mono synth) channel, settings in old[ch]
    void SetOldtimer(int ch);
    bool IsOldtimer(int ch) const { return ch >= 0 && ch < kChannels && oldMode_[ch].load(std::memory_order_relaxed); }
    OldParams old[kChannels];
    // Noise Generator channel, settings in ngen[ch]
    void SetNoiseGen(int ch);
    bool IsNoiseGen(int ch) const { return ch >= 0 && ch < kChannels && ngenMode_[ch].load(std::memory_order_relaxed); }
    NoiseGenParams ngen[kChannels];
    // Chip (4-bit sound chip) channel, settings in chip[ch]
    void SetChip(int ch);
    bool IsChip(int ch) const { return ch >= 0 && ch < kChannels && chipMode_[ch].load(std::memory_order_relaxed); }
    ChipParams chip[kChannels];
    // Drum Sampler channel: 16 sample pads (settings in dsamp[ch], the samples via SetDrumPads)
    void SetDrumSampler(int ch);
    bool IsDrumSampler(int ch) const { return ch >= 0 && ch < kChannels && dsampMode_[ch].load(std::memory_order_relaxed); }
    DrumSamplerParams dsamp[kChannels];
    // the master Pitch (the mixer's master knob): every instrument N semitones (-12..12, cents) up /
    // down, the tempo kept; synths by their bend, samples played faster / slower (not Audio Clips)
    std::atomic<float> masterPitch{0};
    void SetDrumPads(int ch, std::shared_ptr<const DrumPadSet> pads); // UI thread; the audio side gets it under the lock
    std::shared_ptr<const DrumPadSet> DrumPads(int ch) const { return ch >= 0 && ch < kChannels ? uiPads_[ch] : nullptr; }
    // Granular channel: a sample as a cloud of grains (settings in gran[ch], the sample via SetGranularSample)
    void SetGranular(int ch);
    bool IsGranular(int ch) const { return ch >= 0 && ch < kChannels && granMode_[ch].load(std::memory_order_relaxed); }
    GranularParams gran[kChannels];
    void SetGranularSample(int ch, std::shared_ptr<const SampleData> s); // UI thread; the audio side under the lock
    std::shared_ptr<const SampleData> GranularSample(int ch) const { return ch >= 0 && ch < kChannels ? uiGran_[ch] : nullptr; }
    float GranularPosition(int ch) const { return ch >= 0 && ch < kChannels ? granSynths_[ch].ShownPosition() : -1.f; }
    // Additive channel: 16 sine partials (settings in additive[ch])
    void SetAdditive(int ch);
    bool IsAdditive(int ch) const { return ch >= 0 && ch < kChannels && addMode_[ch].load(std::memory_order_relaxed); }
    AdditiveParams additive[kChannels];
    // Spectral channel: a painted picture of the sound (settings and the picture in spectral[ch])
    void SetSpectral(int ch);
    bool IsSpectral(int ch) const { return ch >= 0 && ch < kChannels && spcMode_[ch].load(std::memory_order_relaxed); }
    SpectralParams spectral[kChannels];
    float SpectralPosition(int ch, int voice) const { return ch >= 0 && ch < kChannels ? spcSynths_[ch].ShownPosition(voice) : -1.f; }
    // Vocal channel: MBROLA sings Sounds at the notes (settings in vocal[ch], the voice via SetVocalVoice)
    void SetVocal(int ch);
    bool IsVocal(int ch) const { return ch >= 0 && ch < kChannels && vocalMode_[ch].load(std::memory_order_relaxed); }
    VocalParams vocal[kChannels];
    bool SetVocalVoice(int ch, const std::string& path, std::string& error); // UI thread ("" = none)
    std::string VocalVoice(int ch) const;    // its path
    // an Empty channel: no instrument (its effects, fader and sends still run: e.g. for routed Audio Clips)
    void SetEmptyChannel(int ch);
    bool IsEmptyChannel(int ch) const { return ch >= 0 && ch < kChannels && emptyMode_[ch].load(std::memory_order_relaxed); }
    // Drum Synth channel: 16 synthesized pads, their settings in drum[ch] (read live by the audio thread)
    void SetDrumSynth(int ch);
    bool IsDrumSynth(int ch) const { return ch >= 0 && ch < kChannels && drumMode_[ch].load(std::memory_order_relaxed); }
    DrumKit drum[kChannels];
    // any of the built-in synths (HexWave, wavetable, FM, Mono): not a SoundFont / sample channel
    // Slicer channel (settings in slicer[ch], the sliced loop via SetSlices); like the synths,
    // presets and samples switch it off.
    void SetSlicer(int ch);
    bool IsSlicer(int ch) const { return ch >= 0 && ch < kChannels && slicerMode_[ch].load(std::memory_order_relaxed); }
    SlicerParams slicer[kChannels];
    void SetSlices(int ch, std::shared_ptr<const SliceSet> set); // UI thread; the audio side gets it under the lock
    std::shared_ptr<const SliceSet> Slices(int ch) const { return ch >= 0 && ch < kChannels ? uiSlices_[ch] : nullptr; }
    bool IsSynth(int ch) const { return IsHexSynth(ch) || IsWavetable(ch) || IsDexed(ch) || IsMono(ch) || IsSlicer(ch) || IsDrumSynth(ch) || IsString(ch) || IsAcid(ch) || IsOldtimer(ch) || IsNoiseGen(ch) || IsChip(ch) || IsDrumSampler(ch) || IsVocal(ch) || IsGranular(ch) || IsAdditive(ch) || IsSpectral(ch) || IsGuitar(ch) || IsPad(ch) || IsOne(ch) || IsWt2(ch) || IsSquee(ch); }
    // Wavetable synth channel (settings in wt[ch]); the tables are loaded by the caller (WavetableGet).
    void SetWavetableSynth(int ch);
    void SetWavetable(int ch, int osc, std::shared_ptr<const Wavetable> t); // osc 0 = A, 1 = B
    bool IsWavetable(int ch) const { return ch >= 0 && ch < kChannels && wtMode_[ch].load(std::memory_order_relaxed); }
    WtParams wt[kChannels];
    // Dexed channel (settings and the DX7 voice in dexed[ch]; after changing .voice: SendDexedVoice).
    void SetDexed(int ch);
    void SendDexedVoice(int ch);
    bool IsDexed(int ch) const { return ch >= 0 && ch < kChannels && dexedMode_[ch].load(std::memory_order_relaxed); }
    DexedParams dexed[kChannels];


    // A sampler channel may be empty (no sample chosen yet): it plays nothing.
    void SetEmptySampler(int ch);
    bool IsSampler(int ch) const { return ch >= 0 && ch < kChannels && samplerMode_[ch].load(std::memory_order_relaxed); }
    std::shared_ptr<const SampleData> ChannelSample(int ch) const { return ch >= 0 && ch < kChannels ? uiSample_[ch] : nullptr; }
    std::string ChannelName(int ch) const; // sample name or preset name ("---" if none)
    SamplerParams sampler[kChannels];

    // Insert effects per channel, run before the fader; chain kMasterFx runs on the master bus
    // before the master fader (UI thread). The UI thread is the only one that changes a chain,
    // so it may read chains without locking.
    // would a Route on channel `dst` taking notes from `src` close a loop (src is dst, or is fed from it)?
    bool NoteRouteLoops(int dst, int src) const;
    int FxCount(int ch) const { return ch >= 0 && ch < kFxChains ? int(fx_[ch].size()) : 0; }
    Effect* Fx(int ch, int i) const { return i >= 0 && i < FxCount(ch) ? fx_[ch][i].get() : nullptr; }
    // Note effects always come first in a chain (they feed the instrument); AddFx keeps them
    // there and refuses them on the master. at = insert position (-1 = end of its section).
    Effect* AddFx(int ch, const std::string& type, int at = -1); // nullptr if full / unknown / not allowed
    void RemoveFx(int ch, int i);
    bool MoveFx(int ch, int i, int delta); // only within its section (note / audio)
    int NoteFxCount(int ch) const; // with the modulators (they come first)
    int ModFxCount(int ch) const;
    // a target's slider (0..1) set now, from the UI thread (a modulator giving it back): the parameter
    // atomics are written directly (as automation does)
    void SetNormNow(int kind, int ch, int index, int param, float v);
    void ClearFx(int ch);
    int FxRevision() const { return fxRev_; } // bumped on every chain change

    // Sidechain effects in the song (UI thread), for the Compressor's dropdown.
    struct SidechainInfo { int id, chain, index; };
    std::vector<SidechainInfo> Sidechains() const;
    void ResetSidechainIds() { nextSidechainId_ = 1; } // new song: numbering starts again

    // Channel state as applied by the audio thread (resolved after preset fallback).
    int ChannelBank(int ch) const { return chBank_[ch].load(); }
    int ChannelProgram(int ch) const { return chProgram_[ch].load(); }
    // Requested preset (applied by the audio thread a moment later; stable right after a load).
    int RequestedBank(int ch) const { return wantBank_[ch].load(); }
    int RequestedProgram(int ch) const { return wantProgram_[ch].load(); }
    // Velocity of each held key (0 = up) — for keyboard display.
    int KeyVelocity(int ch, int key) const { return keys_[ch][key].load(std::memory_order_relaxed); }
    // Incremented on every note-on of the channel (activity LEDs).
    unsigned NoteCounter(int ch) const { return noteCount_[ch].load(std::memory_order_relaxed); }

    // Sequencer / transport (any thread).
    void SetSequence(std::shared_ptr<const Sequence> seq);
    void Play();
    void Pause();
    void Stop();                  // pause + rewind

    // The Keyboard window's MIDI recorder (a looper with its own clock at the tempo; audio thread):
    // Rec records the live notes of one channel (the keys, MIDI) for Len beats, the metronome clicking;
    // Play / Stop plays them back to that channel (through its note effects). Options: start on the
    // first note (else at once), play after recording, loop the playback, Rec while playing overdubs.
    enum { kLoopIdle, kLoopArmed, kLoopRecording, kLoopPlaying, kLoopOverdub };
    enum { kLoopRec = 1, kLoopPlayStop, kLoopClear };
    struct LoopNote { double beat; bool on; uint8_t key, vel; };
    void LooperCommand(int cmd) { loopCmd_.store(cmd, std::memory_order_relaxed); }
    void SetLooper(int ch, double lenBeats, bool startOnNote, bool autoPlay, bool loop, bool overdub);
    int LooperState() const { return loopState_.load(std::memory_order_relaxed); }
    double LooperPos() const { return loopPosShown_.load(std::memory_order_relaxed); }
    int LooperCount() const { return loopCount_.load(std::memory_order_relaxed); }
    double LooperLen() const { return loopLen_.load(std::memory_order_relaxed); }
    std::vector<LoopNote> LooperNotes(); // a copy (UI thread)
    // Recording what plays (the Audio Clips window's Rec): the master output after its effects and
    // fader (not the metronome), into a ring the UI empties every frame (DrainCapture).
    void StartCapture();                     // UI thread
    void StopCapture();
    bool Capturing() const { return capOn_.load(std::memory_order_relaxed); }
    size_t DrainCapture(std::vector<float>& to); // appends what came since (interleaved stereo); frames
    float CapturePeak() const { return capPeak_.load(std::memory_order_relaxed); }
    // Play history: every live note (keys, MIDI in) is kept, always, in a ring of the last
    // kHistMax note-ons / offs. PlayHistory: those of the last `seconds`, times in seconds before now.
    struct HistNote { double ago; bool on; uint8_t ch, key, vel; };
    std::vector<HistNote> PlayHistory(double seconds); // UI thread
    void Locate(double beat);
    bool Playing() const { return playing_.load(); }
    double Position() const { return position_.load(std::memory_order_relaxed); }
    void SetBpm(double bpm) { bpm_ = bpm; }
    double Bpm() const { return bpm_.load(); }
    // Live notes are captured with their song position while recording and playing.
    void SetRecording(bool on) { recording_ = on; }
    // Metronome: a click on every beat while playing (higher on the first beat of each 4/4 bar),
    // added after the master fader and effects.
    void SetMetronome(bool on) { metronome_ = on; }
    void SetMetronomeVolume(float v) { metronomeVolume_ = std::clamp(v, 0.f, 1.f); } // 0..1
    float MetronomeVolume() const { return metronomeVolume_.load(); }
    bool Metronome() const { return metronome_.load(); }
    bool Recording() const { return recording_.load(); }
    void TakeRecorded(std::vector<RecEvent>& out);

    Strip strip[kChannels];
    Strip master;
    // Send buses: bus b (0-based) sums the channels' send[b], runs its
    // effect chain (kBusFx + b), then its fader / pan / mute into the master. Buses 0..Buses()-1 exist.
    Strip bus[kMaxBuses];
    int Buses() const { return buses_.load(); }
    bool AddBus();        // false when all kMaxBuses exist
    void RemoveLastBus(); // its effects go, sends to it are cleared
    void SetBuses(int n); // song load / new song (effects of removed buses are cleared)

    bool AudioOk() const { return audioOk_; }
    const std::string& AudioInfo() const { return audioInfo_; }
    int SampleRate() const { return sampleRate_; }
    int ActiveVoices() const { return voices_.load(std::memory_order_relaxed); }
    float CpuLoad() const { return cpu_.load(std::memory_order_relaxed); } // 0..1 of the period

private:
    enum class Ev : uint8_t { NoteOn, NoteOff, CC, Bend, Program, Panic };
    struct Event { Ev type; uint8_t ch; int a, b, c; };

    void push(const Event& e);
    void record(bool on, int ch, int key, int vel);
    void sequence(int frames);
    void automate(double beat); // the lanes at this song position (audio thread)
    void seqNoteOn(const SeqNote& n, double offAt);
    void seqAllOff();
    void audioThread(::_snd_pcm* pcm, bool isFloat);
    void render(float* out, int frames); // interleaved stereo
    void apply(const Event& e);
    void applyProgram(int ch, int bank, int program);
    void setupInstance(tsf* t, int ch);
    void chNoteOn(int ch, int key, int vel);  // into the channel's note effects (or straight to the instrument), synthMutex_ held
    void chNoteOff(int ch, int key);
    void instNoteOn(int ch, int key, int vel, int from = -1, float glideMs = 0); // the instrument itself
    void instNoteOff(int ch, int key);
    void runNoteFx(int frames, const FxContext& ctx); // once per block, after the sequencer
    void sfGlide(int ch, int frames);                 // SoundFont glide: pitch wheel towards the target
    void sfWheel(int ch);
    void sfEnvelope(tsf* t, int ch); // a custom ADSR onto the voices the last note-on started

    // synth (guarded by synthMutex_: audio thread while rendering, UI while swapping)
    std::mutex synthMutex_;
    std::array<tsf*, kChannels> synth_{};
    std::shared_ptr<const SoundFontFile> uiSf_[kChannels];                 // UI side: the channel's file
    std::map<std::string, std::weak_ptr<const SoundFontFile>> sfCache_;  // loaded files by path (UI thread)
    std::string defaultSf_;
    std::array<Sampler, kChannels> samplers_;                   // audio side, guarded by synthMutex_
    std::shared_ptr<const SampleData> uiSample_[kChannels];     // UI side copy
    std::atomic<bool> samplerMode_[kChannels] = {};             // sampler channel (with or without a sample)
    std::atomic<bool> hexMode_[kChannels] = {};                 // HexWave synth channel
    HexSynth hexSynths_[kChannels];                             // audio side, guarded by synthMutex_
    std::atomic<bool> monoMode_[kChannels] = {};                // Mono synth channel
    MonoSynth monoSynths_[kChannels];                           // audio side, guarded by synthMutex_
    std::atomic<bool> stringMode_[kChannels] = {};              // String channel
    StringSynth stringSynths_[kChannels];
    std::atomic<bool> guitarMode_[kChannels] = {};              // Guitar channel
    GuitarSynth guitarSynths_[kChannels];
    std::atomic<bool> padMode_[kChannels] = {};                 // Pad channel
    PadSynth padSynths_[kChannels];
    std::atomic<bool> oneMode_[kChannels] = {};                 // One channel
    OneSynth oneSynths_[kChannels];
    std::atomic<bool> wt2Mode_[kChannels] = {};                 // Wavetable 2 channel
    Wt2Synth wt2Synths_[kChannels];
    std::atomic<bool> squeeMode_[kChannels] = {};               // Squee channel
    SqueeSynth squeeSynths_[kChannels];
    std::atomic<bool> acidMode_[kChannels] = {};                // Acid channel
    AcidSynth acidSynths_[kChannels];
    std::atomic<bool> oldMode_[kChannels] = {};                 // Oldtimer channel
    OldSynth oldSynths_[kChannels];
    std::atomic<bool> ngenMode_[kChannels] = {};                // Noise Generator channel
    NoiseGenSynth ngenSynths_[kChannels];
    std::atomic<bool> chipMode_[kChannels] = {};                // Chip channel
    ChipSynth chipSynths_[kChannels];
    std::atomic<bool> dsampMode_[kChannels] = {};               // Drum Sampler channel
    DrumSamplerSynth dsampSynths_[kChannels];
    std::shared_ptr<const DrumPadSet> uiPads_[kChannels];       // UI side copy
    std::atomic<bool> granMode_[kChannels] = {};                // Granular channel
    GranularSynth granSynths_[kChannels];
    std::shared_ptr<const SampleData> uiGran_[kChannels];       // UI side copy
    std::atomic<bool> addMode_[kChannels] = {};                 // Additive channel
    AdditiveSynth addSynths_[kChannels];
    std::atomic<bool> spcMode_[kChannels] = {};                 // Spectral channel
    SpectralSynth spcSynths_[kChannels];
    std::atomic<bool> vocalMode_[kChannels] = {};               // Vocal channel
    std::unique_ptr<VocalSynth> vocalSynths_[kChannels];        // made on first use (its buffers, its thread)
    void makeVocal(int ch);
    std::atomic<bool> offline_{false};
    static constexpr uint64_t kCapRing = 1u << 20; // frames (~22 s at 48 kHz: the UI empties it far sooner)
    std::vector<float> capRing_;
    std::atomic<uint64_t> capWritten_{0};
    uint64_t capRead_ = 0;
    std::atomic<bool> capOn_{false};
    std::atomic<float> capPeak_{0}; // ExportWav renders (no device: instruments may wait for their own threads)
    std::atomic<bool> emptyMode_[kChannels] = {};               // Empty channel (no instrument)                       // audio side (delay lines made on first use)
    std::atomic<bool> drumMode_[kChannels] = {};                // Drum Synth channel
    std::unique_ptr<DrumSynth> drumSynths_[kChannels];          // made on first use; audio side, guarded by synthMutex_
    std::atomic<bool> slicerMode_[kChannels] = {};              // Slicer channel
    SlicerSynth slicerSynths_[kChannels];                       // audio side, guarded by synthMutex_
    std::shared_ptr<const SliceSet> uiSlices_[kChannels];       // UI side copy
    std::atomic<bool> wtMode_[kChannels] = {};                  // wavetable synth channel
    WtSynth wtSynths_[kChannels];                               // audio side, guarded by synthMutex_
    std::atomic<bool> dexedMode_[kChannels] = {};               // Dexed channel
    std::unique_ptr<DexedSynth> dexedSynths_[kChannels];        // created on first use; guarded by synthMutex_
    std::vector<std::unique_ptr<Effect>> fx_[kFxChains];         // + master + buses; changed under synthMutex_
    std::atomic<int> buses_{0};
    std::atomic<bool> metronome_{false};
    std::atomic<float> metronomeVolume_{.7f};
    std::string device_ = "default";
    int bufferMs_ = 20;
    std::shared_ptr<const SampleData> preview_, uiPreview_; // audio side (under the lock) / UI side
    double previewPos_ = 0;
    std::atomic<bool> previewOn_{false};
    struct Click { int offset; bool accent; };
    Click clicks_[16];   // this block's beats (sequence -> render)
    int nClicks_ = 0;
    // the MIDI recorder (audio thread; LooperNotes copies under synthMutex_)
    void looper(int frames);
    void loopCapture(bool on, int ch, int key, int vel); // a live note (apply)
    void loopRelease();                                  // its playback's sounding keys off
    static constexpr int kLoopMax = 4096;
    struct HistEv { int64_t t; bool on; uint8_t ch, key, vel; };
    static constexpr int kHistMax = 1 << 16; // ~32000 notes: hours of playing
    std::vector<HistEv> hist_ = std::vector<HistEv>(kHistMax); // synthMutex_
    int64_t histN_ = 0, histClock_ = 0;      // events written so far, samples rendered
    void histAdd(bool on, int ch, int key, int vel)
    {
        hist_[size_t(histN_ & (kHistMax - 1))] = {histClock_, on, uint8_t(ch), uint8_t(key & 127), uint8_t(std::clamp(vel, 0, 127))};
        ++histN_;
    }
    LoopNote loop_[kLoopMax];
    int loopN_ = 0;
    std::atomic<int> loopCmd_{0}, loopState_{kLoopIdle}, loopCount_{0}, loopCh_{0};
    std::atomic<double> loopLen_{16}, loopPosShown_{0};
    std::atomic<bool> loopFirst_{true}, loopAuto_{true}, loopLoop_{true}, loopOver_{true};
    double loopPos_ = 0;
    int loopPlayCh_ = -1;            // the channel its playback sounds on
    bool loopSounding_[128] = {};    // keys its playback holds
    bool loopHeld_[128] = {};        // keys held while recording
    float clickPhase_ = 0, clickInc_ = 0, clickEnv_ = 0, clickAmp_ = 0;
    std::vector<float> busBuf_[kMaxBuses];
    int fxRev_ = 0;
    int nextSidechainId_ = 1;     // IDs are not reused while a song is open
    // note effects (audio thread)
    NoteBuf noteIn_[kChannels], noteA_, noteB_, noteC_;
    std::vector<NoteBuf> noteTap_ = std::vector<NoteBuf>(size_t(kChannels) * kNoteTaps); // Route: [channel * kNoteTaps + tap]
    float fxBend_[kChannels] = {}; // the note effects' pitch bend (semitones)
    float levels_[kChannels] = {}; // each channel's last block, RMS after its effects (the Follower)
    void modulate(int frames, const FxContext& ctx); // the modulators move their sliders
    template <class Map> void remapModTargets(int ch, Map to);
    // a slider (0..1) of an automation / modulation target; fxOk: the effect at that place is the right one
    template <class FxOk> void setNorm(int kind, int ch, int index, int param, float v, FxOk fxOk);
    void applyBend(int ch);        // the user's wheel + the note effects' bend, to the instruments
    int noteFxSig_[kChannels] = {}; // active note effects last block (a change resets them, notes off)
    bool noteFxOn_[kChannels] = {};
    // SoundFont glide: one tsf note bent by the pitch wheel (range +-24 semitones)
    int sfBase_[kChannels], sfLogical_[kChannels];
    float masterPitchOn_ = 0; // the master Pitch the instruments have now (audio thread)
    int pitchCheck_ = 0;
    bool pitchWasOn_ = false;
    float sfOff_[kChannels] = {}, sfTarget_[kChannels] = {}, sfRate_[kChannels] = {}, userBend_[kChannels] = {};
    uint64_t block_ = 0;          // audio block counter (audio thread)

    // pending events
    std::mutex queueMutex_;
    std::vector<Event> queue_, work_;

    std::atomic<int> chBank_[kChannels], chProgram_[kChannels];
    std::atomic<int> wantBank_[kChannels], wantProgram_[kChannels]; // requested (re-applied on reload)
    std::atomic<uint8_t> keys_[kChannels][128];
    std::atomic<unsigned> noteCount_[kChannels];

    std::thread thread_;
    std::atomic<bool> running_{false};
    bool audioOk_ = false;
    std::string audioInfo_ = "NO AUDIO";
    int sampleRate_ = 48000;
    std::atomic<int> voices_{0};
    std::atomic<float> cpu_{0.f};
    std::vector<float> chBuf_;
    std::vector<float> tap_[kChannels];          // each channel's audio after its effects (FxContext::taps)
    const float* tapPtr_[kChannels] = {};
    std::vector<float> in_[kChannels];           // a channel's input from routed Audio Clips (this block)
    bool hasIn_[kChannels] = {};

    // sequencer
    std::mutex seqMutex_;
    std::shared_ptr<const Sequence> seqNext_; // published by the UI
    std::shared_ptr<const Sequence> seq_;     // audio thread
    std::atomic<bool> playing_{false}, recording_{false};
    std::atomic<double> position_{0}, bpm_{120};
    std::atomic<double> seekTo_{-1};
    double elapsed_ = 0; // monotonic beats, for note-offs across loops
    struct Active { uint8_t ch, key; double offAt; };
    std::vector<Active> active_;
    std::mutex recMutex_;
    std::vector<RecEvent> recorded_;
};

Engine& Audio();

// Fader position (0..1) <-> linear gain. 0.8 = 0 dB, 1.0 = +6 dB.
// Default GM program of a rack channel (the drum channel uses bank 128).

float FaderToGain(float pos);
float GainToFader(float gain);
float GainToDb(float gain);

} // namespace daw
