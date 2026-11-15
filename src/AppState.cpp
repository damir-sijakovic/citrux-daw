#include "AppState.h"
#include "audio/Engine.h"
#include "audio/MidiIn.h"
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <functional>
#include <sstream>

namespace daw {

AppState& State()
{
    static AppState s;
    return s;
}

int AppState::fxTarget() const { return master ? kMasterFx : bus >= 0 ? kBusFx + bus : channel; }

void AppState::selectMaster() { master = true; bus = -1; }

void AppState::selectBus(int b)
{
    master = false;
    bus = b >= 0 && b < Audio().Buses() ? b : -1;
}

void AppState::selectChannel(int ch)
{
    master = false;
    bus = -1;
    channel = std::clamp(ch, 0, kChannels - 1);
    Midi().selectedChannel = channel;
}

void AppState::notify(const std::string& msg)
{
    notice = msg;
    noticeTime = 4;
    std::fprintf(stderr, "%s\n", msg.c_str());
}

bool LoadSlicerSample(int ch, const std::string& path)
{
    Engine& eng = Audio();
    std::string err;
    auto s = LoadWav(path, err);
    if (!s) { State().notify(err); return false; }
    if (!eng.IsSlicer(ch)) { eng.slicer[ch].Reset(); eng.SetSlicer(ch); }
    const int beats = GuessBeats(*s);
    for (int k = 0; k < 7; ++k)
        if (SlicerParams::BeatsOf(k) == beats) eng.slicer[ch].Set(SlicerParams::kBeats, float(k));
    auto set = std::make_shared<SliceSet>();
    set->sample = std::move(s);
    set->beats = beats;
    const SlicerParams& p = eng.slicer[ch];
    set->starts = FindSlices(*set->sample, int(p.Get(SlicerParams::kSliceMode)), p.Get(SlicerParams::kSensitivity), beats);
    set->reverse.assign(set->starts.size(), 0);
    eng.SetSlices(ch, std::move(set));
    State().touch();
    return true;
}

void Reslice(int ch)
{
    Engine& eng = Audio();
    auto old = eng.Slices(ch);
    if (!old || !old->sample) return;
    const SlicerParams& p = eng.slicer[ch];
    auto set = std::make_shared<SliceSet>();
    set->sample = old->sample;
    set->beats = SlicerParams::BeatsOf(int(p.Get(SlicerParams::kBeats)));
    set->starts = FindSlices(*set->sample, int(p.Get(SlicerParams::kSliceMode)), p.Get(SlicerParams::kSensitivity), set->beats);
    set->reverse.assign(set->starts.size(), 0);
    if (old->starts == set->starts) set->reverse = old->reverse; // same slices: keep the reversed ones
    eng.SetSlices(ch, std::move(set));
    State().touch();
}

void ToggleSliceReverse(int ch, int slice)
{
    Engine& eng = Audio();
    auto old = eng.Slices(ch);
    if (!old || slice < 0 || slice >= int(old->starts.size())) return;
    auto set = std::make_shared<SliceSet>(*old);
    set->reverse[size_t(slice)] ^= 1;
    eng.SetSlices(ch, std::move(set));
    State().touch();
}

int DumpSlices(int ch)
{
    AppState& st = State();
    auto set = Audio().Slices(ch);
    if (!set || !set->sample || set->starts.empty()) { st.notify("LOAD A LOOP FIRST"); return 0; }
    // the current pattern when it is this channel's, else the channel's first, else a new one
    Pattern* p = st.song.findPattern(st.currentPattern);
    if (!p || p->channel != ch) {
        p = nullptr;
        for (Pattern& x : st.song.patterns)
            if (x.channel == ch) { p = &x; break; }
        if (!p) p = &st.song.addPattern(ch);
    }
    const double frames = double(set->sample->frames), beats = set->beats;
    p->notes.clear();
    for (size_t i = 0; i < set->starts.size() && SlicerSynth::kFirstKey + int(i) <= 127; ++i) {
        Note n;
        n.id = st.song.newId();
        n.key = SlicerSynth::kFirstKey + int(i);
        n.start = double(set->starts[i]) / frames * beats;
        n.length = std::max(1.0 / 64, double(set->End(i) - set->starts[i]) / frames * beats);
        n.velocity = 100;
        p->notes.push_back(n);
    }
    p->length = std::max(4.0, std::ceil(beats / 4 - 1e-9) * 4);
    if (p->name.rfind("Pattern", 0) == 0) p->name = set->sample->name;
    st.selectPattern(p->id);
    st.touch();
    return int(p->notes.size());
}

bool AssignSample(int ch, const std::string& path)
{
    Engine& eng = Audio();
    if (eng.IsSlicer(ch)) return LoadSlicerSample(ch, path);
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
    Engine& eng = Audio();
    eng.ClearSample(ch);
    eng.SetProgram(ch, bank, program);
    if (!eng.HasSoundFont(ch)) { // a SoundFont channel starts with the default SoundFont
        std::string err;
        if (!eng.SetChannelSoundFont(ch, eng.DefaultSoundFont(), err)) State().notify(err);
        ++State().sfRevision;
    }
}

bool AddSendBus()
{
    AppState& st = State();
    if (!Audio().AddBus()) { st.notify("ALL " + std::to_string(kMaxBuses) + " SEND BUSES EXIST"); return false; }
    st.selectBus(Audio().Buses() - 1);
    st.touch();
    return true;
}

void RemoveSendBus()
{
    AppState& st = State();
    Engine& eng = Audio();
    if (eng.Buses() <= 0) return;
    if (st.bus == eng.Buses() - 1) st.selectChannel(st.channel);
    eng.RemoveLastBus();
    st.touch();
}

bool AssignSoundFont(int ch, const std::string& path)
{
    Engine& eng = Audio();
    std::string err;
    if (!eng.SetChannelSoundFont(ch, path, err)) { State().notify(err); return false; }
    eng.ClearSample(ch);
    if (eng.IsSynth(ch)) eng.SetProgram(ch, eng.RequestedBank(ch), eng.RequestedProgram(ch)); // switches the synth off
    if (!eng.FindPreset(ch, eng.RequestedBank(ch), eng.RequestedProgram(ch)) && !eng.Presets(ch).empty()) // keep the program if the file has it
        eng.SetProgram(ch, eng.Presets(ch).front().bank, eng.Presets(ch).front().program);
    ++State().sfRevision;
    State().touch();
    return true;
}

size_t StateHash()
{
    AppState& st = State();
    Engine& eng = Audio();
    std::ostringstream o;
    st.song.save(o);
    auto strip = [&](const Strip& s) {
        o << s.gain.load() << ',' << s.pan.load() << ',' << s.mute.load() << ',' << s.solo.load();
        for (const auto& x : s.send) o << ',' << x.load();
        o << ';';
    };
    auto fx = [&](int c) {
        for (int i = 0; i < eng.FxCount(c); ++i) {
            const Effect* e = eng.Fx(c, i);
            o << e->TypeId() << e->bypass.load();
            for (size_t k = 0; k < e->Params().size(); ++k) o << ',' << e->Get(int(k));
            o << ';';
        }
    };
    for (int c : UsedChannels()) {
        o << '#' << c << ':' << eng.RequestedBank(c) << ',' << eng.RequestedProgram(c) << ',' << eng.IsSampler(c) << eng.IsHexSynth(c)
          << eng.ChannelSoundFont(c);
        for (int k = 0; k < SfParams::kCount; ++k) o << ',' << eng.sf[c].Get(k);
        if (eng.IsHexSynth(c))
            for (int k = 0; k < HexParams::kCount; ++k) o << ',' << eng.hex[c].Get(k);
        if (eng.IsSlicer(c)) {
            o << "slicer";
            for (int k = 0; k < SlicerParams::kCount; ++k) o << ',' << eng.slicer[c].Get(k);
            if (auto sl = eng.Slices(c)) {
                o << (sl->sample ? sl->sample->path : std::string()) << '|';
                for (uint8_t r : sl->reverse) o << int(r);
            }
        }
        if (eng.IsMono(c)) {
            o << "mono";
            for (int k = 0; k < MonoParams::kCount; ++k) o << ',' << eng.mono[c].Get(k);
        }
        if (eng.IsDexed(c)) {
            o << eng.dexed[c].name << '|';
            for (uint8_t b : eng.dexed[c].voice) o << int(b) << '.';
            for (int k = 0; k < DexedParams::kCount; ++k) o << ',' << eng.dexed[c].Get(k);
        }
        if (eng.IsWavetable(c)) {
            o << eng.wt[c].table[0] << '|' << eng.wt[c].table[1];
            for (int k = 0; k < WtParams::kCount; ++k) o << ',' << eng.wt[c].Get(k);
        }
        if (auto s = eng.ChannelSample(c)) o << s->path;
        const SamplerParams& p = eng.sampler[c];
        o << p.root.load() << p.oneShot.load() << p.reverse.load() << p.attack.load() << p.release.load() << p.start.load() << p.end.load();
        strip(eng.strip[c]);
        fx(c);
    }
    strip(eng.master);
    fx(kMasterFx);
    o << "buses" << eng.Buses();
    for (int b = 0; b < eng.Buses(); ++b) { strip(eng.bus[b]); fx(kBusFx + b); }
    return std::hash<std::string>{}(o.str());
}

void MarkSaved() { State().savedHash = StateHash(); }
bool Unsaved() { return StateHash() != State().savedHash; }

bool ChannelUsed(int ch) { return ch >= 0 && ch < kChannels && State().used[size_t(ch)]; }

std::vector<int> UsedChannels()
{
    std::vector<int> out;
    for (int c = 0; c < kChannels; ++c)
        if (State().used[size_t(c)]) out.push_back(c);
    return out;
}

void UseChannel(int ch)
{
    if (ch >= 0 && ch < kChannels) State().used[size_t(ch)] = true;
}

// a fresh instrument of that kind on the channel (the default settings)
static void setInstrument(int ch, Instrument kind)
{
    Engine& eng = Audio();
    eng.AllNotesOff();
    eng.sampler[ch].Reset();
    if (kind != Instrument::Slicer) eng.SetSlices(ch, nullptr);     // a Slicer's loop goes
    if (kind != Instrument::SoundFont) eng.ClearChannelSoundFont(ch); // and a SoundFont file
    if (kind == Instrument::Sample) { eng.ClearSample(ch); eng.SetEmptySampler(ch); }
    else if (kind == Instrument::HexWave) { eng.hex[ch].Reset(); eng.SetHexSynth(ch); }
    else if (kind == Instrument::Mono) { eng.mono[ch].Reset(); eng.SetMonoSynth(ch); }
    else if (kind == Instrument::Slicer) { eng.slicer[ch].Reset(); eng.SetSlicer(ch); eng.SetSlices(ch, nullptr); }
    else if (kind == Instrument::Wavetable) { eng.wt[ch].Reset(); MakeWavetableSynth(ch); }
    else if (kind == Instrument::Dexed) { eng.dexed[ch].Reset(); eng.SetDexed(ch); }
    else { eng.ClearSample(ch); AssignPreset(ch, ch == kDrumChannel ? 128 : 0, 0); } // piano (drums on 10); the Instrument window picks another
    ++State().sfRevision;
}

void ReplaceInstrument(int ch, Instrument kind)
{
    AppState& st = State();
    if (ch < 0 || ch >= kChannels) return;
    setInstrument(ch, kind); // the patterns, mixer strip and effects stay
    st.used[size_t(ch)] = true;
    st.selectChannel(ch);
    st.openInstrument = true;
    st.touch();
}

int AddInstrument(Instrument kind)
{
    AppState& st = State();
    Engine& eng = Audio();
    int ch = -1;
    for (int c = 0; c < kChannels && ch < 0; ++c)
        if (!st.used[size_t(c)]) ch = c;
    if (ch < 0) { st.notify("ALL 32 CHANNELS IN USE"); return -1; }
    eng.ClearFx(ch);
    Strip& s = eng.strip[ch];
    s.gain = 1.f; s.pan = 0.f; s.mute = false; s.solo = false;
    setInstrument(ch, kind);
    st.used[size_t(ch)] = true;
    st.selectChannel(ch);
    st.openInstrument = true;
    st.touch();
    return ch;
}

bool AssignWavetable(int ch, int osc, const std::string& id, std::string& error)
{
    auto t = WavetableGet(State().root, id, error);
    if (!t) return false;
    Audio().SetWavetable(ch, osc, std::move(t));
    return true;
}

void MakeWavetableSynth(int ch)
{
    Engine& eng = Audio();
    for (int o = 0; o < 2; ++o) {
        std::string err, id = eng.wt[ch].table[o];
        if (!AssignWavetable(ch, o, id, err)) { // a missing file: the default table, and say so
            State().notify("WAVETABLE NOT FOUND: " + id);
            AssignWavetable(ch, o, WavetableDefaultId(), err);
        }
    }
    eng.SetWavetableSynth(ch);
}

bool RemoveChannel(int ch)
{
    AppState& st = State();
    Engine& eng = Audio();
    if (!ChannelUsed(ch)) return false;
    auto& ps = st.song.patterns;
    std::vector<int> gone;
    for (const Pattern& p : ps)
        if (p.channel == ch) gone.push_back(p.id);
    ps.erase(std::remove_if(ps.begin(), ps.end(), [ch](const Pattern& p) { return p.channel == ch; }), ps.end());
    auto& cl = st.song.clips;
    cl.erase(std::remove_if(cl.begin(), cl.end(), [&](const Clip& c) { return std::find(gone.begin(), gone.end(), c.patternId) != gone.end(); }), cl.end());
    eng.AllNotesOff();
    eng.ClearSample(ch);
    if (eng.IsSynth(ch)) eng.SetProgram(ch, 0, 0); // switches the synth off
    eng.ClearChannelSoundFont(ch);
    eng.SetSlices(ch, nullptr);
    ++st.sfRevision;
    eng.ClearFx(ch);
    eng.sampler[ch].Reset();
    Strip& s = eng.strip[ch];
    s.gain = 1.f; s.pan = 0.f; s.mute = false; s.solo = false;
    st.used[size_t(ch)] = false;
    const int first = UsedChannels().empty() ? ch : UsedChannels().front(); // an empty rack keeps the slot selected
    if (st.channel == ch) st.selectChannel(first);
    if (!st.song.findPattern(st.currentPattern)) {
        if (ps.empty()) st.song.addPattern(first);
        st.currentPattern = 0;
        st.selectPattern(ps.front().id);
    }
    st.touch();
    return true;
}

void DeriveUsedChannels()
{
    AppState& st = State();
    Engine& eng = Audio();
    st.used.fill(false);
    for (const Pattern& p : st.song.patterns) UseChannel(p.channel);
    for (int c = 0; c < kChannels; ++c)
        if (eng.IsSampler(c) || eng.IsSynth(c) || eng.FxCount(c) > 0) UseChannel(c);
    if (UsedChannels().empty()) UseChannel(0);
}

void NewSong(bool quiet)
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
        eng.ClearSample(c);
        if (eng.IsSynth(c) || eng.IsSampler(c)) eng.SetEmptySampler(c);
        eng.SetSlices(c, nullptr); // a Slicer's loop goes
        eng.ClearSample(c);
        eng.SetProgram(c, c == kDrumChannel ? 128 : 0, 0);
        eng.ClearChannelSoundFont(c); // no instrument: "Add instrument..." gives one
        eng.sampler[c].Reset();
        eng.ClearFx(c);
        Strip& s = eng.strip[c];
        s.gain = 1.f;
        s.pan = 0.f;
        s.mute = false;
        s.solo = false;
        for (auto& x : s.send) x = 0.f;
    }
    eng.ClearFx(kMasterFx);
    eng.SetBuses(0);
    eng.ResetSidechainIds();
    eng.master.gain = 0.8f;
    eng.master.mute = false;
    st.used.fill(false); // an empty rack
    ++st.sfRevision;
    st.selectChannel(0);
    st.songFile.clear();
    st.touch();
    MarkSaved();
    if (!quiet) st.notify("NEW SONG");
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

namespace {
using Values = std::map<std::string, std::string>;

Values readValues(std::istream& in, const std::string& stopAt = std::string())
{
    Values v;
    for (std::string line; std::getline(in, line);) {
        if (!stopAt.empty() && line == stopAt) break;
        const size_t eq = line.find('=');
        if (eq == std::string::npos || line[0] == '#') continue;
        v[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return v;
}

// Paths inside the project folder are stored relative to it, so song files survive moving the folder.
std::string storePath(const std::string& path)
{
    const std::string root = State().root + "/";
    return path.rfind(root, 0) == 0 ? path.substr(root.size()) : path;
}
std::string loadPath(const std::string& path)
{
    return path.empty() || fs::path(path).is_absolute() ? path : State().root + "/" + path;
}

// Instruments, samples, effects and mixer (what a song needs besides its notes).
std::string fxKey(int chain) // fx0 = master, fxN = channel N, fxbN = send bus N
{
    if (chain == kMasterFx) return "fx0";
    if (chain >= kBusFx) return "fxb" + std::to_string(chain - kBusFx + 1);
    return "fx" + std::to_string(chain + 1);
}

std::string legacySf_; // a pre-per-channel song's one SoundFont (LoadSongFile -> applyRack)

void applyRack(const Values& v)
{
    Engine& eng = Audio();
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
        if (auto dv = v.find("dexed" + n); dv != v.end()) { // dexedN=voice (156 bytes, hex), dexedpN=settings, dexednameN
            DexedParams& d = eng.dexed[c];
            d.Reset();
            const std::string& hx = dv->second;
            for (size_t k = 0; k < d.voice.size() && 2 * k + 1 < hx.size(); ++k)
                d.voice[k] = uint8_t(std::strtol(hx.substr(2 * k, 2).c_str(), nullptr, 16));
            if (auto pv = v.find("dexedp" + n); pv != v.end()) {
                std::stringstream ps(pv->second);
                int k = 0;
                for (std::string x; std::getline(ps, x, ',') && k < DexedParams::kCount; ++k) d.Set(k, float(std::atof(x.c_str())));
            }
            if (auto nm = v.find("dexedname" + n); nm != v.end()) d.name = nm->second;
            eng.SetDexed(c);
        }
        if (auto wv = v.find("wt" + n); wv != v.end()) { // wtN=parameters, wtaN / wtbN=tables (after the program line)
            eng.wt[c].Reset();
            std::stringstream ps(wv->second);
            int k = 0;
            for (std::string pv; std::getline(ps, pv, ',') && k < WtParams::kCount; ++k) eng.wt[c].Set(k, float(std::atof(pv.c_str())));
            for (int o = 0; o < 2; ++o)
                if (auto tb = v.find(std::string(o ? "wtb" : "wta") + n); tb != v.end() && !tb->second.empty()) eng.wt[c].table[o] = tb->second;
            MakeWavetableSynth(c);
        }
        if (auto sv = v.find("slicer" + n); sv != v.end()) { // slicerN=loop, slicerpN=parameters, slicerrevN=reversed slices
            eng.slicer[c].Reset();
            eng.SetSlicer(c);
            eng.SetSlices(c, nullptr);
            if (!sv->second.empty()) {
                std::string err;
                if (auto s = LoadWav(loadPath(sv->second), err)) {
                    if (auto pv = v.find("slicerp" + n); pv != v.end()) {
                        std::stringstream ps(pv->second);
                        int k = 0;
                        for (std::string x; std::getline(ps, x, ',') && k < SlicerParams::kCount; ++k) eng.slicer[c].Set(k, float(std::atof(x.c_str())));
                    } else {
                        const int beats = GuessBeats(*s);
                        for (int k = 0; k < 7; ++k)
                            if (SlicerParams::BeatsOf(k) == beats) eng.slicer[c].Set(SlicerParams::kBeats, float(k));
                    }
                    auto set = std::make_shared<SliceSet>();
                    set->sample = std::move(s);
                    const SlicerParams& sp = eng.slicer[c];
                    set->beats = SlicerParams::BeatsOf(int(sp.Get(SlicerParams::kBeats)));
                    set->starts = FindSlices(*set->sample, int(sp.Get(SlicerParams::kSliceMode)), sp.Get(SlicerParams::kSensitivity), set->beats);
                    set->reverse.assign(set->starts.size(), 0);
                    if (auto rv = v.find("slicerrev" + n); rv != v.end()) {
                        std::stringstream rs(rv->second);
                        for (std::string x; std::getline(rs, x, ',');)
                            if (!x.empty() && size_t(std::atoi(x.c_str())) < set->reverse.size()) set->reverse[size_t(std::atoi(x.c_str()))] = 1;
                    }
                    eng.SetSlices(c, std::move(set));
                } else State().notify(err);
            }
        }
        if (auto mv = v.find("mono" + n); mv != v.end()) { // monoN=parameters (after the program line)
            eng.mono[c].Reset();
            std::stringstream ps(mv->second);
            int k = 0;
            for (std::string pv; std::getline(ps, pv, ',') && k < MonoParams::kCount; ++k) eng.mono[c].Set(k, float(std::atof(pv.c_str())));
            eng.SetMonoSynth(c);
        }
        if (auto hx = v.find("hex" + n); hx != v.end()) { // after the program line: a preset would switch the synth off
            eng.hex[c].Reset();
            std::stringstream ps(hx->second);
            std::vector<float> vals;
            for (std::string pv; std::getline(ps, pv, ',');) vals.push_back(float(std::atof(pv.c_str())));
            for (int k = 0; k < HexParams::kCount && k < int(vals.size()); ++k)
                if (k != HexParams::kWave) eng.hex[c].Set(k, vals[size_t(k)]);
            if (!vals.empty()) eng.hex[c].Set(HexParams::kWave, vals[0]); // last: a preset sets its own shape, Custom keeps the values
            eng.SetHexSynth(c);
        }
        it = v.find("sample" + n);
        if (it != v.end() && it->second.empty()) eng.SetEmptySampler(c);
        if (it != v.end() && !it->second.empty()) {
            std::string err;
            if (eng.LoadSample(c, loadPath(it->second), err)) {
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
            } else State().notify(err);
        }
    }
    // send buses: buses=N, busN=strip; sends: sendN=bus,level
    if (auto bv = v.find("buses"); bv != v.end()) eng.SetBuses(std::atoi(bv->second.c_str()));
    for (int b = 0; b < eng.Buses(); ++b) strip("bus" + std::to_string(b + 1), eng.bus[b]);
    for (int c = 0; c < kChannels; ++c)
        if (auto sv = v.find("send" + std::to_string(c + 1)); sv != v.end()) { // sendN=level to bus 1,level to bus 2,...
            std::stringstream ls(sv->second);
            int b = 0;
            for (std::string x; std::getline(ls, x, ',') && b < eng.Buses(); ++b) eng.strip[c].send[b] = std::clamp(float(std::atof(x.c_str())), 0.f, 1.f);
        }
    // effects: fxN=type:bypass:p0,p1,...;type:bypass:...   (fx0 = master bus, fxbN = send bus N)
    for (int c = 0; c < kBusFx + eng.Buses(); ++c) {
        auto it = v.find(fxKey(c));
        if (it == v.end()) continue;
        std::stringstream chain(it->second);
        for (std::string item; std::getline(chain, item, ';');) {
            std::stringstream f(item);
            std::string type, byp, vals;
            std::getline(f, type, ':');
            std::getline(f, byp, ':');
            std::getline(f, vals);
            Effect* fx = eng.AddFx(c, type);
            if (!fx) { std::fprintf(stderr, "unknown effect '%s'\n", type.c_str()); continue; }
            fx->bypass = byp == "1";
            std::stringstream ps(vals);
            int i = 0;
            for (std::string pv; std::getline(ps, pv, ',');) fx->Set(i++, float(std::atof(pv.c_str())));
            fx->Upgrade(i); // a song from before the effect's newer parameters keeps its sound
        }
    }
    strip("master", eng.master);

    // channels in the rack: saved list, or (older files) derived from patterns / samples / effects
    AppState& st = State();
    auto it = v.find("channels");
    if (it != v.end() && !it->second.empty()) {
        st.used.fill(false);
        std::stringstream list(it->second);
        for (std::string n; std::getline(list, n, ',');) UseChannel(std::atoi(n.c_str()) - 1);
    } else DeriveUsedChannels();
    for (const Pattern& p : st.song.patterns) // a channel with notes is always shown
        if (!p.notes.empty()) UseChannel(p.channel);
    // SoundFonts: sfN=file and sfenvN=envelope per channel; songs from before had one SoundFont for
    // the whole rack ("soundfont=", kept by LoadSongFile in legacySf): every SoundFont channel gets it
    for (int c = 0; c < kChannels; ++c) {
        const std::string n = std::to_string(c + 1);
        std::string path;
        if (auto sfv = v.find("sf" + n); sfv != v.end()) path = loadPath(sfv->second);
        else if (!legacySf_.empty() && ChannelUsed(c) && !eng.IsSampler(c) && !eng.IsSynth(c))
            path = legacySf_;
        if (path.empty()) continue;
        if (!fs::exists(path)) { // a song from another machine: the same file name here, else the default
            const fs::path here = fs::path(State().root) / "resources" / "soundfonts" / fs::path(path).filename();
            path = fs::exists(here) ? here.string() : eng.DefaultSoundFont();
        }
        std::string err;
        if (!eng.SetChannelSoundFont(c, path, err)) st.notify(err);
        if (auto ev = v.find("sfenv" + n); ev != v.end()) {
            std::stringstream ps(ev->second);
            int k = 0;
            for (std::string x; std::getline(ps, x, ',') && k < SfParams::kCount; ++k) eng.sf[c].Set(k, float(std::atof(x.c_str())));
        }
    }
    ++st.sfRevision;
    if (!UsedChannels().empty() && !ChannelUsed(st.channel)) st.selectChannel(UsedChannels().front());
}

void writeRack(std::ostream& out)
{
    Engine& eng = Audio();
    auto strip = [&](const Strip& s) {
        char b[96];
        std::snprintf(b, sizeof b, "%.4f,%.3f,%d,%d", s.gain.load(), s.pan.load(), s.mute ? 1 : 0, s.solo ? 1 : 0);
        return std::string(b);
    };
    out << "channels=";
    for (int c : UsedChannels()) out << (c == UsedChannels().front() ? "" : ",") << c + 1;
    out << "\n";
    for (int c = 0; c < kChannels; ++c) {
        out << "program" << c + 1 << "=" << eng.ChannelBank(c) << "," << eng.ChannelProgram(c) << "\n";
        if (eng.HasSoundFont(c) && ChannelUsed(c)) { // sfN=the channel's SoundFont, sfenvN=its envelope
            out << "sf" << c + 1 << "=" << storePath(eng.ChannelSoundFont(c)) << "\nsfenv" << c + 1 << "=";
            for (int k = 0; k < SfParams::kCount; ++k) out << (k ? "," : "") << eng.sf[c].Get(k);
            out << "\n";
        }
        if (eng.IsSampler(c) && !eng.ChannelSample(c)) out << "sample" << c + 1 << "=\n"; // empty sampler
        if (eng.IsDexed(c)) { // dexedN=the DX7 voice + operator switches (hex), dexedpN=settings, dexednameN
            const DexedParams& d = eng.dexed[c];
            char hx[3];
            out << "dexedname" << c + 1 << "=" << d.name << "\ndexed" << c + 1 << "=";
            for (uint8_t b : d.voice) { std::snprintf(hx, sizeof hx, "%02x", b); out << hx; }
            out << "\ndexedp" << c + 1 << "=";
            for (int k = 0; k < DexedParams::kCount; ++k) out << (k ? "," : "") << d.Get(k);
            out << "\n";
        }
        if (eng.IsWavetable(c)) { // wtN=all synth parameters, wtaN / wtbN=the two tables
            out << "wta" << c + 1 << "=" << eng.wt[c].table[0] << "\nwtb" << c + 1 << "=" << eng.wt[c].table[1] << "\nwt" << c + 1 << "=";
            for (int k = 0; k < WtParams::kCount; ++k) out << (k ? "," : "") << eng.wt[c].Get(k);
            out << "\n";
        }
        if (eng.IsSlicer(c)) { // slicerN=the loop, slicerpN=parameters, slicerrevN=reversed slices
            auto sl = eng.Slices(c);
            out << "slicer" << c + 1 << "=" << (sl && sl->sample ? storePath(sl->sample->path) : std::string()) << "\nslicerp" << c + 1 << "=";
            for (int k = 0; k < SlicerParams::kCount; ++k) out << (k ? "," : "") << eng.slicer[c].Get(k);
            out << "\nslicerrev" << c + 1 << "=";
            bool first = true;
            if (sl)
                for (size_t i = 0; i < sl->reverse.size(); ++i)
                    if (sl->reverse[i]) { out << (first ? "" : ",") << i; first = false; }
            out << "\n";
        }
        if (eng.IsMono(c)) { // monoN=all synth parameters
            out << "mono" << c + 1 << "=";
            for (int k = 0; k < MonoParams::kCount; ++k) out << (k ? "," : "") << eng.mono[c].Get(k);
            out << "\n";
        }
        if (eng.IsHexSynth(c)) { // hexN=all synth parameters
            out << "hex" << c + 1 << "=";
            for (int k = 0; k < HexParams::kCount; ++k) out << (k ? "," : "") << eng.hex[c].Get(k);
            out << "\n";
        }
        out << "strip" << c + 1 << "=" << strip(eng.strip[c]) << "\n";
        if (auto s = eng.ChannelSample(c)) {
            const SamplerParams& sp = eng.sampler[c];
            char b[128];
            std::snprintf(b, sizeof b, "%d,%d,%d,%.4f,%.4f,%.5f,%.5f", sp.root.load(), sp.oneShot ? 1 : 0, sp.reverse ? 1 : 0,
                          sp.attack.load(), sp.release.load(), sp.start.load(), sp.end.load());
            out << "sample" << c + 1 << "=" << storePath(s->path) << "\nsampler" << c + 1 << "=" << b << "\n";
        }
    }
    out << "buses=" << eng.Buses() << "\n";
    for (int b = 0; b < eng.Buses(); ++b) out << "bus" << b + 1 << "=" << strip(eng.bus[b]) << "\n";
    for (int c = 0; c < kChannels; ++c)
        if (std::any_of(std::begin(eng.strip[c].send), std::begin(eng.strip[c].send) + eng.Buses(), [](const auto& x) { return x.load() > 0; })) {
            out << "send" << c + 1 << "=";
            for (int b = 0; b < eng.Buses(); ++b) out << (b ? "," : "") << eng.strip[c].send[b].load();
            out << "\n";
        }
    for (int c = 0; c < kBusFx + eng.Buses(); ++c) {
        if (!eng.FxCount(c)) continue;
        out << fxKey(c) << "=";
        for (int i = 0; i < eng.FxCount(c); ++i) {
            const Effect* fx = eng.Fx(c, i);
            out << (i ? ";" : "") << fx->TypeId() << ":" << (fx->bypass ? 1 : 0) << ":";
            for (size_t k = 0; k < fx->Params().size(); ++k) out << (k ? "," : "") << fx->Get(int(k));
        }
        out << "\n";
    }
    out << "master=" << strip(eng.master) << "\n";
}

constexpr const char* kSongMarker = "[song]";
} // namespace

void LoadSession()
{
    // Preferences only: the program always starts with a new, empty song.
    std::ifstream in(sessionPath());
    values() = readValues(in);
    auto& v = values();
    AppState& st = State();
    auto geti = [&](const std::string& k, int def) { auto it = v.find(k); return it == v.end() ? def : std::atoi(it->second.c_str()); };
    NewSong(true);
    st.octave = std::clamp(geti("octave", 4), 0, 8);
    st.velocity = std::clamp(geti("velocity", 100), 1, 127);
    Midi().route = geti("midi_route", 0) ? MidiIn::Route::Multi : MidiIn::Route::Follow;
    st.songMode = geti("song_mode", 1) != 0;
    Audio().SetMetronome(geti("metronome", 0) != 0);
}

void SaveSession()
{
    std::error_code ec;
    const fs::path p = sessionPath();
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p);
    if (!out) return;
    const AppState& st = State();
    out << "# DS-DAW 2 preferences (songs are .dsong files: Open / Save Song)\n";
    out << "soundfont=" << Audio().DefaultSoundFont() << "\n"; // the default for new SoundFont channels
    out << "octave=" << st.octave << "\nvelocity=" << st.velocity << "\n";
    out << "song_mode=" << (st.songMode ? 1 : 0) << "\n";
    out << "metronome=" << (Audio().Metronome() ? 1 : 0) << "\n";
    out << "midi_route=" << (Midi().route == MidiIn::Route::Multi ? 1 : 0) << "\n";
}

/* ------------------------------------------------------------ song files */

std::string SongsDir() { return State().root + "/resources/songs"; }

std::string SongFilePath(const std::string& nameOrPath)
{
    std::string p = nameOrPath;
    if (fs::path(p).extension() != ".dsong") p += ".dsong";
    if (fs::path(p).is_absolute() || p.find('/') != std::string::npos) return p;
    return SongsDir() + "/" + p;
}

bool SaveSongFile(const std::string& path, std::string& error)
{
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp);
        if (!out) { error = "cannot write " + path; return false; }
        out << "# DS-DAW 2 song: instruments, samples, effects and mixer, then the song after " << kSongMarker << "\n";
        writeRack(out);
        out << kSongMarker << "\n";
        if (!State().song.save(out) || !out) { error = "cannot write " + path; return false; }
    }
    fs::rename(tmp, path, ec); // replace the old file only once the new one is complete
    if (ec) { error = "cannot write " + path + ": " + ec.message(); return false; }
    State().songFile = path;
    MarkSaved();
    return true;
}

bool LoadSongFile(const std::string& path, std::string& error)
{
    std::ifstream in(path);
    if (!in) { error = "cannot open " + path; return false; }
    const Values v = readValues(in, kSongMarker);
    Song song;
    if (!song.load(in)) { error = "not a DS-DAW song file: " + path; return false; }
    AppState& st = State();
    NewSong(true); // stop, clear rack / effects / mixer
    st.song = std::move(song);
    legacySf_.clear(); // songs from before per-channel SoundFonts name one for the whole rack
    if (auto it = v.find("soundfont"); it != v.end()) legacySf_ = loadPath(it->second);
    if (!legacySf_.empty() && !fs::exists(legacySf_)) legacySf_ = Audio().DefaultSoundFont();
    applyRack(v);
    st.currentPattern = 0;
    if (!st.song.patterns.empty()) st.selectPattern(st.song.patterns[0].id);
    st.songFile = path;
    st.touch();
    MarkSaved();
    st.notify("LOADED " + fs::path(path).stem().string());
    return true;
}

} // namespace daw
