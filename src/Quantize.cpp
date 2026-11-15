#include "Quantize.h"
#include <algorithm>
#include <cmath>

namespace daw {

const std::vector<std::pair<const char*, std::vector<int>>>& QuantizeScales()
{
    static const std::vector<std::pair<const char*, std::vector<int>>> s = {
        {"Off", {}},
        {"Major", {0, 2, 4, 5, 7, 9, 11}},
        {"Natural minor", {0, 2, 3, 5, 7, 8, 10}},
        {"Harmonic minor", {0, 2, 3, 5, 7, 8, 11}},
        {"Melodic minor", {0, 2, 3, 5, 7, 9, 11}},
        {"Dorian", {0, 2, 3, 5, 7, 9, 10}},
        {"Phrygian", {0, 1, 3, 5, 7, 8, 10}},
        {"Lydian", {0, 2, 4, 6, 7, 9, 11}},
        {"Mixolydian", {0, 2, 4, 5, 7, 9, 10}},
        {"Locrian", {0, 1, 3, 5, 6, 8, 10}},
        {"Major pentatonic", {0, 2, 4, 7, 9}},
        {"Minor pentatonic", {0, 3, 5, 7, 10}},
        {"Blues", {0, 3, 5, 6, 7, 10}},
        {"Phrygian dominant", {0, 1, 4, 5, 7, 8, 10}},
        {"Whole tone", {0, 2, 4, 6, 8, 10}},
    };
    return s;
}

void QuantizeNote(Note& n, const QuantizeSettings& q)
{
    if (q.grid <= 0) return;
    const double g = q.grid;
    // the grid point nearest to t (every second one later by the swing), and its distance
    auto gridPoint = [&](double t) {
        const double k = std::round(t / g);
        double at = k * g;
        if (q.swing > 0 && std::fmod(std::fabs(k), 2.0) == 1.0) at += q.swing * g / 3; // full swing: a triplet shuffle
        return at;
    };
    const std::vector<int>* scale = q.scale > 0 && q.scale < int(QuantizeScales().size()) ? &QuantizeScales()[size_t(q.scale)].second : nullptr;
    auto inScale = [&](int key) {
        const int pc = ((key - q.root) % 12 + 12) % 12;
        return std::find(scale->begin(), scale->end(), pc) != scale->end();
    };
    const double s0 = n.start, e0 = n.start + n.length;
    double s1 = s0;
    if (q.start) {
        const double d = gridPoint(s0) - s0;
        if (std::fabs(d) <= q.sensitivity * g / 2 + 1e-9) s1 = s0 + d * q.startStrength;
    }
    s1 = std::max(0.0, s1);
    double e1 = s1 + (e0 - s0); // keep length
    if (q.end == QuantizeSettings::SnapEnd) {
        double ge = gridPoint(e0);
        if (ge <= s1 + 1e-9) ge = gridPoint(s1) + g; // never shorter than one step
        e1 = e0 + (ge - e0) * q.endStrength;
    } else if (q.end == QuantizeSettings::GridLength) {
        e1 = s1 + (e0 - s0) + (g - (e0 - s0)) * q.endStrength;
    }
    n.start = s1;
    n.length = std::max(1.0 / 64, e1 - s1);
    if (scale && !scale->empty() && !inScale(n.key)) {
        int up = n.key, down = n.key;
        while (up < 127 && !inScale(up)) ++up;
        while (down > 0 && !inScale(down)) --down;
        const bool upOk = inScale(up), downOk = inScale(down);
        if (q.dir == QuantizeSettings::Up && upOk) n.key = up;
        else if (q.dir == QuantizeSettings::Down && downOk) n.key = down;
        else if (upOk && downOk) n.key = (up - n.key) <= (n.key - down) ? up : down; // a tie goes up
        else n.key = upOk ? up : downOk ? down : n.key;
    }
}

} // namespace daw
