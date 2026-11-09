#pragma once
#include "Song.h"
#include <string>

namespace daw {

enum class EditTool { Draw, Erase, Mute };

// UI-side state shared by panels and views (UI thread only).
struct AppState {
    int channel = 0;       // selected rack channel (0..kChannels-1): keyboard + browser target
    int octave = 4;        // computer keyboard base octave (Z = C<octave>)
    int velocity = 100;    // computer keyboard / click velocity
    int sfRevision = 0;    // bumped when the main SoundFont changes
    std::string root;      // project root (assets/, resources/)
    std::string pendingSf; // SoundFont to load at the start of the next frame
    std::string status;    // short message for the status display

    // song
    Song song = Song::makeDemo();
    int currentPattern = 0;      // pattern shown in the piano roll / drawn in the playlist
    bool songMode = true;        // play the playlist (true) or loop the current pattern
    double snap = 1.0;           // playlist snap, beats (0 = off)
    double pianoSnap = 0.25;     // piano roll snap, beats (0 = off)
    EditTool playlistTool = EditTool::Draw;
    EditTool pianoTool = EditTool::Draw;
    bool openPianoRoll = false;  // request from other views (double-click a clip)
    int songRevision = 0;        // bumped on edits: views redraw, the sequence is recompiled
    void touch() { ++songRevision; }

    Pattern* pattern() { return song.findPattern(currentPattern); }
    void selectPattern(int id); // also selects the pattern's channel
    void selectChannel(int ch);
};

AppState& State();

// Session file: ~/.config/ds-daw2/session.ini (main SF2, rack programs, mixer)
// and ~/.config/ds-daw2/song.txt (the song).
void LoadSession();
void SaveSession();
std::string SessionSoundFont(); // main SF2 from the session ("" if none)

// Compile the song (or the current pattern in pattern mode) and hand it to the sequencer.
void PublishSequence();

} // namespace daw
