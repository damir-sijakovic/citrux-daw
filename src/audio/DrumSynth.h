#pragma once
// Drum Synth: a drum machine of 16 synthesized sounds ("pads"), built on the DSP of Geonkick
// (Iurie Nistor, GPL-3, vendor/geonkick-main). Each pad's sound is a Geonkick percussion preset
// (oscillators with amplitude / pitch / filter envelopes, noise, distortion), rendered by
// Geonkick's worker into a buffer whenever it changes; a note plays the pad on its key.
// Sounds load from Geonkick's .gkick (one sound) and .gkit (a kit) files; the song keeps each
// pad's preset text, so it does not need the files later.
//   per pad: Key, Level, Tune (all oscillators), Length, Cutoff (a low pass over the sound;
//   the top = off), Drive (more distortion), Choke group, Playback (full length / note off /
//   cut by the next hit), Mute.
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <memory>
#include <string>
#include <vector>

struct geonkick;

namespace daw {

struct Json;

struct DrumPadParams {
    enum { kKey, kLevel, kTune, kLength, kCutoff, kDrive, kChoke, kPlayback, kMute, kCount };
    static const std::vector<ParamInfo>& Params();
};

struct DrumPad {
    bool used = false;
    std::string name;  // shown on the pad
    std::string json;  // the sound: a Geonkick percussion object, compact
    float p[DrumPadParams::kCount] = {};
    float Get(int i) const { return p[i]; }
    void Set(int i, float v); // clamped
};

// The pads of one channel (UI thread).
struct DrumKit {
    static constexpr int kPads = 16;
    std::string name = "Empty kit";
    DrumPad pad[kPads];
    int selected = 0;
    DrumKit();
    void Reset(); // empty pads, keys 36..51
};

// Loads a .gkick into one pad, or a .gkit into the kit (its sounds on pads 1..n, keys 36 up).
bool LoadDrumSoundFile(const std::string& path, DrumPad& pad, std::string& error);
bool LoadDrumKitFile(const std::string& path, DrumKit& kit, std::string& error);

class DrumSynth {
public:
    ~DrumSynth();
    bool Create(int rate);                       // UI thread
    void Apply(int index, const DrumPad& pad);   // UI thread: the pad's sound and settings into the DSP
    // audio thread
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void Kill() { silent_ = true; }              // silence what plays (Geonkick has no stop: mute the output until a new note)
    int Active() const { return sinceNote_ < holdFrames_ ? 1 : 0; }
    void Render(float* out, int frames);         // adds into interleaved stereo

private:
    struct geonkick* k_ = nullptr;
    static constexpr int kChunk = 256;
    float l_[kChunk] = {}, r_[kChunk] = {}, junk_[kChunk] = {};
    float* outs_[64] = {};
    bool silent_ = false;
    int64_t sinceNote_ = 1 << 30, holdFrames_ = 48000 * 5;
};

} // namespace daw
