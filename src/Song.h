#pragma once
// Song data model (UI thread). Times are in beats; 1 bar = 4 beats.
#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

namespace daw {

struct Color { uint8_t r, g, b; };

struct Note {
    int id = 0;
    int key = 60;        // MIDI key
    double start = 0;    // beats, relative to the pattern start
    double length = 1;   // beats
    int velocity = 100;  // 1..127
};

// A groove (piano roll toolbar / Groove window): a timing and velocity feel the pattern plays with,
// its notes unchanged. Steps on a grid of `base` beats, repeating; each step an offset (in steps,
// + later) and a velocity factor (1 = as written). The amounts: how much of it is used.
struct Groove {
    std::string name;            // "" = none
    double base = .25;           // beats a step
    std::vector<float> timing;   // per step: -0.5..0.5 steps
    std::vector<float> velocity; // per step: a factor (0.2..2)
    float quantize = 0;          // 0..1: the notes first pulled to the grid
    float amountTiming = 1;      // 0..1: of the groove's timing
    float random = 0;            // 0..1: random timing (up to 1/4 step), different on every loop
    float amountVelocity = 1;    // 0..1: of the groove's velocities
    bool on() const { return !name.empty() && !timing.empty() && base > 0; }
};

// A pattern is a piece of MIDI for one rack channel.
struct Pattern {
    int id = 0;
    std::string name;
    Color color{183, 222, 167};
    double length = 4; // beats; loops inside longer clips
    int channel = 0;   // rack channel 0..15
    std::vector<Note> notes;
    Groove groove;     // played with (none: as written)

    Note* findNote(int id);
};

// Automation: a lane moves one parameter over the song (Song mode). target names it (see
// Automation.h: "vol:3", "fx:3:2:echo:2", "mono:4:17"...); points are (beat, value 0..1 = the
// parameter's slider position), joined by straight lines, held before the first / after the last.
struct AutoPoint {
    double beat = 0;
    float value = 0;
};
struct AutoLane {
    int id = 0;
    std::string target;
    bool on = true;
    std::vector<AutoPoint> points; // sorted by beat
    float ValueAt(double beat) const;
};

struct Clip {
    int id = 0;
    int track = 0;
    int patternId = 0;
    double start = 0;  // beats
    double length = 4; // beats
    bool muted = false;
};

struct Track {
    std::string name;
    Color color;
    bool muted = false;
};

struct Song {
    static constexpr int kTracks = 16;

    std::vector<Pattern> patterns;
    std::vector<Track> tracks;
    std::vector<Clip> clips;
    std::vector<AutoLane> automation;
    double bpm = 120.0;
    double grooveAmount = 1; // every pattern's groove scaled by this (0..1.3)

    Pattern* findPattern(int id);
    Clip* findClip(int id);
    AutoLane* findLane(int id);
    double endBeat() const; // end of the last clip, rounded up to a bar (min 4 bars)
    // The song loop (Song mode): set by the playlist's ruler markers; -1 = automatic (from 0 to endBeat)
    double loopStart = -1, loopEnd = -1;
    double LoopStart() const { return loopStart >= 0 ? loopStart : 0; }
    double LoopEnd() const; // never before LoopStart() + 1/4 beat
    int newId() { return ++lastId; }
    Pattern& addPattern(int channel); // new empty 1-bar pattern

    // Empty song: no clips, default tracks, 120 BPM, one empty pattern on channel 1.
    // Ids keep counting up, so ids held by views never match new notes / clips.
    void clear();
    bool save(const std::string& path) const;
    bool load(const std::string& path);
    bool save(std::ostream& out) const;
    bool load(std::istream& in); // from the "dsdaw2-song" line on

private:
    int lastId = 1000;
};

extern const Color kPatternColors[8];

} // namespace daw
