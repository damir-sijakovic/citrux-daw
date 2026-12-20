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
#include "audio/GuitarSynth.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

namespace daw {

namespace {

constexpr int kNoInfo = -1;
constexpr int kSlideLength = 6250, kNoteFade = 60000, kBodyFade = 300;

// Revitar's chord shapes (frets on the six strings, -1 = not played). Shapes: relative to the key
// played (on the low E string); Keys: each of 24 keys plays a fixed chord.
const int kShapes[24][6] = {
    {0, 2, 2, 1, 0, 0}, {0, 2, 2, 0, 0, 0}, {0, 0, 2, -1, -1, -1}, {0, 2, 2, -1, -1, -1},
    {0, 2, -1, 1, 3, 0}, {0, 2, 1, 1, 0, 0}, {0, 2, -1, 0, 3, 0}, {0, 2, 2, 1, 2, 0},
    {0, 2, 2, 0, 2, 0}, {0, 2, 0, 1, 3, 2}, {0, 2, 1, 1, 0, 2}, {0, 2, 2, 0, 3, 2},
    {-1, 2, 2, 2, 3, 2}, {0, -1, 2, 1, 2, 2}, {-1, 0, 2, 1, 3, 3}, {0, -1, 0, 1, 0, 1},
    {0, 3, 2, 1, 1, -1}, {3, 4, 2, 3, -1, -1}, {0, 0, 2, 2, 2, 0}, {1, 0, 2, 2, 2, 0},
    {3, 0, 2, 2, 2, -1}, {-1, 3, 5, 5, 5, -1}, {-1, 5, 5, 5, 5, -1}, {3, -1, 5, 5, 5, -1},
};
const int kKeyChords[24][6] = {
    {-1, 3, 2, 0, 1, 0}, {-1, -1, 0, 2, 3, 1}, {-1, -1, 0, 2, 3, 2}, {0, 2, 2, 0, 0, 0},
    {0, 2, 2, 1, 0, 0}, {1, 3, 3, 2, 1, 1}, {3, 5, 5, 3, 3, 3}, {3, 2, 0, 0, 0, 3},
    {-1, 0, 2, 2, 1, 0}, {-1, 0, 2, 2, 2, 0}, {-1, 2, 4, 4, 3, 2}, {-1, 2, 4, 4, 4, -1},
    {8, 10, 10, -1, -1, -1}, {9, 11, 11, -1, -1, -1}, {10, 12, 12, -1, -1, -1}, {11, 13, 13, -1, -1, -1},
    {0, 2, 2, -1, -1, -1}, {1, 3, 3, -1, -1, -1}, {2, 4, 4, -1, -1, -1}, {3, 5, 5, -1, -1, -1},
    {4, 6, 6, -1, -1, -1}, {5, 7, 7, -1, -1, -1}, {6, 8, 8, -1, -1, -1}, {7, 9, 9, -1, -1, -1},
};

} // namespace

const std::vector<ParamInfo>& GuitarParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        // Pick
        {"Pick position", K::Linear, 0, 100, 15.7f, "%"},
        {"Pick width", K::Linear, 0, 100, 50, "%"},
        {"Pick stiffness", K::Linear, 0, 100, 50, "%"},
        {"Pick speed", K::Linear, 0, 100, 75, "%"},
        {"Pick noise", K::Toggle, 0, 1, 1},
        {"Pick volume", K::Linear, 0, 100, 19.7f, "%"},
        // String
        {"String type", K::Linear, 0, 100, 50, "%"},
        {"String damping", K::Linear, 0, 100, 60, "%"},
        {"Bridge damping", K::Linear, 0, 100, 40.4f, "%"},
        {"Palm mute", K::Linear, 0, 100, 0, "%"},
        {"Palm position", K::Linear, 0, 100, 30, "%"},
        {"Slap", K::Linear, 0, 100, 16, "%"},
        {"Sustain", K::Toggle, 0, 1, 1},
        {"Tuning", K::Linear, -100, 100, 0, "ct"},
        // Body
        {"Body", K::Choice, 0, 5, 2, "", {"Body 1", "Body 2", "Body 3", "Body 4", "Body 5", "Body 6"}},
        {"Body level", K::Linear, 0, 100, 50, "%"},
        {"Sympathetic", K::Linear, 0, 100, 45, "%"},
        {"Pickup position", K::Linear, 0, 100, 40, "%"},
        // Play
        {"Mode", K::Choice, 0, 2, 0, "", {"Poly", "Mono", "Chord"}},
        {"Slide", K::Linear, 0, 100, 50, "%"},
        {"Vibrato", K::Linear, 0, 100, 10, "%"},
        {"Vibrato rate", K::Linear, 0, 100, 50, "%"},
        // Chord
        {"Chords", K::Choice, 0, 1, 0, "", {"Shapes", "Keys"}},
        {"Chord", K::Choice, 0, 23, 0, "",
         {"Major", "Minor", "Power F", "Power G", "7th", "Major 7th", "Minor 7th", "6th",
          "Minor 6th", "9th", "Major 9th", "Minor 9th", "11th", "6/9", "7+9", "7-9", "Aug", "Dim",
          "Slash A/E", "Slash A/F", "Slash A/G", "Slash C/C", "Slash C/D", "Slash C/G"},
         kChordSet},
        {"Strum speed", K::Linear, 0, 100, 76, "%"},
        {"Strum", K::Choice, 0, 2, 1, "", {"Up", "Alternate", "Down"}},
        // Output
        {"Volume", K::Linear, 0, 100, 50, "%"},
    };
    return ps;
}

void GuitarParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
}

void GuitarParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

GuitarSynth::GuitarSynth()
{
    float k = 1.059463094359f, a = 6.875f * k * k * k; // C, MIDI note 0
    for (int i = 0; i < 128; ++i) { freqtab_[i] = a; a *= k; }
    for (int i = 0; i < kPoints; ++i) freqRate_[i] = 0.000045334114571f * float(i) - 0.000044163570764f;

    std::mt19937 rng(20040101);
    std::uniform_real_distribution<float> u(0, 1);
    float raw[kRandom];
    for (int i = 0; i < kRandom; ++i) raw[i] = (i % 2 ? -.8f : .8f) * u(rng);
    for (int i = 0; i < kRandom; ++i) // filtered noise
        random_[i] = .4f * raw[i] + .2f * raw[(i + 1) % kRandom] + .2f * raw[(i - 1 + kRandom) % kRandom] +
                     .1f * raw[(i + 2) % kRandom] + .1f * raw[(i - 2 + kRandom) % kRandom];

    const float wave[15] = {-.01f, .05f, .1f, .2f, .11f, -.1f, -.3f, -.15f, 0, .2f, .9f, .8f, .1f, -.1f, -.05f};
    std::memcpy(pickNoiseWave_, wave, sizeof wave);

    // the bodies: two sets of resonances (acoustic 1 and 2) at different scales and drags
    const float ac1[kReson] = {77, 117, 126, 137, 148, 190, 221, 285, 314, 372, 375, 382, 406, 438, 481, 511, 527, 530, 609, 618};
    const float ac2[kReson] = {59, 103, 188, 202, 223, 231, 262, 315, 385, 481, 749, 372, 416, 448, 471, 501, 517, 520, 619, 628};
    const float scale[kBodies] = {1.1f, 1.4f, 1.35f, 1.45f, 1.7f, 1.7f};
    const float drag[kBodies] = {1.1f, 1.4f, 3.4f, 4.5f, 9.8f, 33.2f};
    const float vol[kBodies][kReson] = {
        {1, .9f, .06f, .7f, .06f, .4f, .8f, .9f, .02f, .02f, .04f, .03f, .02f, .01f, .01f, .005f, .003f, .001f, .002f, .003f},
        {.1f, .9f, .1f, .1f, .3f, .7f, .8f, .1f, .08f, .09f, .04f, .03f, .008f, .07f, .005f, .05f, .003f, .01f, .002f, .001f},
        {.3f, .4f, .1f, .4f, .2f, .3f, .6f, .6f, .8f, .8f, 0, 0, .1f, 0, .1f, 0, 0, .1f, .2f, .1f},
        {.1f, .01f, .2f, .8f, .9f, .2f, .09f, .4f, .08f, .8f, .04f, .1f, .08f, .17f, .03f, .05f, .03f, .04f, .02f, .01f},
        {.8f, .9f, .1f, .1f, .8f, .7f, .8f, .6f, .8f, .2f, .4f, .8f, .2f, .7f, .3f, .05f, .3f, .1f, .2f, .1f},
        {.3f, .2f, .1f, .4f, .2f, .7f, .6f, .6f, .8f, .2f, .4f, .3f, .1f, .7f, .1f, .05f, .3f, .1f, .2f, .1f},
    };
    for (int j = 0; j < kBodies; ++j) {
        float sum = 0;
        for (int i = 0; i < kReson; ++i) sum += vol[j][i];
        for (int i = 0; i < kReson; ++i) {
            resonRate_[j][i] = (j % 2 ? ac2[i] : ac1[i]) * scale[j] / 1000.f;
            resonVol_[j][i] = vol[j][i] / sum;
        }
        resonDrag_[j] = drag[j];
    }
    Kill();
}

void GuitarSynth::Kill()
{
    for (int s = 0; s < kStrings; ++s) {
        numPoints_[s] = kPoints;
        for (int i = 0; i < kPoints; ++i) { pos_[s][i] = vel_[s][i] = 0; pullCt_[s][i][0] = pullCt_[s][i][1] = 0; }
        note_[s] = midiNote_[s] = tune_[s];
        rateS_[s] = rateReal_[s] = computeRate(s, tune_[s], .5f);
        noteOn_[s] = turningOff_[s] = slideFinished_[s] = false;
        pickUpDiff_[s][0] = pickUpDiff_[s][1] = 0;
        startBend_[s] = vibratoS_[s] = 1;
        pluck_[s] = noteOffFade_[s] = typeOffset_[s] = typeOffsetPull_[s] = computeCt_[s] = 0;
        velocity_[s] = midiVelocity_[s] = 0;
        left_[s] = right_[s] = 1;
        leftDel_[s] = rightDel_[s] = 0;
        leftCt_[s] = rightCt_[s] = 0;
        noteCt_[s] = pick_[s] = 0;
        pickStiff_[s] = .5f;
        pickPos_[s] = pickAdd_[s] = 0;
        firstChordNotes_[s] = currentChordNotes_[s] = kNoInfo;
        slideNoteCt_[s] = curSlideNoteCt_[s] = 0;
        pickUp_[s] = numPoints_[s] - (int(float((numPoints_[s] - 4) / 2) * .4f) + 2);
        dampBridge_[s] = dampPalm_[s] = 0;
    }
    for (int i = 0; i < kReson; ++i) resonPos_[i] = resonVel_[i] = 0;
    vibratoAmp_ = .0001f;
    vibratoCt_ = 0;
    vibratoPos_ = vibratoAdd_ = vibratoCtAll_ = 0;
    vibratoUp_ = false;
    currentPan_ = .5f;
    down_ = 1;
    currentChordNote_ = firstChordNote_ = monoNote_ = kNoInfo;
    pickNoise_ = pickNoiseRate_ = pickAmp_ = 0;
    forceOff_ = false;
    shutDown_ = true;
    sampleCt_ = 0;
    lastBodyIdx_ = bodyCt_ = 0;
    bodyDel_ = lastResOut_ = 0;
}

void GuitarSynth::SetBend(float semitones)
{
    float cents = semitones * 100;
    if (std::fabs(cents) < 1) cents = 0;
    bendDest_ = std::exp(cents * 0.00057762265046662107f);
}

void GuitarSynth::setRate(int rate)
{
    rate_ = rate;
    rateMult_ = 44100.f / float(rate);
}

void GuitarSynth::readParams()
{
    using P = GuitarParams;
    auto g = [&](int i) { return params_->Get(i); };
    auto pc = [&](int i) { return g(i) / 100.f; };
    Prog& p = prog_;
    p.knob[0] = pc(P::kVolume);
    p.knob[1] = pc(P::kBodyLevel);
    p.knob[2] = pc(P::kPickVolume);
    p.knob[3] = .5f + g(P::kTuning) / 200.f;
    p.knob[4] = pc(P::kBridgeDamp);
    p.knob[5] = pc(P::kStringDamp);
    p.knob[6] = pc(P::kVibrato);
    p.knob[7] = pc(P::kVibratoRate);
    p.knob[8] = pc(P::kSympathetic);
    p.knob[9] = pc(P::kSlap);
    p.knob[10] = pc(P::kPickSpeed);
    p.knob[11] = pc(P::kStrumSpeed);
    p.knob[12] = pc(P::kStringType);
    p.knob[13] = pc(P::kPalm);
    p.knob[14] = pc(P::kSlide);
    const int mode = int(g(P::kMode));
    p.mono = mode == 1 ? 1.f : 0.f;
    p.chordOn = mode == 2 ? 1.f : 0.f;
    p.sustain = g(P::kSustain) > .5f ? 1.f : 0.f;
    p.pickNoise = g(P::kPickNoise) > .5f ? 1.f : 0.f;
    p.chordSwitch = g(P::kStrum) / 2.f;
    p.body = g(P::kBody);
    p.pickPos = pc(P::kPickPos);
    p.pickupPos = pc(P::kPickup);
    p.pickWidth = pc(P::kPickWidth);
    p.pickStiff = pc(P::kPickStiff);
    p.palmPos = pc(P::kPalmPos);
    p.absRel = g(P::kChordSet) < .5f ? 1.f : 0.f;
    p.chord = std::clamp(int(g(P::kChord)), 0, 23);
    if (mode != mode_) {
        if (mode_ >= 0) turnOff();
        mode_ = mode;
    }
}

float GuitarSynth::computeRate(int s, int note, float tune)
{
    for (int i = std::max(0, numPoints_[s] - 1); i < kPoints; ++i) pos_[s][i] = vel_[s][i] = 0;
    const float up = freqtab_[(note + 1) & 0x7f] * rateMult_;
    const float pitch = freqtab_[note & 0x7f] * rateMult_;
    const float dn = freqtab_[(note - 1) & 0x7f] * rateMult_;
    float rate = 1;
    numPoints_[s] = kPoints;
    while (rate > .8803f && numPoints_[s] > 6) {
        numPoints_[s] -= 2;
        const float fr = freqRate_[numPoints_[s]];
        if (tune > .5f) {
            const float v = (tune - .5f) * 2;
            rate = v * fr * up + (1 - v) * fr * pitch;
        } else {
            const float v = tune * 2;
            rate = (1 - v) * fr * dn + v * fr * pitch;
        }
    }
    for (int i = numPoints_[s] - 1; i < kPoints; ++i) pos_[s][i] = vel_[s][i] = 0;
    return rate;
}

void GuitarSynth::noteOn(int note, int velocity, int delta, int s, int hammer)
{
    if (note > 96 || note < 0) return;
    int i = 0;
    while (i < noteCt_[s] && delta > queue_[s][i][0]) ++i;
    if (i >= kQueue) return;
    queue_[s][i][0] = delta;
    queue_[s][i][1] = note;
    queue_[s][i][2] = velocity;
    queue_[s][i][3] = 1;
    noteCt_[s] = i + 1;
    if (slideFinished_[s] && i == 0) slideFinished_[s] = false;
    if (prog_.mono > 0) {
        queue_[s][i][3] = 0;
        if (monoNote_ == kNoInfo) { monoNote_ = note; queue_[s][i][3] = 1; }
        if (hammer) queue_[s][i][3] = 2;
    }
    if (prog_.chordOn > 0) {
        if (firstChordNote_ != kNoInfo) queue_[s][i][3] = 0;
        else firstChordNotes_[s] = note;
        if (hammer) queue_[s][i][3] = 2;
    }
    noteOn_[s] = true;
    shutDown_ = false;
}

void GuitarSynth::turnOffNote(int s)
{
    const int fade = int(float(kNoteFade) / rateMult_);
    if (prog_.mono > 0) {
        monoNote_ = kNoInfo;
        noteCt_[s] = 0;
        for (int j = 0; j < kStrings; ++j) { turningOff_[j] = true; noteOffFade_[j] = fade; }
    } else {
        if (prog_.chordOn == 0) { turningOff_[s] = true; noteOffFade_[s] = fade; }
        if (prog_.chordOn > 0 && (firstChordNote_ == kNoInfo || firstChordNotes_[s] == kNoInfo)) {
            turningOff_[s] = true;
            noteOffFade_[s] = fade;
            if (prog_.sustain == 0) noteCt_[s] = 0;
        }
    }
    if (slideFinished_[s] && prog_.sustain == 0 && noteCt_[s] > 0) {
        slideFinished_[s] = false;
        slideNoteCt_[s] = 0;
        for (int i = 0; i < noteCt_[s] - 1; ++i)
            for (int k = 0; k < 4; ++k) queue_[s][i][k] = queue_[s][i + 1][k];
        noteCt_[s]--;
    }
}

void GuitarSynth::turnOff()
{
    const int fade = int(float(kNoteFade) / rateMult_);
    for (int j = 0; j < kStrings; ++j) {
        turningOff_[j] = true;
        noteOffFade_[j] = fade;
        slideFinished_[j] = false;
        noteCt_[j] = 0;
        slideNoteCt_[j] = 0;
    }
    forceOff_ = true;
    currentPan_ = .5f;
    down_ = 1;
    currentChordNote_ = firstChordNote_ = monoNote_ = kNoInfo;
}

void GuitarSynth::ReleaseAll() { turnOff(); }

void GuitarSynth::NoteOn(int note, float velocity01)
{
    if (!params_) return;
    if (rate_ == 0) setRate(48000);
    readParams();
    if (note > 96 || note < 12) return;
    const int velocity = std::clamp(int(std::lround(velocity01 * 127)), 1, 127);
    const Prog& p = prog_;
    bool noteAdded = false;

    if (p.chordOn == 0) {
        currentChordNote_ = kNoInfo;
        int s = 0;
        if (p.mono == 0) {
            int maxCt = -1;
            for (int j = 0; j < kStrings; ++j)
                if (computeCt_[j] > maxCt && noteCt_[j] == 0) { s = j; maxCt = computeCt_[j]; }
            for (int j = 0; j < kStrings; ++j)
                if (!noteOn_[j] && noteCt_[j] == 0) s = j;
            for (int j = 0; j < kStrings; ++j)
                if (!noteOn_[j] && note_[j] == note && noteCt_[j] == 0) s = j;
            for (int j = 0; j < kStrings; ++j)
                if (noteOn_[j] && note_[j] == note && noteCt_[j] == 0) s = j;
        }
        if (p.mono > 0 && monoNote_ != kNoInfo && p.knob[14] < .2f) {
            noteOn(note, int(2.5f * (.2f - p.knob[14]) * float(velocity)), 0, s, 1);
            midiVelocity_[0] = float(velocity) / 127.f;
        } else {
            noteOn(note, velocity, 0, s, 0);
        }
        if (p.mono > 0) noteAdded = true;
    }

    if (p.chordOn > 0 && !noteAdded) {
        int idx[kStrings];
        if (p.chordSwitch == 1) down_ = 0;
        else if (p.chordSwitch == 0) down_ = 1;
        else down_ = 1 - down_;

        const float samplesPerBeat = 60.f / bpm_ * float(rate_);
        const float r = 1 - p.knob[11];
        const int offsetBase = int(r * r * r * samplesPerBeat);

        if (firstChordNote_ == note) firstChordNote_ = kNoInfo;
        currentChordNote_ = note;
        for (int j = 0; j < kStrings; ++j) noteCt_[j] = 0;

        if (p.absRel > 0) {
            for (int j = 0; j < kStrings; ++j) {
                idx[j] = kShapes[p.chord][j];
                if (idx[j] != kNoInfo) idx[j] += note + tune_[j] - tune_[0];
            }
        } else {
            const int octave = note / 24 - 2;
            for (int j = 0; j < kStrings; ++j) {
                idx[j] = kKeyChords[note % 24][j];
                if (idx[j] != kNoInfo) idx[j] += tune_[j] + 12 * octave;
            }
        }

        const bool hammer = firstChordNote_ != kNoInfo && p.knob[14] < .2f;
        const int hammerVel = int(2.5f * (.2f - p.knob[14]) * float(velocity));
        auto play = [&](int j, int offset) {
            if (idx[j] == kNoInfo) return;
            if (hammer) {
                noteOn(idx[j], hammerVel, offset, j, 1);
                midiVelocity_[j] = float(velocity) / 127.f;
            } else {
                noteOn(idx[j], velocity, offset, j, 0);
            }
        };
        int offset = 0;
        if (!down_) { // low string first
            play(0, 0);
            for (int j = 1; j < kStrings; ++j) {
                if (offset != 0 || idx[j - 1] != kNoInfo) offset += offsetBase + int(float(offsetBase) * .5f * rnd());
                play(j, offset);
            }
        } else { // high string first
            play(5, 0);
            for (int j = 4; j >= 0; --j) {
                if (offset != 0 || idx[j + 1] != kNoInfo) offset += offsetBase + int(float(offsetBase) * .5f * rnd());
                play(j, offset);
            }
        }
        if (firstChordNote_ == kNoInfo) firstChordNote_ = note;
        for (int j = 0; j < kStrings; ++j) currentChordNotes_[j] = idx[j];
    }
}

void GuitarSynth::NoteOff(int note)
{
    if (!params_) return;
    if (note > 96 || note < 12) return;
    const Prog& p = prog_;
    const int velocity = 64;
    const int retrigger = int(5000.f / rateMult_);
    if (p.mono == 0) {
        const int tempFirst = firstChordNote_;
        for (int j = 0; j < kStrings; ++j) {
            if (midiNote_[j] == note || (p.chordOn > 0 && (currentChordNote_ == note || tempFirst == note))) {
                if (firstChordNote_ == note) firstChordNote_ = kNoInfo;
                if (firstChordNote_ != kNoInfo && firstChordNotes_[j] != kNoInfo) {
                    if (p.knob[14] < .2f) {
                        if (currentChordNotes_[j] != kNoInfo)
                            noteOn(currentChordNotes_[j], int(5.f * (.2f - p.knob[14]) * 100.f * midiVelocity_[j]), 0, j, 1);
                        noteOn(firstChordNotes_[j], velocity, retrigger, j, 0);
                    } else {
                        noteOn(firstChordNotes_[j], velocity, 0, j, 0);
                    }
                }
                turnOffNote(j);
            }
        }
    } else if (note == monoNote_) {
        turnOffNote(0);
    } else if (monoNote_ != kNoInfo && midiNote_[0] == note && noteCt_[0] == 0) {
        if (p.knob[14] < .2f) {
            noteOn(note, int(5.f * (.2f - p.knob[14]) * 100.f * midiVelocity_[0]), 0, 0, 1);
            noteOn(monoNote_, velocity, retrigger, 0, 0);
        } else {
            noteOn(monoNote_, velocity, 0, 0, 0);
        }
    }
}

void GuitarSynth::doPluck(int s)
{
    const int i = pluck_[s];
    const int np = numPoints_[s];
    if (pick_[s]) {
        pickPos_[s] += pickAdd_[s];
        if (pos_[s][i] < pickPos_[s]) {
            if (pullCt_[s][i][0] < typeOffsetPull_[s]) {
                const float st = pickStiff_[s], pp = pickPos_[s];
                pos_[s][i] += st * (pp - pos_[s][i]);
                vel_[s][i] *= .999f;
                int off0 = int(prog_.pickWidth * 10.5f);
                const int off1 = off0 / 2;
                off0 -= off1;
                if (off0 > 0) {
                    const int a = std::min(np - 1, i + off0), b = std::max(1, i - off1);
                    pos_[s][a] += st * (pp - pos_[s][a]);
                    vel_[s][a] *= .999f;
                    pos_[s][b] += st * (pp - pos_[s][b]);
                    vel_[s][b] *= .999f;
                }
            }
            if (pullCt_[s][i][0] > typeOffsetPull_[s] + int(50.f * (1 - prog_.knob[10])))
                typeOffsetPull_[s] += typeOffset_[s] + int(.4f * float(typeOffset_[s]) * rnd());
        }
    }
    pullCt_[s][i][0]++;
    if (pullCt_[s][i][0] == pullCt_[s][i][1]) {
        if (pick_[s]) {
            const float on = prog_.pickNoise > .5f ? 1.f : 0.f;
            vibratoAmp_ = .0001f;
            vibratoCt_ = -1500;
            vibratoUp_ = true;
            vibratoAdd_ = vibratoPos_ = vibratoCtAll_ = 0;
            startBend_[s] = 1.03f;
            pickNoise_ = 15.f * on;
            const float r = random_[randomCt_];
            pickNoiseRate_ = (.7f + r) * on * rateMult_;
            pickNoiseRate_ *= .2f + std::max(0.f, .9f * (prog_.pickStiff + .2f) - .5f * (1 - prog_.pickWidth));
            pickAmp_ = (.3f + 2.5f * r * r) * prog_.knob[2] * velocity_[s] * velocity_[s] * on;
            rnd();
            if (pick_[s] == 2) pickAmp_ = 0;
        }
        pick_[s] = 0;
        pluck_[s] = 0;
    }
}

void GuitarSynth::turnOffNotes(int s)
{
    if (prog_.sustain == 0) dampPalm_[s] = .1f * rateMult_;
    if (--noteOffFade_[s] <= 0) {
        computeCt_[s] = 0;
        turningOff_[s] = false;
        noteOn_[s] = false;
    }
}

void GuitarSynth::updateNewNotes(int s)
{
    const Prog& p = prog_;
    if (!slideFinished_[s]) {
        midiNote_[s] = queue_[s][0][1];
        int maxSlide = int((p.knob[14] - .2f) * float(kSlideLength) / rateMult_ * (1 + .5f * rnd()));
        if (maxSlide < 0) maxSlide = 0;
        int total = 0;
        slideNoteCt_[s] = curSlideNoteCt_[s] = 0;
        if (queue_[s][0][3] == 0) {
            const int start = note_[s], end = queue_[s][0][1];
            if (start < end) {
                for (int j = start + 1; j <= end && slideNoteCt_[s] < kSlideNotes; ++j) {
                    const int k = slideNoteCt_[s]++;
                    slideNote_[s][k] = j;
                    slideLength_[s][k] = int(float(maxSlide) * std::pow(1.059f, float(j - 1 - start)));
                    total += slideLength_[s][k];
                }
            } else {
                for (int j = start - 1; j >= end && slideNoteCt_[s] < kSlideNotes; --j) {
                    const int k = slideNoteCt_[s]++;
                    slideNote_[s][k] = j;
                    slideLength_[s][k] = int(float(maxSlide) * std::pow(1.059f, float(j - end)));
                    total += slideLength_[s][k];
                }
            }
        }
        slideFinished_[s] = true;
        queue_[s][0][0] = total;
        if ((p.mono == 0 && p.chordOn == 0) || p.knob[14] < .2f) {
            queue_[s][0][0] = 0;
            slideNoteCt_[s] = 0;
        }
    }

    if (noteCt_[s] > 0 && queue_[s][0][0] == 0) {
        note_[s] = midiNote_[s] = queue_[s][0][1];
        velocity_[s] = float(queue_[s][0][2]) / 128.f;
        slideFinished_[s] = false;
        forceOff_ = false;
        rateReal_[s] = computeRate(s, note_[s], p.knob[3]) * (1 + .0001f * rnd());
        rateS_[s] = rateReal_[s];
        pick_[s] = queue_[s][0][3];
        for (int i = 0; i < noteCt_[s] - 1; ++i)
            for (int k = 0; k < 4; ++k) queue_[s][i][k] = queue_[s][i + 1][k];
        noteCt_[s]--;
        computeCt_[s] = 0;
        noteOffFade_[s] = 0;
        turningOff_[s] = false;

        if (currentPan_ > .5f) {
            rightDel_[s] = (1 - right_[s]) / 100.f;
            leftDel_[s] = ((1 - 2 * (currentPan_ - .5f)) - left_[s]) / 100.f;
        } else {
            rightDel_[s] = (2 * currentPan_ - right_[s]) / 100.f;
            leftDel_[s] = (1 - left_[s]) / 100.f;
        }
        rightCt_[s] = leftCt_[s] = -100;

        const int np = numPoints_[s];
        pluck_[s] = np - (int(float((np - 10) / 2) * p.pickPos) + 5);
        if (random_[randomCt_] > 0) pluck_[s]++;
        pluck_[s] = std::clamp(pluck_[s], 2, np - 2);

        auto pick3 = [&](int c) { return pos_[s][c] + .5f * pos_[s][c - 1] + .5f * pos_[s][c + 1]; };
        pickUpDiff_[s][0] = pick3(pickUp_[s]);
        pickUpDiff_[s][1] = pick3(pickUp_[s] + 1);
        pickUp_[s] = int(float((np - 6) / 2) * p.pickupPos) + 3;
        pickUpDiff_[s][0] -= pick3(pickUp_[s]);
        pickUpDiff_[s][1] -= pick3(pickUp_[s] + 1);

        const float sp = 1 - (.5f * p.knob[10] + .5f);
        int length = int((500.f + sp * sp * sp * 20000.f) * (p.pickNoise > .5f ? 1.f : 0.f));
        length += int((1 - velocity_[s]) * 2000.f);
        length += int(float(length) * .5f * rnd());
        length = std::max(1, int(float(length) / rateMult_));
        const float t = .6f * p.knob[12] + .2f;
        typeOffset_[s] = int(float(length) * t * t);

        pullCt_[s][pluck_[s]][0] = 0;
        pullCt_[s][pluck_[s]][1] = length;
        pos_[s][0] = vel_[s][0] = 0;
        typeOffsetPull_[s] = typeOffset_[s];
        pickPos_[s] = -1;
        pickAdd_[s] = (1 + velocity_[s] * 2) / float(length);

        float db = p.knob[4] * .2f + .1f;
        dampBridge_[s] = db * db * float(np) / float(kPoints) * rateMult_;

        const float stiff = std::min(1.f, p.pickStiff + (1 - velocity_[s]) * .5f);
        const float q = .5f * (1 - stiff) + .5f;
        pickStiff_[s] = .1f + .7f * q * q;
    }
}

float GuitarSynth::bodyResonance(float in)
{
    const int b = bodyIdx_;
    float total = 0;
    for (int i = 0; i < kReson; ++i) total += resonVol_[b][i] * resonPos_[i];
    const float drag = .0015f * resonDrag_[b] * rateMult_;
    const float maxIn = .8f - std::max(0.f, prog_.knob[1] - .6f);
    const float acc = std::clamp(in, -maxIn, maxIn) - total;
    const float rr = .045f * rateMult_;
    const float leak = .001f * rateMult_;
    float out = 0;
    for (int i = 0; i < kReson; ++i) {
        resonVel_[i] += rr * acc * resonRate_[b][i] - drag * resonVel_[i];
        resonPos_[i] += rr * resonRate_[b][i] * resonVel_[i] - leak * resonPos_[i];
        out += resonVol_[b][i] * resonPos_[i];
    }
    if (b == 0) out *= 2;
    else if (b == 5) out *= 1.5f;
    if (b != lastBodyIdx_) { bodyCt_ = kBodyFade; bodyDel_ = lastResOut_ - out; }
    if (bodyCt_ > 0) { out += float(bodyCt_) * bodyDel_ / float(kBodyFade); bodyCt_--; }
    lastBodyIdx_ = b;
    lastResOut_ = out;
    return 1.2f * out;
}

void GuitarSynth::Render(float* out, int frames, int rate, double bpm)
{
    if (!params_ || frames <= 0) return;
    bpm_ = float(std::max(40.0, bpm));
    if (rate != rate_) setRate(rate);
    readParams();
    const Prog& p = prog_;

    // keep the numbers out of denormals; find when everything has died away
    if (!shutDown_ && sampleCt_ > 2000) {
        float sum = 0;
        for (int s = 0; s < kStrings; ++s) {
            float sn = 0;
            for (int i = 1; i < numPoints_[s]; ++i) {
                sn += std::fabs(vel_[s][i]) + std::fabs(pos_[s][i]);
                vel_[s][i] += .000001f;
                pos_[s][i] += .000001f;
            }
            sum += sn / float(numPoints_[s] - 1);
            for (int i = numPoints_[s]; i < kPoints; ++i) vel_[s][i] = pos_[s][i] = .000001f;
        }
        float sr = 0;
        for (int i = 0; i < kReson; ++i) {
            sr += std::fabs(resonPos_[i]) + std::fabs(resonVel_[i]);
            resonPos_[i] += .000001f;
            resonVel_[i] += .000001f;
        }
        sum += sr / float(kReson);
        for (int s = 0; s < kStrings; ++s)
            sum += float(noteCt_[s]) + float(pluck_[s]) + float(pick_[s]) + float(noteOffFade_[s]);
        if (sum < .005f) forceOff_ = true;
        if (sum < .001f) shutDown_ = true;
        sampleCt_ = 0;
    }

    bodyIdx_ = std::clamp(int(p.body), 0, kBodies - 1);
    float vol = .7f * volLast_, amount = bodyLast_;
    const float volAdd = (.7f * p.knob[0] - vol) / float(frames);
    const float amountAdd = (p.knob[1] - amount) / float(frames);
    slap_ = p.knob[9] == 0 ? -5.f : -2.5f * (1 - p.knob[9] + .1f);
    const float palm = .1f * p.knob[13] * p.knob[13] * p.knob[13] * p.knob[13] * rateMult_;
    for (int s = 0; s < kStrings; ++s) dampPalm_[s] = palm;
    dampString_ = (.00035f * p.knob[5] * p.knob[5] * p.knob[5] + .0000001f) * rateMult_;
    const float minDampString = (.00045f + .0000001f) * rateMult_;

    sampleCt_ += frames;
    for (int n = 0; n < frames; ++n) {
        float o[2] = {0, 0};
        float resPickUp = 0;

        // vibrato
        if (vibratoUp_) {
            vibratoAmp_ *= 1.001f;
            if (vibratoAmp_ > 1) { vibratoAmp_ = 1; vibratoUp_ = false; }
        } else if (vibratoAmp_ > .01f) vibratoAmp_ *= .99999f;
        else if (vibratoAmp_ > .001f) vibratoAmp_ *= .999f;
        if (++vibratoCt_ >= 500) {
            vibratoCt_ = 0;
            const float vr = .3f * p.knob[7] + .4f;
            vibratoCtAll_ += (vr * vr + .001f) * rateMult_;
            float v = (std::cos(vibratoCtAll_ + 3.14f) + 1) / 2;
            v *= .059463094359f * p.knob[6] * p.knob[6];
            vibratoAdd_ = (v - vibratoPos_) / 500.f;
        }
        vibratoPos_ += vibratoAdd_;
        const float vibrato = vibratoAmp_ * vibratoPos_ + 1;

        const float bd = bendDest_ - bendRate_;
        if (std::fabs(bd) > .0001f) bendRate_ += .0004f * rateMult_ * bd;

        if (shutDown_) continue;

        for (int s = 0; s < kStrings; ++s) {
            if (!noteOn_[s]) vibratoS_[s] = 1;
            else if (turningOff_[s]) {
                const float d = 1 - vibratoS_[s];
                if (std::fabs(d) > .0001f) vibratoS_[s] += .01f * d;
            } else vibratoS_[s] = vibrato;

            computeCt_[s]++;
            if (noteCt_[s] > 0 && queue_[s][0][0] == 0) updateNewNotes(s);
            for (int i = 0; i < noteCt_[s]; ++i)
                if (queue_[s][i][0] >= 0) queue_[s][i][0]--;
            if (turningOff_[s]) turnOffNotes(s);

            const int np = numPoints_[s];
            float d0 = rateS_[s] * vibratoS_[s] * bendRate_;
            if (startBend_[s] > 1.000001f) {
                startBend_[s] += .009f * rateS_[s] * (1 - startBend_[s]);
                d0 *= startBend_[s];
            }
            if (std::fabs(d0) > .999f) d0 = std::copysign(.999f, d0);

            const int pl = pluck_[s];
            const bool holdPluck = pl && pullCt_[s][pl][0] > 3 * pullCt_[s][pl][1] / 4;
            float velPluck = 0, posPluck = 0;
            if (holdPluck) { velPluck = vel_[s][pl]; posPluck = pos_[s][pl]; }

            float d2 = 1 - dampString_;
            if (turningOff_[s] && p.sustain < .5f && dampString_ < minDampString) d2 = 1 - minDampString;

            // the string: masses and springs
            float* p1 = pos_[s];
            float* v1 = vel_[s];
            float acc = 0;
            for (int i = 0; i < np - 1; ++i) {
                const float dis = p1[i] - p1[i + 1];
                v1[i] = (v1[i] + d0 * (acc - dis)) * d2;
                p1[i] += d0 * v1[i];
                acc = dis;
            }
            p1[0] = v1[0] = 0;
            p1[np - 1] = v1[np - 1] = 0;

            // slap against the frets
            for (int i = 40; i < np - 1; i += 10) {
                const int f = np - 1 - i;
                if (p1[f] < slap_) { p1[f] += .5f * (slap_ - p1[f]); v1[f] *= .5f; }
            }

            // palm damping
            int di = np / 2 + int(double(np / 2 - 3) * (1.0 - p.palmPos));
            di = std::clamp(di, 1, np - 2);
            v1[di] -= dampPalm_[s] * v1[di];
            if (forceOff_) {
                const float pd = .08f * rateMult_;
                v1[di] -= pd * v1[di];
                v1[di - 1] -= pd * v1[di - 1];
            }

            if (p.pickNoise > .5f && holdPluck) { v1[pl] = velPluck; p1[pl] = posPluck; }

            // slides
            if (curSlideNoteCt_[s] < slideNoteCt_[s]) {
                const int k = curSlideNoteCt_[s];
                slideLength_[s][k]--;
                if (slideLength_[s][k] <= 0) {
                    note_[s] = slideNote_[s][k];
                    rateS_[s] = rateReal_[s] = computeRate(s, note_[s], p.knob[3]);
                    curSlideNoteCt_[s]++;
                }
                if (slideLength_[s][k] <= 200 && p1[6] < 0) { p1[6] = 0; v1[6] = 0; }
            }

            if (pluck_[s]) doPluck(s);

            // bridge damping
            const int np2 = numPoints_[s];
            v1[1] -= dampBridge_[s] * v1[1];
            v1[np2 - 2] -= dampBridge_[s] * v1[np2 - 2];

            // the pickup: three points per side
            const int pu = std::clamp(pickUp_[s], 1, np2 - 3);
            float a = p1[pu] + .5f * p1[pu - 1] + .5f * p1[pu + 1];
            if (pickUpDiff_[s][0] != 0) {
                a += pickUpDiff_[s][0];
                pickUpDiff_[s][0] *= .95f;
                if (std::fabs(pickUpDiff_[s][0]) < .0001f) pickUpDiff_[s][0] = 0;
            }
            float b = p1[pu + 1] + .5f * p1[pu] + .5f * p1[pu + 2];
            if (pickUpDiff_[s][1] != 0) {
                b += pickUpDiff_[s][1];
                pickUpDiff_[s][1] *= .95f;
                if (std::fabs(pickUpDiff_[s][1]) < .0001f) pickUpDiff_[s][1] = 0;
            }
            if (leftCt_[s]) { left_[s] += leftDel_[s]; leftCt_[s]++; }
            o[0] += .1f * left_[s] * a;
            if (rightCt_[s]) { right_[s] += rightDel_[s]; rightCt_[s]++; }
            o[1] += .1f * right_[s] * b;

            // what the string gives to the body
            float rr = std::clamp(1 - (float(note_[s]) - 46.f) / 54.f, 0.f, 1.f);
            rr *= std::max(0.f, 4 * (p.knob[1] - .5f) + 1);
            resPickUp += rr * (p1[9] + p1[10] + p1[11] + p1[12]) / 4;
        }

        float res = bodyResonance(resPickUp) * amount;
        if (pickNoise_ > 0) {
            pickNoise_ -= pickNoiseRate_;
            if (pickNoise_ > 0)
                res += pickAmp_ * (.5f * std::fabs(rnd()) + 2) * pickNoiseWave_[std::min(14, int(pickNoise_))];
        }
        const float l = (res + 1.5f * o[0]) * vol, r = (res + 1.5f * o[1]) * vol;

        // the body and the strings feed back into each other
        float prior = 0;
        for (int s = 0; s < kStrings; ++s) prior += pos_[s][1];
        for (int s = 0; s < kStrings; ++s) pos_[s][0] = .6f * p.knob[8] * (prior - pos_[s][1]) / float(kStrings);

        if (std::isfinite(l) && std::isfinite(r)) {
            out[2 * n] += l;
            out[2 * n + 1] += r;
        }
        vol += volAdd;
        amount += amountAdd;
    }
    volLast_ = p.knob[0];
    bodyLast_ = p.knob[1];
}

} // namespace daw
