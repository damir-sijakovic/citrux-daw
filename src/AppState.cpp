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

int AppState::fxTarget() const { return master ? kMasterFx : channel; }

void AppState::selectMaster() { master = true; }

void AppState::selectChannel(int ch)
{
    master = false;
    channel = std::clamp(ch, 0, kChannels - 1);
    Midi().selectedChannel = channel;
}

void AppState::notify(const std::string& msg)
{
    notice = msg;
    noticeTime = 4;
    std::fprintf(stderr, "%s\n", msg.c_str());
}

bool AssignSample(int ch, const std::string& path)
{
    Engine& eng = Audio();
    const bool wasSampler = eng.IsSampler(ch);
    std::string err;
    if (!eng.LoadSample(ch, path, err)) { State().notify(err); return false; }
    SamplerParams& p = eng.sampler[ch];
    if (!wasSampler) p.Reset();
    p.start = 0.f;
    p.end = 1.f;
    return true;
}

void AssignPreset(int ch, int bank, int program)
{
    Audio().ClearSample(ch);
    Audio().SetProgram(ch, bank, program);
}

void NewSong()
{
    Engine& eng = Audio();
    AppState& st = State();
    eng.SetRecording(false);
    eng.Stop();
    eng.AllNotesOff();
    st.song.clear();
    st.currentPattern = st.song.patterns[0].id;
    st.songMode = true;
    for (int c = 0; c < kChannels; ++c) {
        AssignPreset(c, c == kDrumChannel ? 128 : 0, DefaultProgram(c));
        eng.sampler[c].Reset();
        eng.ClearFx(c);
        Strip& s = eng.strip[c];
        s.gain = 1.f;
        s.pan = 0.f;
        s.mute = false;
        s.solo = false;
    }
    eng.ClearFx(kMasterFx);
    eng.master.gain = 0.8f;
    eng.master.mute = false;
    st.selectChannel(0);
    st.touch();
    st.notify("NEW SONG");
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
        it = v.find("sample" + n);
        if (it != v.end() && !it->second.empty()) {
            std::string err;
            if (eng.LoadSample(c, it->second, err)) {
                SamplerParams& sp = eng.sampler[c];
                int root = 60, one = 1, rev = 0;
                float att = 0, rel = .05f, a = 0, b = 1;
                auto s = v.find("sampler" + n);
                if (s != v.end() && std::sscanf(s->second.c_str(), "%d,%d,%d,%f,%f,%f,%f", &root, &one, &rev, &att, &rel, &a, &b) == 7) {
                    sp.root = std::clamp(root, 0, 127);
                    sp.oneShot = one != 0;
                    sp.reverse = rev != 0;
                    sp.attack = std::clamp(att, 0.f, 10.f);
                    sp.release = std::clamp(rel, 0.f, 10.f);
                    sp.start = std::clamp(a, 0.f, 1.f);
                    sp.end = std::clamp(b, 0.f, 1.f);
                }
            } else std::fprintf(stderr, "session: %s\n", err.c_str());
        }
    }
    // effects: fxN=type:bypass:p0,p1,...;type:bypass:...   (fx0 = master bus)
    for (int c = 0; c <= kMasterFx; ++c) {
        auto it = v.find("fx" + std::to_string(c == kMasterFx ? 0 : c + 1));
        if (it != v.end()) {
            std::stringstream chain(it->second);
            for (std::string item; std::getline(chain, item, ';');) {
                std::stringstream f(item);
                std::string type, byp, vals;
                std::getline(f, type, ':');
                std::getline(f, byp, ':');
                std::getline(f, vals);
                Effect* fx = eng.AddFx(c, type);
                if (!fx) { std::fprintf(stderr, "session: unknown effect '%s'\n", type.c_str()); continue; }
                fx->bypass = byp == "1";
                std::stringstream ps(vals);
                int i = 0;
                for (std::string pv; std::getline(ps, pv, ',');) fx->Set(i++, float(std::atof(pv.c_str())));
            }
        }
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
        if (auto s = eng.ChannelSample(c)) {
            const SamplerParams& sp = eng.sampler[c];
            char b[128];
            std::snprintf(b, sizeof b, "%d,%d,%d,%.4f,%.4f,%.5f,%.5f", sp.root.load(), sp.oneShot ? 1 : 0, sp.reverse ? 1 : 0,
                          sp.attack.load(), sp.release.load(), sp.start.load(), sp.end.load());
            out << "sample" << c + 1 << "=" << s->path << "\nsampler" << c + 1 << "=" << b << "\n";
        }
    }
    for (int c = 0; c <= kMasterFx; ++c) {
        if (eng.FxCount(c)) {
            out << "fx" << (c == kMasterFx ? 0 : c + 1) << "=";
            for (int i = 0; i < eng.FxCount(c); ++i) {
                const Effect* fx = eng.Fx(c, i);
                out << (i ? ";" : "") << fx->TypeId() << ":" << (fx->bypass ? 1 : 0) << ":";
                for (size_t k = 0; k < fx->Params().size(); ++k) out << (k ? "," : "") << fx->Get(int(k));
            }
            out << "\n";
        }
    }
    out << "master=" << strip(eng.master) << "\n";
}

} // namespace daw
