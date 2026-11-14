#pragma once
// Wavetables for the wavetable synth: a table is a row of single-cycle frames that the oscillator
// morphs through (its Position). Every frame is kept in band-limited copies, one per octave
// (1024 harmonics down to 1), so any pitch plays without aliasing: the oscillator picks the copy
// whose harmonics stay below the Nyquist frequency.
//
// Sources: built-in tables (generated here) and .wav wavetables under resources/wavetables
// (Serum / Vital format: 2048-sample frames one after another; a Serum "clm " chunk can give
// another frame size).
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace daw {

struct Wavetable {
    static constexpr int kLevels = 11; // copy k has up to 1024 >> k harmonics
    std::string name, id;              // id: "builtin:<name>" or the file path (as saved in songs)
    int frames = 0;
    std::array<int, kLevels> len{};    // samples per cycle of copy k (a power of two)
    std::array<int, kLevels> offset{}; // where copy k starts inside a frame's block
    int stride = 0;                    // floats per frame (all copies, each with one wrap-around sample)
    std::vector<float> data;

    const float* Cycle(int frame, int level) const { return data.data() + size_t(frame) * size_t(stride) + size_t(offset[size_t(level)]); }
    static int LevelFor(float maxHarmonics); // the copy to play when harmonics above maxHarmonics would alias
};

struct WavetableInfo {
    std::string name, id;
};

std::vector<WavetableInfo> WavetableList(const std::string& root); // built-ins first, then the files
// Shared and cached by id (built-ins are generated on first use). nullptr + error if it can't be loaded.
std::shared_ptr<const Wavetable> WavetableGet(const std::string& root, const std::string& id, std::string& error);
std::string WavetableDefaultId(); // "builtin:Basic shapes"

} // namespace daw
