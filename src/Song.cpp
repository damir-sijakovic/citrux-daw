#include "Song.h"
#include "audio/Engine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace daw {

const Color kPatternColors[8] = {{183, 222, 167}, {127, 196, 214}, {226, 196, 110}, {199, 154, 224},
                                 {224, 138, 122}, {154, 216, 184}, {216, 210, 127}, {143, 184, 216}};

Note* Pattern::findNote(int nid)
{
    for (auto& n : notes)
        if (n.id == nid) return &n;
    return nullptr;
}

Pattern* Song::findPattern(int id)
{
    for (auto& p : patterns)
        if (p.id == id) return &p;
    return nullptr;
}

Clip* Song::findClip(int id)
{
    for (auto& c : clips)
        if (c.id == id) return &c;
    return nullptr;
}

float AutoLane::ValueAt(double beat) const
{
    if (points.empty()) return 0;
    if (beat <= points.front().beat) return points.front().value;
    if (beat >= points.back().beat) return points.back().value;
    for (size_t i = 1; i < points.size(); ++i)
        if (beat < points[i].beat) {
            const AutoPoint &a = points[i - 1], &b = points[i];
            const double span = b.beat - a.beat;
            return span <= 0 ? b.value : a.value + float((beat - a.beat) / span) * (b.value - a.value);
        }
    return points.back().value;
}

AutoLane* Song::findLane(int id)
{
    for (AutoLane& l : automation)
        if (l.id == id) return &l;
    return nullptr;
}

double Song::LoopEnd() const
{
    const double e = loopEnd > 0 ? loopEnd : endBeat();
    return std::max(e, LoopStart() + .25);
}

double Song::endBeat() const
{
    double e = 0;
    for (const auto& c : clips) e = std::max(e, c.start + c.length);
    return std::max(16.0, std::ceil(e / 4.0 - 1e-9) * 4.0);
}

Pattern& Song::addPattern(int channel)
{
    Pattern p;
    p.id = newId();
    p.name = "Pattern " + std::to_string(patterns.size() + 1);
    p.color = kPatternColors[patterns.size() % 8];
    p.length = 4;
    p.channel = channel;
    patterns.push_back(p);
    return patterns.back();
}

Song Song::makeDemo()
{
    Song s;
    auto N = [&s](double st, int k, double l, int v = 100) {
        Note n;
        n.id = s.newId(); n.key = k; n.start = st; n.length = l; n.velocity = v;
        return n;
    };
    // channels follow the default GM rack: 1 piano, 2 bass, 3 strings, 5 saw lead, 10 drums
    Pattern drums{s.newId(), "Drums", kPatternColors[0], 4, 9, {}};
    for (int b = 0; b < 4; ++b) drums.notes.push_back(N(b, 36, .25, 115));          // kick
    for (int b : {1, 3}) drums.notes.push_back(N(b, 38, .25, 105));                 // snare
    for (int i = 0; i < 8; ++i) drums.notes.push_back(N(i * .5, 42, .25, i % 2 ? 60 : 90)); // hats

    Pattern bass{s.newId(), "Bass", kPatternColors[1], 16, 1, {}};
    const int roots[4] = {45, 41, 36, 43}; // A F C G
    for (int bar = 0; bar < 4; ++bar)
        for (double b : {0.0, 1.5, 2.0, 3.0}) bass.notes.push_back(N(bar * 4 + b, roots[bar], b == 1.5 ? .5 : .75, b == 0 ? 110 : 90));

    Pattern chords{s.newId(), "Chords", kPatternColors[3], 16, 0, {}};
    const int ch[4][3] = {{57, 60, 64}, {53, 57, 60}, {55, 60, 64}, {55, 59, 62}};
    for (int bar = 0; bar < 4; ++bar)
        for (int k : ch[bar]) { chords.notes.push_back(N(bar * 4, k, 1.75, 80)); chords.notes.push_back(N(bar * 4 + 2.5, k, 1.25, 70)); }

    Pattern pad{s.newId(), "Strings", kPatternColors[5], 16, 2, {}};
    for (int bar = 0; bar < 4; ++bar)
        for (int k : ch[bar]) pad.notes.push_back(N(bar * 4, k + 12, 4, 60));

    Pattern lead{s.newId(), "Lead", kPatternColors[2], 16, 4, {}};
    const struct { double s, l; int k; } mel[] = {{0, 1, 76}, {1, .5, 74}, {1.5, 1.5, 72}, {3, 1, 69}, {4, 1.5, 72}, {5.5, .5, 69},
                                                  {6, 2, 72}, {8, 1, 76}, {9, 1, 79}, {10, 1.5, 81}, {11.5, .5, 79}, {12, 1.5, 74},
                                                  {13.5, .5, 72}, {14, 2, 71}};
    for (const auto& m : mel) lead.notes.push_back(N(m.s, m.k, m.l, 95));

    s.patterns = {drums, bass, chords, pad, lead};
    const Color grey{86, 103, 109};
    s.tracks = {{"Drums", drums.color}, {"Bass", bass.color}, {"Chords", chords.color}, {"Strings", pad.color}, {"Lead", lead.color}};
    while (int(s.tracks.size()) < kTracks) s.tracks.push_back({"Track " + std::to_string(s.tracks.size() + 1), grey});

    for (int b = 0; b < 32; b += 4) s.clips.push_back({s.newId(), 0, drums.id, double(b), 4});
    s.clips.push_back({s.newId(), 1, bass.id, 0, 16});
    s.clips.push_back({s.newId(), 1, bass.id, 16, 16});
    s.clips.push_back({s.newId(), 2, chords.id, 0, 32});
    s.clips.push_back({s.newId(), 3, pad.id, 16, 16});
    s.clips.push_back({s.newId(), 4, lead.id, 16, 16});
    return s;
}

void Song::clear()
{
    patterns.clear();
    clips.clear();
    tracks.clear();
    bpm = 120.0;
    loopStart = loopEnd = -1; // the automatic loop
    automation.clear();
    const Color grey{86, 103, 109};
    while (int(tracks.size()) < kTracks) tracks.push_back({"Track " + std::to_string(tracks.size() + 1), grey});
    addPattern(0);
}

/* ------------------------------------------------------------ file */
// Line based text format; names are the rest of the line.

bool Song::save(const std::string& path) const
{
    std::ofstream o(path);
    return o && save(o);
}

bool Song::load(const std::string& path)
{
    std::ifstream in(path);
    return in && load(in);
}

bool Song::save(std::ostream& o) const
{
    o << "dsdaw2-song 1\nbpm " << bpm << "\nlastid " << lastId << "\n";
    for (size_t i = 0; i < tracks.size(); ++i) {
        const Track& t = tracks[i];
        o << "track " << i << " " << int(t.color.r) << " " << int(t.color.g) << " " << int(t.color.b) << " " << t.muted << " " << t.name << "\n";
    }
    for (const Pattern& p : patterns) {
        o << "pattern " << p.id << " " << p.length << " " << p.channel << " " << int(p.color.r) << " " << int(p.color.g) << " "
          << int(p.color.b) << " " << p.name << "\n";
        for (const Note& n : p.notes) o << "note " << n.id << " " << n.key << " " << n.start << " " << n.length << " " << n.velocity << "\n";
    }
    for (const Clip& c : clips) o << "clip " << c.id << " " << c.track << " " << c.patternId << " " << c.start << " " << c.length << " " << c.muted << "\n";
    if (loopStart >= 0 || loopEnd > 0) o << "loop " << loopStart << " " << loopEnd << "\n"; // the song loop, when set
    for (const AutoLane& l : automation) { // auto <id> <on> <target>, then its points
        o << "auto " << l.id << " " << (l.on ? 1 : 0) << " " << l.target << "\n";
        for (const AutoPoint& p : l.points) o << "apt " << p.beat << " " << p.value << "\n";
    }
    return bool(o);
}

bool Song::load(std::istream& in)
{
    std::string line;
    if (!std::getline(in, line) || line.rfind("dsdaw2-song", 0) != 0) return false;
    Song s;
    s.tracks.clear();
    Pattern* cur = nullptr;
    AutoLane* lane = nullptr;
    auto rest = [](std::istringstream& is) { std::string r; std::getline(is >> std::ws, r); return r; };
    while (std::getline(in, line)) {
        std::istringstream is(line);
        std::string kw;
        is >> kw;
        if (kw == "bpm") is >> s.bpm;
        else if (kw == "loop") is >> s.loopStart >> s.loopEnd;
        else if (kw == "auto") {
            AutoLane l;
            int on = 1;
            is >> l.id >> on >> l.target;
            l.on = on != 0;
            s.automation.push_back(l);
            lane = &s.automation.back();
        } else if (kw == "apt" && lane) {
            AutoPoint p;
            is >> p.beat >> p.value;
            lane->points.push_back(p);
        }
        else if (kw == "lastid") is >> s.lastId;
        else if (kw == "track") {
            int idx, r, g, b, m;
            is >> idx >> r >> g >> b >> m;
            s.tracks.push_back({rest(is), Color{uint8_t(r), uint8_t(g), uint8_t(b)}, m != 0});
        } else if (kw == "pattern") {
            Pattern p;
            int r, g, b;
            is >> p.id >> p.length >> p.channel >> r >> g >> b;
            p.color = {uint8_t(r), uint8_t(g), uint8_t(b)};
            p.name = rest(is);
            p.channel = std::clamp(p.channel, 0, kChannels - 1);
            s.patterns.push_back(p);
            cur = &s.patterns.back();
        } else if (kw == "note" && cur) {
            Note n;
            is >> n.id >> n.key >> n.start >> n.length >> n.velocity;
            cur->notes.push_back(n);
        } else if (kw == "clip") {
            Clip c;
            int m = 0;
            is >> c.id >> c.track >> c.patternId >> c.start >> c.length >> m;
            c.muted = m != 0;
            s.clips.push_back(c);
        }
    }
    const Color grey{86, 103, 109};
    while (int(s.tracks.size()) < kTracks) s.tracks.push_back({"Track " + std::to_string(s.tracks.size() + 1), grey});
    s.bpm = std::clamp(s.bpm, 20.0, 400.0);
    *this = std::move(s);
    return true;
}

} // namespace daw
