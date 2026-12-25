#pragma once
// Preset files (resources/presets) and MIDI import.
//   instrument/<hexwave|fm|wavetable>/<name>.preset  - every setting of a synth channel
//   effect/<effect name>/<name>.preset               - the parameters of one effect
//   midi/**/<name>.mid                               - dropped on the piano roll
// A .preset is "key=value" lines: kind= (hexwave, fm, wavetable or effect), type= (an effect's id),
// then one line per parameter by its name (squashed: "Filter decay" -> filterdecay), and for
// wavetable a= / b= (the tables), for fm voice= (the DX7 voice as hex) and voicename=.
#include <string>
#include <vector>

namespace daw {

class Effect;
struct Song;

std::string PresetRoot();                         // <root>/resources/presets
std::string InstrumentKind(int ch);               // "hexwave", "fm", "wavetable", "mono", or "" (no synth)
std::string InstrumentPresetDir(const std::string& kind);
std::string EffectPresetDir(const Effect& fx);

bool SaveInstrumentPreset(int ch, const std::string& path, std::string& error);
bool LoadInstrumentPreset(int ch, const std::string& path, std::string& error); // makes the channel that synth
void RandomizeInstrument(int ch);
void ResetInstrument(int ch);                     // the synth's defaults
// Preset banks of a synth: its preset folder and every folder below it holding .preset files.
struct PresetBank {
    std::string name;                // "" for the synth's own folder, else the folder below it
    std::vector<std::string> files;  // its .preset files, sorted
};
std::vector<PresetBank> FindPresetBanks(const std::string& kind);
std::string* PresetNameOf(int ch, std::string** file = nullptr); // Mono / Wavetable 2 / HexWave / Guitar / Effect: the shown preset name (and file), else null

bool SaveEffectPreset(const Effect& fx, const std::string& path, std::string& error);
// The effect type a preset file is for ("" + error if it isn't an effect preset).
std::string EffectPresetType(const std::string& path, std::string& error);
bool ApplyEffectPreset(Effect& fx, const std::string& path, std::string& error); // same type only

// A MIDI file's notes (all tracks and channels, in beats from its start), sorted by start.
struct MidiNote { double start, length; int key, vel; };
bool ReadMidiNotes(const std::string& path, std::vector<MidiNote>& out, std::string& error);
// The file's notes (all tracks, from its start) into the pattern: at < 0 replaces its notes (length =
// whole bars); at >= 0 adds them from that beat, keeping its notes (it grows to whole bars if needed).
bool ImportMidi(Song& song, int patternId, const std::string& path, std::string& error, double at = -1);
// The pattern's notes as a MIDI file (format 0, 480 ticks a beat, the song's tempo, on the
// pattern's channel: channel 10 stays the GM drums).
bool ExportMidi(const Song& song, int patternId, const std::string& path, std::string& error);

} // namespace daw
