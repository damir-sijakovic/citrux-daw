#pragma once
// Note names, shared by the audio code and the interface.
namespace daw {

// the 12 pitch classes, C first ("C", "C#" ... "B")
inline constexpr const char* kPitchNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
// the tracker's two-character spelling ("C-", "C#" ... "B-"): key 60 is "C-4"
inline constexpr const char* kTrackerPitch[12] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};

} // namespace daw
