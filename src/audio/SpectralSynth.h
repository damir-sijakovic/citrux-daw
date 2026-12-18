#pragma once
// Spectral: a sound painted as a picture. Left to right is time (one sweep takes Length), bottom to
// top is pitch (the bottom row is the note played, the top Range octaves above), brightness is
// loudness (48 dB from the faintest dot to white). Each painted row is a sine (Tone / Noise blends
// it into a narrow band of noise); a note reads the picture column by column, fading smoothly
// between them, so every key plays the same picture from its own pitch. Loop Off (the picture
// once), Whole (round and round) or Section (Loop start .. Loop end while the key is held, then on
// to the end). Harmonic snap: a row within half a row of the note's harmonic plays it exactly in
// tune (the rows are ~1/4 semitone apart). Then an ADSR, Velocity and Volume. 8 voices; rows above the Nyquist limit are left out.
// Built to grow: new parameters go at the end of the list (old songs keep theirs).
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace daw {

struct SpectralParams {
    static constexpr int kW = 256, kH = 256; // the picture: time columns x pitch rows (row 0 = the bottom)
    enum {
        kSync, kLength, kBeats, kLoop, kLoopStart, kLoopEnd, kRange, kNoise, kSnap,
        kAttack, kDecay, kSustain, kRelease, kVelocity, kVolume, kCount
    };
    enum { kSyncTime, kSyncBeats };
    enum { kLoopOff, kLoopWhole, kLoopSection };

    SpectralParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();             // the defaults and the default picture (a soft organ tone)

    // the picture (any thread; the audio thread reads it)
    uint8_t Px(int x, int y) const { return img_[y * kW + x].load(std::memory_order_relaxed); }
    void SetPx(int x, int y, uint8_t v) { img_[y * kW + x].store(v, std::memory_order_relaxed); }
    void Bump() { rev_.fetch_add(1, std::memory_order_relaxed); } // after drawing: views redraw
    unsigned Revision() const { return rev_.load(std::memory_order_relaxed); }
    void ClearPicture();
    std::vector<uint8_t> Picture() const;           // kW * kH bytes, row 0 first
    void SetPicture(const std::vector<uint8_t>& px); // the same layout (a short one: the rest black)
    // a starting picture: organ, bell, sweep, pad, riser, clear (some also set Loop and Tone / Noise)
    bool SetShape(const std::string& name);
    // the picture as text for the song / preset files (run-length coded, URL-safe base64), and back
    std::string Encode() const;
    bool Decode(const std::string& s);
    // the pitch of a row: semitones above the note
    float RowSemis(int y) const { return float(y) * Get(kRange) * 12.f / float(kH - 1); }

private:
    std::atomic<float> p_[kCount];
    std::atomic<uint8_t> img_[kW * kH];
    std::atomic<unsigned> rev_{0};
};

// One Spectral channel. Audio thread only (Shown*: any thread).
class SpectralSynth {
public:
    static constexpr int kVoices = 8;
    void SetParams(const SpectralParams* p) { params_ = p; }
    void NoteOn(int key, float velocity);
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones) { bend_ = semitones; }
    int Active() const;
    void Render(float* out, int frames, int rate, double bpm); // adds into interleaved stereo
    // the playheads for the canvas: up to kVoices positions 0..1 (-1: none)
    float ShownPosition(int voice) const { return shown_[voice].load(std::memory_order_relaxed); }

private:
    static constexpr int kH = SpectralParams::kH;
    struct Voice {
        int key = 0, stage = 0; // 0 off, 1 attack, 2 decay / sustain, 3 release
        bool held = false;
        float env = 0, vel = 1;
        uint32_t age = 0;
        double pos = 0;                         // through the picture, 0..1
        float re[kH], im[kH];                   // the rows' oscillators (rotating phasors)
        float amp[kH];                          // their levels now
        float noise[kH];                        // Tone / Noise: each row's slow random level
    };
    void start(Voice& v);
    const SpectralParams* params_ = nullptr;
    Voice voices_[kVoices];
    uint32_t counter_ = 0, seed_ = 22222;
    float bend_ = 0;
    std::atomic<float> shown_[kVoices] = {};
};

} // namespace daw
