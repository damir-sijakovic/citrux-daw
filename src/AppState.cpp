#include "AppState.h"
#include "audio/Engine.h"
#include "audio/MidiIn.h"
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

namespace daw {

AppState& State()
{
    static AppState s;
    return s;
}

void AppState::selectChannel(int ch)
{
    channel = std::clamp(ch, 0, kChannels - 1);
    Midi().selectedChannel = channel;
}

void AppState::selectPattern(int id)
{
    if (id == currentPattern) return;
    currentPattern = id;
    if (Pattern* p = song.findPattern(id)) selectChannel(p->channel);
    touch();
}

void PublishSequence()
{
    AppState& st = State();
    Song& song = st.song;
    auto seq = std::make_shared<Sequence>();
    auto addPattern = [&](const Pattern& p, double at, double len) {
        if (p.length <= 0) return;
        for (double rep = 0; rep < len - 1e-9; rep += p.length)
            for (const Note& n : p.notes) {
                if (n.start >= p.length) continue;
                const double b = at + rep + n.start;
                if (b >= at + len - 1e-9) continue;
                const double l = std::min(n.length, at + len - b);
                seq->notes.push_back({b, std::max(l, 1.0 / 64), uint8_t(p.channel), uint8_t(n.key), uint8_t(std::clamp(n.velocity, 1, 127))});
            }
    };
    if (st.songMode) {
        for (const Clip& c : song.clips) {
            if (c.muted || c.track < 0 || c.track >= int(song.tracks.size()) || song.tracks[c.track].muted) continue;
            if (const Pattern* p = song.findPattern(c.patternId)) addPattern(*p, c.start, c.length);
        }
        seq->loopEnd = song.endBeat();
    } else if (const Pattern* p = song.findPattern(st.currentPattern)) {
        addPattern(*p, 0, p->length);
        seq->loopEnd = p->length;
    }
    std::sort(seq->notes.begin(), seq->notes.end(), [](const SeqNote& a, const SeqNote& b) { return a.beat < b.beat; });
    Audio().SetSequence(std::move(seq));
    Audio().SetBpm(song.bpm);
}

namespace {
namespace fs = std::filesystem;

fs::path sessionPath()
{
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    fs::path base = xdg && *xdg ? fs::path(xdg) : fs::path(home ? home : ".") / ".config";
    return base / "ds-daw2" / "session.ini";
}
fs::path songPath() { return sessionPath().parent_path() / "song.txt"; }

std::map<std::string, std::string>& values()
{
    static std::map<std::string, std::string> v;
    return v;
}
} // namespace

std::string SessionSoundFont()
{
    auto it = values().find("soundfont");
    return it == values().end() ? std::string() : it->second;
}

void LoadSession()
{
    std::ifstream in(sessionPath());
    for (std::string line; std::getline(in, line);) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos || line[0] == '#') continue;
        values()[line.substr(0, eq)] = line.substr(eq + 1);
    }
    auto& v = values();
    Engine& eng = Audio();
    AppState& st = State();
    auto geti = [&](const std::string& k, int def) { auto it = v.find(k); return it == v.end() ? def : std::atoi(it->second.c_str()); };
    st.channel = std::clamp(geti("channel", 0), 0, kChannels - 1);
    st.octave = std::clamp(geti("octave", 4), 0, 8);
    st.velocity = std::clamp(geti("velocity", 100), 1, 127);
    Midi().route = geti("midi_route", 0) ? MidiIn::Route::Multi : MidiIn::Route::Follow;
    Midi().selectedChannel = st.channel;
    st.songMode = geti("song_mode", 1) != 0;
    st.song.load(songPath().string()); // keeps the demo song if there is none
    st.currentPattern = 0;
    const int curPat = geti("pattern", 0);
    if (st.song.findPattern(curPat)) st.currentPattern = curPat;
    else if (!st.song.patterns.empty()) st.currentPattern = st.song.patterns[0].id;
    if (const Pattern* p = st.pattern()) st.selectChannel(p->channel);

    auto strip = [&](const std::string& key, Strip& s) {
        auto it = v.find(key);
        if (it == v.end()) return;
        float g = 1, p = 0;
        int m = 0, so = 0;
        if (std::sscanf(it->second.c_str(), "%f,%f,%d,%d", &g, &p, &m, &so) >= 2) {
            s.gain = std::clamp(g, 0.f, 2.f);
            s.pan = std::clamp(p, -1.f, 1.f);
            s.mute = m != 0;
            s.solo = so != 0;
        }
    };
    for (int c = 0; c < kChannels; ++c) {
        const std::string n = std::to_string(c + 1);
        auto it = v.find("program" + n);
        int bank = 0, prog = 0;
        if (it != v.end() && std::sscanf(it->second.c_str(), "%d,%d", &bank, &prog) == 2) eng.SetProgram(c, bank, prog);
        strip("strip" + n, eng.strip[c]);
    }
    strip("master", eng.master);
}

void SaveSession()
{
    std::error_code ec;
    const fs::path p = sessionPath();
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p);
    if (!out) return;
    Engine& eng = Audio();
    const AppState& st = State();
    out << "# DS-DAW 2 session\n";
    out << "soundfont=" << eng.SoundFontPath() << "\n";
    out << "channel=" << st.channel << "\noctave=" << st.octave << "\nvelocity=" << st.velocity << "\n";
    out << "song_mode=" << (st.songMode ? 1 : 0) << "\npattern=" << st.currentPattern << "\n";
    st.song.save(songPath().string());
    out << "midi_route=" << (Midi().route == MidiIn::Route::Multi ? 1 : 0) << "\n";
    auto strip = [&](const Strip& s) {
        char b[96];
        std::snprintf(b, sizeof b, "%.4f,%.3f,%d,%d", s.gain.load(), s.pan.load(), s.mute ? 1 : 0, s.solo ? 1 : 0);
        return std::string(b);
    };
    for (int c = 0; c < kChannels; ++c) {
        out << "program" << c + 1 << "=" << eng.ChannelBank(c) << "," << eng.ChannelProgram(c) << "\n";
        out << "strip" << c + 1 << "=" << strip(eng.strip[c]) << "\n";
    }
    out << "master=" << strip(eng.master) << "\n";
}

} // namespace daw
