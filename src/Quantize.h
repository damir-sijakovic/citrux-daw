#pragma once
// Note quantization (the piano roll's Quantize window and the remote "quantize" command).
#include "Song.h"
#include <utility>
#include <vector>

namespace daw {

// Quantize settings
struct QuantizeSettings {
    double grid = .25;          // beats
    bool start = true;          // move note starts
    float startStrength = 1;    // 0..1 of the way to the grid
    float sensitivity = 1;      // 0..1: only notes within this part of half a grid step move
    enum End { KeepLength, SnapEnd, GridLength } end = KeepLength;
    float endStrength = 1;
    float swing = 0;            // 0..1: every second grid position later, up to a triplet shuffle
    int scale = 0, root = 0;    // scale 0 = off (index into QuantizeScales())
    enum Dir { Nearest, Up, Down } dir = Nearest;
};
const std::vector<std::pair<const char*, std::vector<int>>>& QuantizeScales(); // name, semitones (first: "Off")


// Moves one note: start / end toward the grid (with strength, sensitivity, swing), pitch into the scale.
void QuantizeNote(Note& n, const QuantizeSettings& q);

} // namespace daw
