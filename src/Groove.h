#pragma once
// Grooves (a pattern's feel; Song.h has the data): applied when the sequence is built, so notes move
// earlier as well as later and the pattern keeps its notes. Groove files (.groove, in
// resources/presets/groove and the user's presets/groove) hold the steps:
//   kind=groove / base=<beats a step> / timing=<offsets in steps, comma separated> / velocity=<factors>
// A groove can be extracted from a pattern's notes or from a MIDI file; Commit writes it into the notes.
#include "Song.h"
#include <string>
#include <vector>

namespace daw {

// where a note plays with the pattern's groove: start (pattern beats) and velocity, for repeat `rep`
// of the pattern (the random part differs per repeat; the same on every rebuild)
void GrooveNote(const Groove& g, double amount, const Note& n, int rep, double& start, int& velocity);

struct GrooveFile { std::string name, path; };
std::vector<GrooveFile> GrooveFiles(); // the shipped ones, then the user's; by name
bool LoadGroove(const std::string& path, Groove& g, std::string& error); // steps, base, name (amounts kept)
bool SaveGroove(const Groove& g, const std::string& path, std::string& error);
std::string GrooveDir(); // where new grooves go: <presets>/groove

// a groove from notes: each note to its nearest step of `base`, the offsets and velocities averaged
// per step over a cycle of up to 2 bars (empty steps: 0, factor 1); false without notes
bool ExtractGroove(const std::vector<Note>& notes, double length, double base, const std::string& name, Groove& g);
bool GrooveFromMidi(const std::string& path, double base, Groove& g, std::string& error);

// a groove file onto the pattern (its amounts kept; a first groove: the defaults); "" = none
bool AssignGroove(Pattern& p, const std::string& path, std::string& error);
// a groove saved as a new file in GrooveDir() (" 2", " 3"... when the name is taken); its path
bool SaveNewGroove(Groove& g, std::string& path, std::string& error);

// the groove written into the pattern's notes (as played, with this amount), then off; false if none
bool CommitGroove(Pattern& p, double amount);

} // namespace daw
