#pragma once
#include "Song.h"
#include "audio/Engine.h"
#include <array>
#include <string>
#include <vector>

namespace Rml { class ElementDocument; }

namespace daw {

enum class EditTool { Draw, Erase, Mute };

// UI-side state shared by panels and views (UI thread only).
struct AppState {
    int channel = 0;       // selected rack channel (0..kChannels-1): keyboard + browser target
    int bus = -1;          // a send bus selected (effects window), -1 = none
    bool master = false;   // "channel 00" selected: the master bus (effects window); notes still play `channel`
    int fxTarget() const;  // effect chain shown in the effects window: channel or kMasterFx
    int octave = 4;        // computer keyboard base octave (Z = C<octave>)
    int velocity = 100;    // computer keyboard / click velocity
    bool kbAuto = true;    // Keyboard window "Auto-switch": the keys play the selected channel
    int kbChannel = 0;     // ... off: they play this channel (PC keys, on-screen keys, MIDI in Follow mode)
    // the Keyboard window's MIDI recorder: its length (beats) and options (its ☰ menu)
    int recLen = 16;
    bool recFirst = true, recAuto = true, recLoop = true, recOverdub = true;
    int sfRevision = 0;    // bumped when a channel's SoundFont changes
    std::string root;      // project root (assets/, resources/)
    std::string pendingSf; // SoundFont for the selected channel, loaded at the start of the next frame
    std::string status;    // short message for the status display
    std::string songFile;  // .dsong file the song was loaded from / saved to ("" = untitled)
    std::string notice;    // message shown in the stat display for a few seconds
    double noticeTime = 0;
    void notify(const std::string& msg);

    // song
    Song song;
    int currentPattern = 0;      // pattern shown in the piano roll / drawn in the playlist
    bool songMode = true;        // play the playlist (true) or loop the current pattern
    double snap = 1.0;           // playlist snap, beats (0 = off)
    double pianoSnap = 0.25;     // piano roll snap, beats (0 = off)
    EditTool playlistTool = EditTool::Draw;
    EditTool pianoTool = EditTool::Draw;
    bool openPianoRoll = false;  // request from other views (double-click a clip)
    bool openInstrument = false; // request: show the Instrument window
    bool openEffects = false;    // request: show the Effects window
    bool quit = false;           // request: close the program (after the close dialog)
    size_t savedHash = 0;        // StateHash() when the song was last saved / loaded / created
    // Settings (saved in the session): ask before exit, the tempo of a new song, the interface scale
    bool confirmExit = true;
    std::string backdrop;        // Settings > Backdrop: an image in resources/backdrops (tiled), empty = the plain background; a first start shows Plastic-Dinner-Plate-1.JPG
    bool backdropTint = false;
    std::string language = "en"; // Settings > Language: resources/locale/<language>.json (a restart switches it)   // Settings > Tint: the image under the scheme's background color
    int newSongBpm = 120;
    int keyLayout = 0; // PC keyboard notes: 0 Default (piano rows), 1 Alternative (chromatic, row by row), 2 Blues (the C blues scale, row by row)
    bool keyQwertz = false; // Settings > Layout: QWERTZ (Y and Z swapped for the shortcuts: Ctrl+Z undo, Ctrl+Y redo)
    bool keyReverse = false; // the PC keys' notes in reverse order (the same range, the top note on Z)
    float uiScale = 1.f;      // on top of the screen's own scale
    float screenScale = 1.f;  // the monitor's content scale (main.cpp)
    std::string showWindow, hideWindow; // requests (the remote): a window to open / close
    int chooseSqueeBank = 0;            // request: a file dialog for the selected Squee channel: 1 load a .syx bank
    bool chooseDx7Syx = false;          // request: a file dialog for the selected FM channel: a DX7 .syx
    std::string dx7Loaded;              // a DX7 .syx chosen or dropped: the FM panel lists it and plays its first voice
    int chooseWt2 = -1;                 // request: a file dialog for the selected Wavetable 2 channel: osc 0..2 a .wav table, 3..5 any audio to make one from
    int chooseSy1 = 0;                  // request: a file dialog for the selected One channel: 1 load a .sy1, 2 save one
    bool chooseSpectralPicture = false; // request: file dialog for the selected Spectral channel's picture
    int chooseWavetable = -1;    // request: file dialog for the selected wavetable channel's oscillator 0 / 1 table
    int chooseFxFileChain = -1, chooseFxFileIndex = -1; // request: file dialog for an effect's sample (Convolution)
    int noteDragChain = -1, noteDragIndex = -1; // a Recorder's or Player's notes being dragged (onto the piano roll)
    bool chooseSample = false;   // request: file dialog for the selected channel's sample (a Slicer's loop too)
    int slicerSel = 0;           // the Slicer's selected slice (Instrument window)
    int drumPad = 0;             // the Drum Sampler's selected pad (0..15)
    int clipSel = -1;            // the Audio Clips window's selected clip (a channel; its own, not `channel`)
    float clipRangeA = -1, clipRangeB = -1; // its waveform's selected range (0..1 of the file, a < b), -1: none
    float smpRangeA = -1, smpRangeB = -1; // the Instrument window's Sampler waveform: its selected range (as clipRange)
    int smpRangeCh = -1;         // the channel that range belongs to (another channel shown: none)
    float clipPlayPos = -1;      // where its ▶ is now (0..1 of the file), -1: not playing
    int autoLane = 0;            // the automation lane shown in the Automation window (0 = none)
    bool openAutomation = false; // request: show the Automation window
    bool autoNested = false;     // automation lanes shown below the playlist's tracks (remembered)
    bool autoCollapsed = false;  // ... with that section folded to its header
    bool chooseSoundFont = false; // request: file dialog for the selected channel's SoundFont
    // Preset / MIDI files (resources/presets). presetDialog asks for the file dialog ("instload",
    // "instsave", "fxload", "fxsave"); fileKind + filePath is the file to use: from that dialog, or
    // dropped from the browser ("instload" on the Instrument window, "fxload" on Effects, "midi" on
    // the piano roll). The panel the kind belongs to takes it.
    std::string presetDialog, presetDir, fileKind, filePath; // presetDir: where the dialog starts
    int presetRevision = 0; // bumped when a preset file is written (the browser lists it)
    float dropX = 0, dropY = 0; // where a browser drag was dropped (window px; a block on the playlist)
    float mouseX = -1, mouseY = -1; // the mouse now (window px, as RmlUi counts them): keys that act where it is

    // Channels in the rack / mixer. The engine always has kChannels slots; a song uses some of them.
    std::array<bool, kChannels> used{};
    int songRevision = 0;        // bumped on edits: views redraw, the sequence is recompiled
    void touch() { ++songRevision; }

    Pattern* pattern() { return song.findPattern(currentPattern); }
    void selectPattern(int id); // also selects the pattern's channel
    void selectChannel(int ch); // also leaves the master selection
    void selectMaster();
    void selectBus(int b);
};

AppState& State();

// Preferences: ~/.config/ds-daw2/session.ini (main SoundFont, octave, velocity, MIDI routing,
// song / pattern mode). The program starts with a new, empty song; songs are .dsong files.
void LoadSession();
void SaveSession();
std::string SessionSoundFont(); // main SF2 from the session ("" if none)

// Load a WAV into a rack channel (it becomes a sampler channel). A new sample keeps the
// channel's sampler settings except the trim; a SoundFont channel starts from the defaults.
bool AssignSample(int ch, const std::string& path); // a Slicer channel slices it instead
// Slicer: load a loop (guesses its beats, slices it), slice again after a setting changed (keeps
// the reversed slices), reverse one slice, write the slices into the channel's pattern.
bool LoadSlicerSample(int ch, const std::string& path);
// Drum Sampler: a sample onto one pad (0..15); an empty path clears the pad.
bool LoadDrumPad(int ch, int pad, const std::string& path);
// Granular: its sample (the channel becomes Granular if it is not)
bool LoadGranularSample(int ch, const std::string& path);
void Reslice(int ch);
void ToggleSliceReverse(int ch, int slice);
int DumpSlices(int ch); // the notes written (0: nothing loaded)
// Back to a SoundFont preset (also drops the channel's sample).
void AssignPreset(int ch, int bank, int program);

// Rack channels in use (slot numbers stay fixed, so MIDI and saved songs keep their channels).
bool ChannelUsed(int ch);
// The channel the keyboard plays: the selected one (Auto-switch) or the one picked in the Keyboard
// window (while it is in use); MIDI in Follow mode goes there too.
int KeyboardChannel();
void SetKeyboardTarget(bool autoSwitch, int ch);
std::vector<int> UsedChannels();
std::vector<int> RackChannels(); // in use, without the Audio Clips (the Channel rack, mixer, pickers)
std::vector<int> ClipChannels(); // the Audio Clips (the Audio Clips window)
void UseChannel(int ch);         // show a slot in the rack (e.g. when something gives it an instrument)
enum class Instrument { SoundFont, Sample, HexWave, Wavetable, Dexed, Mono, Slicer, PlaylistSample, Drums, String, Acid, Oldtimer, NoiseGen, Empty, Chip, DrumSampler, Vocal, Granular, Additive, Spectral, Guitar, Pad, One, Wavetable2, Squee }; // Dexed = "FM (Dexed)"
int AddInstrument(Instrument kind); // lowest free slot: SoundFont piano, empty sampler or HexWave synth; -1 if full
void ReplaceInstrument(int ch, Instrument kind); // a new instrument on the channel; its patterns, mixer and effects stay
// Blocks (resources/presets/block): a pattern with its channel's instrument and effects (no
// volume / pan). Loading makes a new channel, its pattern and a clip at track / beat.
bool SaveBlockFile(const std::string& path, int patternId, std::string& error);
bool LoadBlockFile(const std::string& path, int track, double beat, std::string& error);
// Audio Clip (a sample channel shown as a clip): its pattern is one note as long as the (trimmed)
// sample at the song tempo; SyncClipPattern makes it so (after a sample / trim / tempo change).
// Automation lanes (Song::automation; targets in Automation.h). Add returns the lane (the one
// already there for that target, else a new one, flat at the parameter's value) and selects it.
int AddAutomationLane(const std::string& target);
void RemoveAutomationLane(int id);
bool IsClipChannel(int ch);
void SyncClipPattern(int ch);
void SyncClipPatterns(); // every Audio Clip channel (the tempo changed)
// a sample dropped on the playlist: a new Audio Clip channel, its pattern and a clip there
bool AddPlaylistSample(const std::string& path, int track, double beat, std::string& error);
// A recording (the Audio Clips window's Rec: interleaved stereo at the engine's rate) saved as
// ~/Documents/citrux-files/samples/recordings/clip_N.wav (the next free N) and made an Audio Clip
// (in the Audio Clips window; not put on the playlist). Returns the name ("clip_7"), "" on failure.
std::string AddRecordedClip(const std::vector<float>& lr, std::string& error);
// An Audio Clip channel onto the playlist at `beat`, on the first track free there.
bool SendClipToPlaylist(int ch, double beat, std::string& error);
// The audio of a clip's range (0..1 of its file) faded in (from silence) or out (to silence). The file is
// changed when it is the user's (under ~/Documents/citrux-files); else an edited copy goes to
// samples/edited/ and the clip plays that. False: error says why.
bool FadeClipRange(int ch, float a, float b, bool fadeIn, std::string& error);
// The range cut out of the clip's audio (the clip gets shorter; Start / End follow; saved as above).
bool DeleteClipRange(int ch, float a, float b, std::string& error);
// The range (none: a < 0, the whole clip) scaled so its loudest peak is -0.1 dBFS (saved as above).
bool NormalizeClipRange(int ch, float a, float b, std::string& error);
// The take being recorded (Audio Clips window, remote clip_record): start, keep it growing (every
// frame), stop (-> AddRecordedClip: the name, "" + error when nothing / failed).
void ClipRecStart();
void ClipRecPoll();
std::string ClipRecStop(std::string& error);
bool ClipRecording();
double ClipRecSeconds();
bool RemoveChannel(int ch);      // also deletes its patterns and clips (the last channel too: an empty rack)
bool AssignSoundFont(int ch, const std::string& path);
bool AddSendBus();    // a new send bus (mixer menu), selected
void RemoveSendBus(); // the last one // the channel's own .sf2 (makes it a SoundFont channel)
// Wavetable synth: load a table (built-in id or file) into oscillator 0 (A) / 1 (B) of a channel.
bool AssignWavetable(int ch, int osc, const std::string& id, std::string& error);
void MakeWavetableSynth(int ch); // switch the channel to the wavetable synth, tables from wt[ch].table
bool AssignWt2Table(int ch, int osc, const std::string& id, std::string& error); // Wavetable 2's oscillator A / B
void MakeWt2Synth(int ch); // switch the channel to Wavetable 2, tables from wt2[ch].table
void DeriveUsedChannels();       // songs saved before the list existed: channels with patterns, samples or effects

// New song: stops the transport, empties the song, resets the rack to the GM defaults
// (drops all samples), removes all effects and resets the mixer. The main SoundFont stays loaded.
void NewSong(bool quiet = false); // quiet: no "NEW SONG" notice (program start)

// Unsaved changes: a fingerprint of the song, channels, instruments, samples, effects and mixer.
size_t StateHash();
void MarkSaved();
bool Unsaved();

// Song files (.dsong, text): rack + effects + mixer + song, in resources/songs by default.
// a SoundFont file: the path if it exists, else the same file name in resources/soundfonts or the
// distro's folders (/usr/share/sounds/sf2, /usr/share/soundfonts ...); not found: the path unchanged
std::string FindSoundFont(const std::string& path);
std::string SongsDir();        // ~/Documents/citrux-files/songs: new songs are saved here
std::string ShippedSongsDir(); // resources/songs (the examples)
std::string SongFilePath(const std::string& nameOrPath, bool forSave = false); // "my tune" -> <SongsDir>/my tune.dsong (loading: else the shipped one)
bool SaveSongFile(const std::string& path, std::string& error);
bool LoadSongFile(const std::string& path, std::string& error);

// Compile the song (or the current pattern in pattern mode) and hand it to the sequencer.
void PublishSequence();
// The playlist (everything in it, start to end, once; then up to 4 s of tails) into a 24-bit WAV.
bool ExportWav(const std::string& path, std::string& error, double* seconds = nullptr);
// The live notes of the last `minutes` (the engine's play history, all channels) into the current
// pattern, after its notes (an empty pattern: from beat 0), timed at the tempo, the first note on
// a beat; the pattern grows to whole bars. Returns the notes added; message: what to show.
int DumpPlayHistory(double minutes, std::string& message);
std::string ExportsDir(); // resources/exports
// The user's own files: ~/Documents/citrux-files, with the same folders as resources/ (made at
// start when missing: samples, presets, songs, soundfonts...). The browser lists its samples and
// presets too.
std::string UserFilesDir();
void MakeUserFilesDir();
// Settings > Backdrop: the images in resources/backdrops (file names), and the workspace showing one
std::vector<std::string> BackdropFiles();
// Vocal: the MBROLA voice databases found (~/Documents/citrux-files/voices, resources/voices), full
// paths; a channel's voice set from a path or a name ("us1"); the first one found for a new channel.
std::vector<std::string> VocalVoiceFiles();
bool SetVocalVoiceFile(int ch, const std::string& pathOrName);
void ApplyBackdrop(Rml::ElementDocument* doc);

} // namespace daw
