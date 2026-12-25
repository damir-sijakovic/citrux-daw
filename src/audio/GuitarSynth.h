/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 *
 * Copyright (C) 2004 C. Lawrence Zitnick III <larryz@microsoft.com>
 * Copyright (C) 2010 Hermann Seib <him@hermannseib.com>
 * Copyright (C) 2014 Asseca <http://www.asseca.org/revitar.html>
 * Copyright (C) 2015 Markus Kitsinger (SwooshyCueb) <root@swooshalicio.us>
 *
 * Modified for Citrux: the synthesis of Revitar 2 (https://github.com/SwooshyCueb/Revitar2)
 * without the VST, Windows and editor code; parameters in Citrux's units; sample-rate scaling of
 * the body, damping and vibrato.
 */
#pragma once
// Guitar: Revitar 2's physically modelled guitar. Six strings, each a chain of up to 120 masses
// joined by springs; a pick pulls a string and lets go; bridge, string and palm damping; frets the
// string slaps against; a pickup reads three points of each string; the strings' motion drives a
// body of 20 resonances, and the body and the strings feed back into each other (sympathetic).
// Play modes: Poly (any free string), Mono (one string: slides between notes, or hammer-ons when
// Slide is under 20%), Chord (a key strums a chord shape on all six strings, up, down or
// alternating, at a speed that follows the tempo).
#include "audio/Effects.h" // ParamInfo
#include <atomic>
#include <string>
#include <vector>

namespace daw {

struct GuitarParams {
    enum {
        kPickPos, kPickWidth, kPickStiff, kPickSpeed, kPickNoise, kPickVolume,
        kStringType, kStringDamp, kBridgeDamp, kPalm, kPalmPos, kSlap, kSustain, kTuning,
        kBody, kBodyLevel, kSympathetic, kPickup,
        kMode, kSlide, kVibrato, kVibratoRate,
        kChordSet, kChord, kStrumSpeed, kStrum,
        kVolume,
        kCount
    };
    // UI tabs: Pick, String, Body, Play, Chord (Volume is under Body)
    static constexpr int kFirstString = kStringType, kFirstBody = kBody, kFirstPlay = kMode,
                         kFirstChord = kChordSet;

    GuitarParams() { Reset(); }
    static const std::vector<ParamInfo>& Params();
    float Get(int i) const { return p_[i].load(std::memory_order_relaxed); }
    void Set(int i, float v); // clamped
    void Reset();

    std::string presetName = "INIT"; // UI thread: the preset's name (shown, saved with the song)
    std::string presetFile;          // UI thread: the .preset it came from (< > step through its folder)

private:
    std::atomic<float> p_[kCount];
};

class GuitarSynth {
public:
    GuitarSynth();
    void SetParams(const GuitarParams* p) { params_ = p; }
    void NoteOn(int key, float velocity); // velocity 0..1
    void NoteOff(int key);
    void ReleaseAll();
    void Kill();
    void SetBend(float semitones);
    int Active() const { return shutDown_ ? 0 : 1; }
    void Render(float* out, int frames, int rate, double bpm); // adds into interleaved stereo; bpm: the strum speed

    static constexpr int kPoints = 120, kStrings = 6, kQueue = 1000, kSlideNotes = 300,
                         kReson = 20, kBodies = 6, kRandom = 5000;

private:
    struct Prog { // the current parameters in Revitar's 0..1 form
        float knob[15];
        float mono, chordOn, sustain, pickNoise, chordSwitch, body, pickPos, pickupPos, pickWidth,
            pickStiff, palmPos, absRel;
        int chord;
    };
    void readParams();
    void setRate(int rate);
    float computeRate(int s, int note, float tune);
    void noteOn(int note, int velocity, int delta, int s, int hammer);
    void turnOffNote(int s);
    void turnOff();
    void updateNewNotes(int s);
    void turnOffNotes(int s);
    void doPluck(int s);
    float bodyResonance(float in);
    float rnd() { float r = random_[randomCt_]; if (++randomCt_ >= kRandom) randomCt_ = 0; return r; }

    const GuitarParams* params_ = nullptr;
    Prog prog_{};
    int mode_ = -1; // the play mode last seen (a change stops the strings, as in Revitar)
    int rate_ = 0;
    float rateMult_ = 1; // 44100 / rate
    float bpm_ = 120;

    float freqtab_[128];
    float freqRate_[kPoints];
    float random_[kRandom];
    int randomCt_ = 0;
    float pickNoiseWave_[15];
    int tune_[kStrings] = {40, 45, 50, 55, 59, 64}; // EADGBE

    float pos_[kStrings][kPoints], vel_[kStrings][kPoints];
    int pullCt_[kStrings][kPoints][2];
    int numPoints_[kStrings];
    bool noteOn_[kStrings], turningOff_[kStrings], slideFinished_[kStrings];
    int noteOffFade_[kStrings], typeOffset_[kStrings], typeOffsetPull_[kStrings];
    float rateS_[kStrings], rateReal_[kStrings];
    int computeCt_[kStrings];
    float velocity_[kStrings], midiVelocity_[kStrings];
    float dampBridge_[kStrings], dampPalm_[kStrings];
    float pickUpDiff_[kStrings][2];
    float left_[kStrings], right_[kStrings], leftDel_[kStrings], rightDel_[kStrings];
    int leftCt_[kStrings], rightCt_[kStrings];
    float pickStiff_[kStrings], startBend_[kStrings], vibratoS_[kStrings];
    int queue_[kStrings][kQueue][4]; // delay, note, velocity, pick (0 slide, 1 pick, 2 hammer)
    int noteCt_[kStrings];
    int pluck_[kStrings], pickUp_[kStrings], note_[kStrings], midiNote_[kStrings], pick_[kStrings];
    float pickPos_[kStrings], pickAdd_[kStrings];
    int slideNoteCt_[kStrings], curSlideNoteCt_[kStrings];
    int slideNote_[kStrings][kSlideNotes], slideLength_[kStrings][kSlideNotes];
    int firstChordNotes_[kStrings], currentChordNotes_[kStrings];

    float dampString_ = 0, slap_ = -5;
    float pickNoise_ = 0, pickNoiseRate_ = 0, pickAmp_ = 0;
    float bendRate_ = 1, bendDest_ = 1;
    float vibratoAmp_ = .0001f, vibratoAdd_ = 0, vibratoPos_ = 0, vibratoCtAll_ = 0;
    int vibratoCt_ = 0;
    bool vibratoUp_ = false;
    float currentPan_ = .5f;
    int down_ = 1, currentChordNote_ = -1, firstChordNote_ = -1, monoNote_ = -1;
    bool forceOff_ = false, shutDown_ = true;
    int sampleCt_ = 0;
    float volLast_ = 0, bodyLast_ = 0;

    float resonDrag_[kBodies], resonPos_[kReson], resonVel_[kReson];
    float resonRate_[kBodies][kReson], resonVol_[kBodies][kReson];
    int bodyIdx_ = 0, lastBodyIdx_ = 0, bodyCt_ = 0;
    float bodyDel_ = 0, lastResOut_ = 0;
};

} // namespace daw
