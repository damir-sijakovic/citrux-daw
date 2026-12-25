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
    if (grooveAmount != 1) o << "grooveamount " << grooveAmount << "\n";
    for (size_t i = 0; i < tracks.size(); ++i) {
        const Track& t = tracks[i];
        o << "track " << i << " " << int(t.color.r) << " " << int(t.color.g) << " " << int(t.color.b) << " " << t.muted << " " << t.name << "\n";
    }
    for (const Pattern& p : patterns) {
        o << "pattern " << p.id << " " << p.length << " " << p.channel << " " << int(p.color.r) << " " << int(p.color.g) << " "
          << int(p.color.b) << " " << p.name << "\n";
        for (const Note& n : p.notes) o << "note " << n.id << " " << n.key << " " << n.start << " " << n.length << " " << n.velocity << "\n";
        if (p.groove.on()) { // groove <base> <quantize> <timing> <random> <velocity> <steps> (offset factor)... <name>
            const Groove& g = p.groove;
            o << "groove " << g.base << " " << g.quantize << " " << g.amountTiming << " " << g.random << " " << g.amountVelocity << " " << g.timing.size();
            for (size_t i = 0; i < g.timing.size(); ++i) o << " " << g.timing[i] << " " << (i < g.velocity.size() ? g.velocity[i] : 1.f);
            o << " " << g.name << "\n";
        }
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
        else if (kw == "grooveamount") { is >> s.grooveAmount; s.grooveAmount = std::clamp(s.grooveAmount, 0.0, 1.3); }
        else if (kw == "groove" && cur) {
            Groove g;
            size_t n = 0;
            is >> g.base >> g.quantize >> g.amountTiming >> g.random >> g.amountVelocity >> n;
            n = std::min<size_t>(n, 256);
            for (size_t i = 0; i < n && is; ++i) {
                float t = 0, v = 1;
                is >> t >> v;
                g.timing.push_back(std::clamp(t, -.5f, .5f));
                g.velocity.push_back(std::clamp(v, .2f, 2.f));
            }
            g.name = rest(is);
            if (!g.name.empty() && !g.timing.empty() && g.base > 0) cur->groove = std::move(g);
        }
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
