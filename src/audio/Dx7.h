#pragma once
// Yamaha DX7 voices (.syx) for the FM (Dexed) instrument: reads 32-voice banks and single voices
// into the unpacked single-voice layout that Dexed's engine plays.
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace daw {

struct Dx7Voice {
    std::string name;            // as stored, spaces collapsed
    std::array<uint8_t, 155> d{}; // unpacked voice parameters (the DX7 "single voice" layout)
};

struct Dx7Bank {
    std::string name, path; // name = file name without .syx
    std::vector<Dx7Voice> voices;
};

std::vector<Dx7Bank> Dx7Banks(const std::string& root, const std::string& userDir = ""); // every .syx under resources/dx7 and userDir (the user's own, e.g. ~/Documents/citrux-files/dx7), sorted
bool Dx7ReadSyx(const std::string& path, Dx7Bank& out, std::string& error);
// Keeps a voice in <dir>/My voices.syx (single-voice dumps one after another; a voice with the same
// name is replaced). path: the file written.
bool Dx7SaveVoice(const std::string& dir, const std::array<uint8_t, 155>& voice, std::string& path, std::string& error);

} // namespace daw
