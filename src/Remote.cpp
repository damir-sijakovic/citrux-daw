#include "Remote.h"
#include "NoteNames.h"
#include "AppState.h"
#include "Presets.h"
#include "Automation.h"
#include "Quantize.h"
#include "Groove.h"
#include "audio/PlayerFx.h"
#include "audio/StepSeqFx.h"
#include "audio/Dx7.h"
#include "audio/Engine.h"
#include "audio/OneSynth.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
#include <poll.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

// Commands (channels 1-32, 0 = master where noted; times in beats, 1 bar = 4 beats; pattern
// note starts are relative to the pattern start):
//   state                                  song, channels, patterns, clips, transport
//   presets [query]                        SoundFont presets (bank, program, name)
//   samples                                WAV files under resources/samples
//   effects                                effect types and their parameters
//   new [bpm]                              empty song, GM rack, no effects, mixer reset
//   channel_add soundfont|sample|hexwave|fm|wavetable -> new channel in the next free slot
//   string <ch> [param=value ...]          make the channel a String (plucked string) and set it
//   export_wav [path]                      the playlist into a WAV (default resources/exports/<song>.wav)
//   looper [rec|play|clear] [len=beats first= auto= loop= overdub=]   the Keyboard window's MIDI recorder
//   live_note <ch> <key> <velocity>        a note as from the keys / MIDI (velocity 0: off)
//   acid <ch> [param=value ...]            make the channel an Acid (bass line) synth and set it
//   oldtimer <ch> [param=value ...]        make the channel an Oldtimer (three-oscillator mono synth) and set it
//   noise <ch> [param=value ...]           make the channel a Noise Generator and set it
//   chip <ch> [param=value ...]            make the channel a Chip (4-bit sound chip) and set it
//   additive <ch> [shape=saw] [partials=100,50,33] [shape_b= partials_b=] [morph= morphenv= morphtime=] [param=value ...]   make the channel Additive (16 sine partials) and set it
//   spectral <ch> [shape=organ] [param=value ...]   make the channel Spectral (a painted picture of the sound) and set it
//   guitar <ch> [preset=name] [param=value ...]     make the channel a Guitar (Revitar 2's modelled strings) and set it
//   one <ch> [sy1=/path/patch.sy1 | bank=name patch=name|number] [preset=name] [name=patch name] [param=value ...]
//   sy1_banks [bank]                       the .sy1 banks (resources/sy1, Documents/citrux-files/sy1), or one bank's patches   make the channel One (a classic VA synth that plays .sy1 patches) and set it
//   squee <ch> [syx=/path/bank.syx] [patch=N|name] [preset=name] [name=] [param=value ...]   make the channel Squee (an 80s
//                                          three-oscillator wavetable synth: 75 waves, 4-pole filter, 4 envelopes, 3 LFOs) and set it;
//                                          syx= loads a program dump (1 or 40 programs), patch= picks one (1 = the first)
//   squee_bank <path.syx>                  the programs in a .syx program dump
//   pad <ch> [shape=choir] [shape_b=glass] [morph= morphenv= morphtime=] [preset=name] [param=value ...]   make the channel a Pad (FFT-built wide partials) and set it
//   drums <ch> [reset]                     make the channel a Drum Synth (the default kit: every GM drum, pads 1-47)
//   drum_pad <ch> <1-48> [model=] [key=36|none|clap] [level=] [pan=] [tune=] [decay=] [tone=] [snap=] [drive=] [velocity=] [choke=]
//   hexwave <ch> [param=value ...]         make the channel a HexWave synth and set its parameters
//   wavetables                             wavetables (built-in, and file: .wav under resources/wavetables)
//   wavetable <ch> [a=table] [b=table] [param=value ...]
//   wavetable2 <ch> [a=table] [b=table] [c=table] [preset=name] [param=value ...]   Wavetable 2 (warps, sub / noise, two filters,
//                                          3 envelopes, 2 LFOs, a mod matrix: mod1source=lfo1 mod1destination="a position"
//                                          mod1amount=40); a table: a wavetables name, a .wav path, audio=/path/any.wav|flac|ogg
//                                          (a table made from a sound) or drawn (harmonic bars); the mod osc: aringmod=50
//                                          aphasemod=30 modoscpitch=7; the stepper: step1..step16=-100..100, stepperdivision=1/16,
//                                          mod1source=stepper
//                                          make the channel a wavetable synth, pick tables, set parameters
//   fm <ch> [voice=bank/name|bank:N|name|init] [engine=modern|marki|opl] [volume=dB] [bendrange=st]
//         [wheelrange=0..99] [wheeltopitch= wheeltoamp= wheeltoegbias=on|off] [op1..op6=on|off]
//                                          make the channel FM (Dexed): a DX7 voice, settings ("dexed" = "fm")
//   dx7_voices [search]                    DX7 voices (.syx banks in resources/dx7) for fm <ch> voice=
//   channel_remove <ch>                    removes it with its patterns (not the last one)
//   bpm <value>
//   instrument <ch> <bank> <program>       SoundFont preset (drops a sample)
//   sample <ch> <path> [root= oneshot= reverse= loop= cut= attack=ms release=ms start=% end=%]
//   pattern_new <ch> <beats> [name]        -> id (also shown in the piano roll)
//   pattern_edit <id> [name=] [channel=] [length=beats]
//   pattern_delete <id>                    also deletes its clips
//   pattern <id>                           notes of a pattern
//   notes <id> replace|add key:start:length:velocity ...
//   clip <track> <pattern> <start> [length] -> id   (track 1-16)
//   clip_delete <id>
//   clips_clear [track]
//   track <n> <name>
//   mixer <ch|0> [volume=dB] [pan=-1..1] [mute=0|1] [solo=0|1]
//   fx_add <ch|0> <type> [param=value ...] -> index (1-based)
//   fx_set <ch|0> <index> [bypass=0|1] [preset=name] [param=value ...]   (also on fx_add; see effects)
//   fx_remove <ch|0> <index>
//   fx_move <ch|0> <index> up|down        reorder (note effects stay above audio effects)
//   fx_clear <ch|0>
//   play [song|pattern] [beat]  |  pause  |  stop
//   select <ch|0>                          select a channel (0 = master) in the UI
//   window <name> open|close               show or hide a window (effects, instrument, mixer, ...)
//   save                                   write the session (autosave) now
//   songs                                  .dsong files in resources/songs
//   song_save <name|path>                  save everything to resources/songs/<name>.dsong
//   song_load <name|path>                  replace everything with a saved song

namespace daw {

RemoteServer& Remote()
{
    static RemoteServer r;
    return r;
}

RemoteServer::~RemoteServer() { Stop(); }

std::string RemoteServer::SocketPath()
{
    if (const char* env = std::getenv("DSDAW_SOCKET"); env && *env) return env;
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    if (rt && *rt) return std::string(rt) + "/ds-daw2.sock";
    return "/tmp/ds-daw2-" + std::to_string(getuid()) + ".sock";
}

bool RemoteServer::Start()
{
    if (running_) return true;
    const std::string path = SocketPath();
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof addr.sun_path) {
        std::fprintf(stderr, "remote: socket path too long (%zu > %zu): %s (set DSDAW_SOCKET)\n", path.size(), sizeof addr.sun_path - 1, path.c_str());
        return false;
    }
    std::strcpy(addr.sun_path, path.c_str());

    // a live socket means another Citrux is running; a dead one is left over from a crash
    const int probe = socket(AF_UNIX, SOCK_STREAM, 0);
    if (probe >= 0) {
        const bool live = connect(probe, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
        close(probe);
        if (live) { std::fprintf(stderr, "remote: %s is in use (another Citrux running?)\n", path.c_str()); return false; }
    }
    unlink(path.c_str());

    listenFd_ = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listenFd_ < 0) return false;
    const mode_t old = umask(0177); // socket file 0600: only this user may connect
    const bool bound = bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) == 0;
    umask(old);
    if (!bound || listen(listenFd_, 4) != 0) {
        std::fprintf(stderr, "remote: cannot listen on %s: %s\n", path.c_str(), std::strerror(errno));
        close(listenFd_);
        listenFd_ = -1;
        return false;
    }
    running_ = true;
    thread_ = std::thread([this] { acceptLoop(); });
    std::printf("remote: listening on %s\n", path.c_str());
    return true;
}

void RemoteServer::Stop()
{
    if (!running_) return;
    running_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Request* r : queue_) { r->reply = R"({"ok":false,"error":"DAW is closing"})"; r->done = true; }
        queue_.clear();
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (listenFd_ >= 0) close(listenFd_);
    listenFd_ = -1;
    unlink(SocketPath().c_str());
}

void RemoteServer::acceptLoop()
{
    while (running_) {
        pollfd p{listenFd_, POLLIN, 0};
        if (poll(&p, 1, 200) <= 0) continue;
        const int fd = accept(listenFd_, nullptr, nullptr);
        if (fd >= 0) { serve(fd); close(fd); }
    }
}

// One client at a time; each line is queued for the UI thread and answered in order.
void RemoteServer::serve(int fd)
{
    std::string buf;
    char chunk[4096];
    while (running_) {
        pollfd p{fd, POLLIN, 0};
        const int pr = poll(&p, 1, 200);
        if (pr < 0) return;
        if (pr == 0) continue;
        const ssize_t n = read(fd, chunk, sizeof chunk);
        if (n <= 0) return;
        buf.append(chunk, size_t(n));
        if (buf.size() > (1u << 20)) return; // 1 MB without a newline: not our protocol
        for (size_t nl; (nl = buf.find('\n')) != std::string::npos;) {
            Request req;
            req.line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            {
                std::unique_lock<std::mutex> lock(mutex_);
                queue_.push_back(&req);
                if (!cv_.wait_for(lock, std::chrono::seconds(10), [&] { return req.done || !running_; })) {
                    queue_.erase(std::remove(queue_.begin(), queue_.end(), &req), queue_.end());
                    req.reply = R"j({"ok":false,"error":"DAW did not answer (UI busy?)"})j";
                } else if (!req.done) {
                    req.reply = R"({"ok":false,"error":"DAW is closing"})";
                }
            }
            req.reply += "\n";
            for (size_t off = 0; off < req.reply.size();) {
                const ssize_t w = write(fd, req.reply.data() + off, req.reply.size() - off);
                if (w <= 0) return;
                off += size_t(w);
            }
        }
    }
}

void RemoteServer::Poll()
{
    std::unique_lock<std::mutex> lock(mutex_);
    while (!queue_.empty()) {
        Request* r = queue_.front();
        queue_.pop_front();
        const std::string line = r->line;
        lock.unlock();
        std::string reply = handle(line);
        lock.lock();
        r->reply = std::move(reply);
        r->done = true;
    }
    lock.unlock();
    cv_.notify_all();
}

/* ------------------------------------------------------------ helpers */

namespace {

struct Error {
    std::string msg;
};
[[noreturn]] void fail(const std::string& m) { throw Error{m}; }

std::string q(const std::string& s) // JSON string
{
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o + "\"";
}
std::string num(double v)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.6g", v);
    return b;
}
std::string lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string squash(const std::string& s) // "Ping-pong" -> "pingpong", "1/8 D" -> "1/8d"
{
    std::string o;
    for (char c : lower(s))
        if (c != ' ' && c != '-' && c != '_') o += c;
    return o;
}

std::vector<std::string> tokenize(const std::string& line)
{
    std::vector<std::string> t;
    std::string cur;
    bool inQ = false, any = false;
    for (char c : line) {
        if (c == '"') { inQ = !inQ; any = true; }
        else if (!inQ && (c == ' ' || c == '\t' || c == '\r')) {
            if (any) { t.push_back(cur); cur.clear(); any = false; }
        } else { cur += c; any = true; }
    }
    if (any) t.push_back(cur);
    return t;
}

double toNum(const std::string& s, const char* what)
{
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (s.empty() || *end || !std::isfinite(v)) fail(std::string("bad ") + what + ": '" + s + "'");
    return v;
}
int toInt(const std::string& s, const char* what)
{
    const double v = toNum(s, what);
    if (v != std::floor(v)) fail(std::string("bad ") + what + ": '" + s + "'");
    return int(v);
}
bool toBool(const std::string& s)
{
    const std::string l = lower(s);
    if (l == "1" || l == "on" || l == "true" || l == "yes") return true;
    if (l == "0" || l == "off" || l == "false" || l == "no") return false;
    fail("bad on/off value: '" + s + "'");
}

// key=value words from index `from`
std::map<std::string, std::string> options(const std::vector<std::string>& t, size_t from)
{
    std::map<std::string, std::string> o;
    for (size_t i = from; i < t.size(); ++i) {
        const size_t eq = t[i].find('=');
        if (eq == std::string::npos || eq == 0) fail("expected name=value, got '" + t[i] + "'");
        o[squash(t[i].substr(0, eq))] = t[i].substr(eq + 1);
    }
    return o;
}

const std::string& arg(const std::vector<std::string>& t, size_t i, const char* what)
{
    if (i >= t.size()) fail(std::string("missing ") + what);
    return t[i];
}

int channelArg(const std::string& s, bool allowMaster, bool use = true) // 1-based (0 = master) -> engine index
{
    if (allowMaster && lower(s) == "master") return kMasterFx;
    if (allowMaster && lower(s).rfind("bus", 0) == 0) { // send bus: bus1..bus4
        const int b = toInt(s.substr(3), "bus");
        if (b < 1 || b > Audio().Buses()) fail("there is no send bus " + s.substr(3) + " (" + std::to_string(Audio().Buses()) + " exist; see bus_add)");
        return kBusFx + b - 1;
    }
    const int c = toInt(s, "channel");
    if (c == 0 && allowMaster) return kMasterFx;
    if (c < 1 || c > kChannels) fail("channel must be 1-" + std::to_string(kChannels) + (allowMaster ? " (or 0 = master)" : ""));
    if (use) UseChannel(c - 1); // giving a channel something brings it into the rack
    else if (!ChannelUsed(c - 1)) fail("channel " + std::to_string(c) + " is not in the rack");
    return c - 1;
}

Pattern& patternArg(const std::string& s)
{
    Pattern* p = State().song.findPattern(toInt(s, "pattern id"));
    if (!p) fail("no pattern with id " + s);
    return *p;
}

const char* const* const kNames = kPitchNames;
std::string noteName(int k) { return std::string(kNames[k % 12]) + std::to_string(k / 12 - 1); }

// a DX7 voice by "bank/name", "bank:number" or "name" (the first match); fails if there is none
Dx7Voice findDx7Voice(const std::string& want)
{
    const size_t sep = want.find_first_of("/:");
    const std::string bankWant = sep == std::string::npos ? "" : squash(want.substr(0, sep));
    const std::string voiceWant = sep == std::string::npos ? want : want.substr(sep + 1);
    const bool byNumber = sep != std::string::npos && want[sep] == ':';
    for (const Dx7Bank& b : Dx7Banks(State().root, UserFilesDir() + "/dx7")) {
        if (!bankWant.empty() && squash(b.name) != bankWant) continue;
        for (size_t i = 0; i < b.voices.size(); ++i)
            if (byNumber ? std::to_string(i + 1) == voiceWant : squash(b.voices[i].name) == squash(voiceWant)) return b.voices[i];
    }
    fail("no DX7 voice '" + want + "' (see dx7_voices; banks are the .syx files in resources/dx7)");
    return {};
}

// a SoundFont argument: absolute, or a name in resources/soundfonts, or relative to the project
std::string soundFontPath(std::string path)
{
    if (std::filesystem::path(path).is_absolute()) return FindSoundFont(path);
    const std::string in = State().root + "/resources/soundfonts/" + path;
    if (std::filesystem::exists(in)) return in;
    if (std::filesystem::exists(in + ".sf2")) return in + ".sf2";
    if (const std::string sys = FindSoundFont(in + (std::filesystem::path(path).has_extension() ? "" : ".sf2")); std::filesystem::exists(sys)) return sys; // the distro's
    return State().root + "/" + path;
}

std::string channelJson(int c)
{
    Engine& eng = Audio();
    std::string name = eng.ChannelName(c); // a SoundFont program change is applied by the audio thread: name the requested one
    if (const Preset* p = eng.FindPreset(c, eng.RequestedBank(c), eng.RequestedProgram(c)); p && !eng.IsSampler(c) && !eng.IsSynth(c))
        name = p->name;
    std::string o = "{\"channel\":" + std::to_string(c + 1) + ",\"name\":" + q(name);
    if (eng.IsDexed(c)) {
        const DexedParams& d = eng.dexed[c];
        o += ",\"type\":\"fm\",\"voice\":" + q(d.name) + ",\"algorithm\":" + std::to_string(d.voice[134] + 1) + ",\"operators\":\"";
        for (int k = 0; k < 6; ++k) o += (d.voice[155] & (1 << (5 - k))) ? char('1' + k) : '-';
        o += "\",\"params\":{";
        const auto& ps = DexedParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], d.Get(int(k))));
        o += "}";
    } else if (eng.IsWavetable(c)) {
        const WtParams& w = eng.wt[c];
        auto tname = [](const std::string& id) { return id.rfind("builtin:", 0) == 0 ? id.substr(8) : id; };
        o += ",\"type\":\"wavetable\",\"a\":" + q(tname(w.table[0])) + ",\"b\":" + q(tname(w.table[1])) + ",\"params\":{";
        const auto& ps = WtParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], w.Get(int(k))));
        o += "}";
    } else if (eng.IsWt2(c)) {
        const Wt2Params& w = eng.wt2[c];
        auto tname = [](const std::string& id) { return id.rfind("builtin:", 0) == 0 ? id.substr(8) : id.rfind("drawn:", 0) == 0 ? std::string("drawn") : id; };
        o += ",\"type\":\"wavetable2\",\"a\":" + q(tname(w.table[0])) + ",\"b\":" + q(tname(w.table[1])) + ",\"c\":" + q(tname(w.table[2])) + ",\"params\":{";
        const auto& ps = Wt2Params::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], w.Get(int(k))));
        o += "}";
    } else if (eng.IsSlicer(c)) {
        auto sl = eng.Slices(c);
        o += ",\"type\":\"slicer\",\"loop\":" + q(sl && sl->sample ? sl->sample->path : std::string()) + ",\"slices\":" +
             std::to_string(sl ? sl->starts.size() : 0) + ",\"loop_bpm\":" + num(sl ? std::round(sl->Bpm() * 10) / 10 : 0) + ",\"params\":{";
        const auto& ps = SlicerParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.slicer[c].Get(int(k))));
        o += "}";
    } else if (eng.IsDrumSynth(c)) {
        const DrumKit& kit = eng.drum[c];
        o += ",\"type\":\"drums\",\"pads\":[";
        const auto& ps = DrumPadParams::Params();
        for (int p = 0; p < DrumKit::kPads; ++p) {
            o += std::string(p ? "," : "") + "{\"pad\":" + std::to_string(p + 1) + ",\"name\":" + q(kit.PadName(p));
            for (size_t k = 0; k < ps.size(); ++k) o += "," + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], kit.Get(p, int(k))));
            o += "}";
        }
        o += "]";
    } else if (eng.IsAdditive(c)) {
        o += ",\"type\":\"additive\",\"params\":{";
        const auto& ps = AdditiveParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.additive[c].Get(int(k))));
        o += "}";
    } else if (eng.IsSpectral(c)) {
        o += ",\"type\":\"spectral\",\"params\":{";
        const auto& ps = SpectralParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.spectral[c].Get(int(k))));
        o += "}";
    } else if (eng.IsGranular(c)) {
        o += ",\"type\":\"granular\",\"sample\":" + q(eng.GranularSample(c) ? eng.GranularSample(c)->path : std::string()) + ",\"params\":{";
        const auto& ps = GranularParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.gran[c].Get(int(k))));
        o += "}";
    } else if (eng.IsVocal(c)) {
        o += ",\"type\":\"vocal\",\"voice\":" + q(eng.VocalVoice(c)) + ",\"params\":{";
        const auto& ps = VocalParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.vocal[c].Get(int(k))));
        o += "}";
    } else if (eng.IsDrumSampler(c)) {
        o += ",\"type\":\"drumsampler\",\"startingnote\":" + q(noteName(eng.dsamp[c].StartKey())) + ",\"pads\":[";
        auto pads = eng.DrumPads(c);
        const auto& pp = DrumSamplerParams::PadParams();
        for (int p = 0; p < DrumSamplerParams::kPads; ++p) {
            o += std::string(p ? "," : "") + "{\"pad\":" + std::to_string(p + 1) + ",\"sample\":" + q(pads && pads->pad[p] ? pads->pad[p]->path : std::string());
            for (int w = 0; w < DrumSamplerParams::kPerPad; ++w)
                o += "," + q(squash(pp[size_t(w + 1)].name)) + ":" + q(FormatParam(pp[size_t(w + 1)], eng.dsamp[c].Get(DrumSamplerParams::Index(p, w))));
            o += "}";
        }
        o += "]";
    } else if (eng.IsChip(c)) {
        o += ",\"type\":\"chip\",\"params\":{";
        const auto& ps = ChipParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.chip[c].Get(int(k))));
        o += "}";
    } else if (eng.IsNoiseGen(c)) {
        o += ",\"type\":\"noise\",\"params\":{";
        const auto& ps = NoiseGenParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.ngen[c].Get(int(k))));
        o += "}";
    } else if (eng.IsOldtimer(c)) {
        o += ",\"type\":\"oldtimer\",\"params\":{";
        const auto& ps = OldParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.old[c].Get(int(k))));
        o += "}";
    } else if (eng.IsAcid(c)) {
        o += ",\"type\":\"acid\",\"params\":{";
        const auto& ps = AcidParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.acid[c].Get(int(k))));
        o += "}";
    } else if (eng.IsSquee(c)) {
        o += ",\"type\":\"squee\",\"patch\":" + q(eng.squee[c].patchName) + ",\"bank\":" + q(eng.squee[c].bankFile) + ",\"program\":" + std::to_string(eng.squee[c].program + 1) + ",\"params\":{";
        const auto& ps = SqueeParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.squee[c].Get(int(k))));
        o += "}";
    } else if (eng.IsOne(c)) {
        o += ",\"type\":\"one\",\"patch\":" + q(eng.one[c].patchName) + ",\"params\":{";
        const auto& ps = OneParams::Params();
        bool first = true;
        for (size_t k = 0; k < ps.size(); ++k)
            if (ps[k].kind != ParamInfo::Kind::Hidden) { o += std::string(first ? "" : ",") + q(squash(ps[k].name)) + ":" + q(eng.one[c].Text(int(k))); first = false; }
        o += "}";
    } else if (eng.IsPad(c)) {
        o += ",\"type\":\"pad\",\"params\":{";
        const auto& ps = PadParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.pad[c].Get(int(k))));
        o += "}";
    } else if (eng.IsGuitar(c)) {
        o += ",\"type\":\"guitar\",\"params\":{";
        const auto& ps = GuitarParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.guitar[c].Get(int(k))));
        o += "}";
    } else if (eng.IsString(c)) {
        o += ",\"type\":\"string\",\"params\":{";
        const auto& ps = StringParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.strings[c].Get(int(k))));
        o += "}";
    } else if (eng.IsMono(c)) {
        o += ",\"type\":\"mono\",\"params\":{";
        const auto& ps = MonoParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.mono[c].Get(int(k))));
        o += "}";
    } else if (eng.IsHexSynth(c)) {
        o += ",\"type\":\"hexwave\",\"params\":{";
        const auto& ps = HexParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.hex[c].Get(int(k))));
        o += "}";
    } else if (eng.IsSampler(c) && !eng.ChannelSample(c)) {
        o += ",\"type\":\"sample\",\"path\":\"\",\"empty\":true";
    } else if (auto s = eng.ChannelSample(c)) {
        const SamplerParams& p = eng.sampler[c];
        o += ",\"type\":\"sample\",\"path\":" + q(s->path) + ",\"seconds\":" + num(s->Seconds()) + ",\"root\":" + std::to_string(p.root.load()) +
             ",\"oneshot\":" + (p.oneShot ? "true" : "false") + ",\"loop\":" + (p.loop ? "true" : "false") + ",\"cut\":" + (p.cut ? "true" : "false");
    } else {
        o += ",\"type\":\"soundfont\",\"soundfont\":" + q(std::filesystem::path(eng.ChannelSoundFont(c)).filename().string()) +
             ",\"bank\":" + std::to_string(eng.RequestedBank(c)) + ",\"program\":" + std::to_string(eng.RequestedProgram(c)) + ",\"envelope\":{";
        const auto& ps = SfParams::Params();
        for (size_t k = 0; k < ps.size(); ++k) o += std::string(k ? "," : "") + q(squash(ps[k].name)) + ":" + q(FormatParam(ps[k], eng.sf[c].Get(int(k))));
        o += "}";
    }
    return o;
}

std::string stripJson(const Strip& s)
{
    return ",\"volume_db\":" + num(std::round(GainToDb(s.gain.load()) * 10) / 10) + ",\"pan\":" + num(s.pan.load()) +
           ",\"mute\":" + (s.mute ? "true" : "false") + ",\"solo\":" + (s.solo ? "true" : "false") + ",\"pre\":" + (s.pre ? "true" : "false") + ",\"route\":" + std::to_string(s.route.load()) +
           [&] { // the channel's sends: {"1": percent, ...} (buses it sends to)
               std::string o;
               for (int b = 0; b < Audio().Buses(); ++b)
                   if (s.send[b].load() > 0) o += std::string(o.empty() ? "" : ",") + "\"" + std::to_string(b + 1) + "\":" + num(std::round(s.send[b].load() * 1000) / 10);
               return o.empty() ? std::string() : ",\"sends\":{" + o + "}";
           }();
}

std::string fxListJson(int c)
{
    Engine& eng = Audio();
    std::string o = "[";
    for (int i = 0; i < eng.FxCount(c); ++i) {
        const Effect* fx = eng.Fx(c, i);
        o += std::string(i ? "," : "") + "{\"index\":" + std::to_string(i + 1) + ",\"type\":" + q(fx->TypeId()) +
             (fx->IsNoteFx() ? ",\"note_effect\":true" : "") +
             ",\"name\":" + q(fx->DisplayName()) +
             ",\"bypass\":" + (fx->bypass ? "true" : "false") + ",\"params\":{";
        const auto& ps = fx->Params();
        bool firstP = true;
        for (size_t k = 0; k < ps.size(); ++k) {
            if (ps[k].inView && ps[k].kind != ParamInfo::Kind::Choice && fx->ViewTag() && (std::string(fx->TypeId()) == "curvegate" || std::string(fx->TypeId()) == "waveshaper")) continue; // the curve's points
            o += std::string(firstP ? "" : ",") + q(ps[k].name) + ":" + q(FormatParam(ps[k], fx->Get(int(k))));
            firstP = false;
        }
        o += "}}";
    }
    return o + "]";
}

// target=<what automation calls it> (e.g. hex:1:17, fx:1:3:echo:2) or none: what a modulator moves
void setModTargetOpt(int c, int i, const std::map<std::string, std::string>& opts)
{
    auto it = opts.find("target");
    if (it == opts.end()) return;
    Effect* fx = Audio().Fx(c, i);
    if (!fx || !fx->IsModFx()) fail("target= is for modulators (lfo, random, follower, steps)");
    if (it->second == "none" || it->second.empty()) { SetModTarget(c, i, ""); return; }
    const std::string cur = ModTargetOf(c, i);
    std::string names;
    for (int type = 0; type < 3; ++type)
        for (const auto& [t, label] : ModTargetsFor(c, type, cur)) {
            if (t == it->second) { SetModTarget(c, i, t); return; }
            names += (names.empty() ? "" : ", ") + t;
        }
    fail("cannot modulate '" + it->second + "' (free targets: " + names + ")");
}

void setFxParams(Effect* fx, const std::map<std::string, std::string>& opts)
{
    const auto& ps = fx->Params();
    if (auto pr = opts.find("preset"); pr != opts.end()) { // a preset first, then the other settings on top
        const auto& list = fx->Presets();
        size_t found = list.size();
        for (size_t k = 0; k < list.size(); ++k)
            if (squash(list[k].name) == squash(pr->second)) found = k;
        if (found == list.size()) {
            std::string names;
            for (const auto& x : list) names += std::string(names.empty() ? "" : ", ") + x.name;
            fail(std::string(fx->Name()) + (list.empty() ? " has no presets" : " has no preset '" + pr->second + "' (has: " + names + ")"));
        }
        fx->ApplyPreset(found);
    }
    for (const auto& [key, val] : opts) {
        if (key == "bypass") { fx->bypass = toBool(val); continue; }
        if (key == "preset" || key == "target") continue; // target: a modulator's, set by the caller
        if (auto* sq = dynamic_cast<StepSeqFx*>(fx); sq && key == "lanes") { sq->SetData(val); continue; } // key,rate,steps,velocity,swing,cells;...
        if (auto* pl = dynamic_cast<PlayerFx*>(fx); pl && (key == "midi" || key == "notes")) { // a Player's notes: a MIDI file, or start,length,key,velocity;...
            if (key == "notes") { pl->SetData(val); continue; }
            std::string path = val;
            if (!path.empty() && path[0] != '/') path = State().root + "/" + path;
            std::vector<MidiNote> mn;
            std::string err;
            if (!ReadMidiNotes(path, mn, err)) fail(err);
            std::vector<PlayerFx::Note> notes;
            for (const MidiNote& n : mn) notes.push_back({n.start, n.length, n.key, n.vel});
            pl->SetNotes(std::move(notes));
            continue;
        }
        if (key == "file" && fx->UsesFile()) { // a sample for the effect (Convolution)
            std::string path = val;
            if (!path.empty() && path[0] != '/') path = State().root + "/" + path;
            if (!std::filesystem::is_regular_file(path)) fail("no such file: " + val);
            fx->SetFilePath(path);
            continue;
        }
        int idx = -1;
        for (size_t k = 0; k < ps.size(); ++k)
            if (squash(ps[k].name) == key) idx = int(k);
        if (idx < 0) {
            std::string names;
            for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
            fail(std::string(fx->Name()) + " has no parameter '" + key + "' (has: " + names + ")");
        }
        const ParamInfo& p = ps[size_t(idx)];
        float v;
        if (p.kind == ParamInfo::Kind::Hidden) fail(std::string(p.name) + " is set automatically");
        if (p.kind == ParamInfo::Kind::ChannelRef) { // "3", "ch3" or "off" / "none"
            std::string s = squash(val);
            if (s.rfind("ch", 0) == 0) s = s.substr(2);
            v = s == "off" || s == "none" || s == "0" ? 0.f : float(std::clamp(toInt(s, p.name), 0, kChannels));
            fx->Set(idx, v);
            continue;
        }
        if (p.kind == ParamInfo::Kind::SidechainRef) { // "3", "#3" or "off"
            const std::string s = squash(val);
            v = s == "off" || s == "0" ? 0.f : float(toInt(s[0] == '#' ? s.substr(1) : s, p.name));
            fx->Set(idx, v);
            continue;
        }
        if (p.kind == ParamInfo::Kind::Choice) {
            v = -1;
            for (size_t k = 0; k < p.choices.size(); ++k)
                if (squash(p.choices[k]) == squash(val)) v = float(k);
            for (size_t k = 0; k < p.choices.size() && v < 0; ++k) // labels like "1 Smooth": "1" means that one
                if (std::string(p.choices[k]).rfind(val + " ", 0) == 0) v = float(k);
            if (v < 0) {
                std::string list;
                for (const char* ch : p.choices) list += std::string(list.empty() ? "" : ", ") + ch;
                const bool numbered = !p.choices.empty() && std::isdigit(static_cast<unsigned char>(p.choices[0][0]));
                if (numbered) fail(std::string(p.name) + " must be one of: " + list);
                v = float(toInt(val, p.name));
            }
        } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
        else v = float(toNum(val, p.name));
        if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max) + (*p.unit ? std::string(" ") + p.unit : ""));
        fx->Set(idx, v);
    }
}

} // namespace

/* ------------------------------------------------------------ commands */

std::string RemoteServer::handle(const std::string& line)
{
    try {
        const std::vector<std::string> t = tokenize(line);
        if (t.empty()) fail("empty command");
        const std::string cmd = lower(t[0]);
        AppState& st = State();
        Song& song = st.song;
        Engine& eng = Audio();
        const std::string OK = "{\"ok\":true}";

        if (cmd == "state") {
            std::string o = "{\"ok\":true,\"bpm\":" + num(song.bpm) + ",\"playing\":" + (eng.Playing() ? "true" : "false") +
                            ",\"mode\":" + q(st.songMode ? "song" : "pattern") + ",\"position_beats\":" + num(eng.Position()) +
                            ",\"song_end_beats\":" + num(song.endBeat()) + ",\"default_soundfont\":" + q(std::filesystem::path(eng.DefaultSoundFont()).filename().string()) +
                            ",\"selected_channel\":" + std::to_string(st.master ? 0 : st.channel + 1) + ",\"current_pattern\":" + std::to_string(st.currentPattern);
            o += ",\"channels\":[";
            bool firstCh = true;
            for (int c : UsedChannels()) {
                o += (firstCh ? "" : ",") + channelJson(c) + stripJson(eng.strip[c]);
                firstCh = false;
                if (eng.FxCount(c)) o += ",\"effects\":" + fxListJson(c);
                o += "}";
            }
            o += "],\"master\":{\"channel\":0,\"pitch\":" + num(eng.masterPitch.load()) + stripJson(eng.master) + ",\"effects\":" + fxListJson(kMasterFx) + "}";
            o += ",\"automation\":[";
            for (size_t i = 0; i < song.automation.size(); ++i) {
                const AutoLane& l = song.automation[i];
                o += std::string(i ? "," : "") + "{\"lane\":" + std::to_string(l.id) + ",\"target\":" + q(l.target) + ",\"name\":" +
                     q(DescribeAutoTarget(l.target).label) + ",\"on\":" + (l.on ? "true" : "false") + ",\"points\":[";
                for (size_t k = 0; k < l.points.size(); ++k)
                    o += std::string(k ? "," : "") + "[" + num(l.points[k].beat) + "," + q(FormatAutoValue(l.target, l.points[k].value)) + "]";
                o += "]}";
            }
            o += "]";
            o += ",\"buses\":[";
            for (int b = 0; b < eng.Buses(); ++b)
                o += std::string(b ? "," : "") + "{\"bus\":" + std::to_string(b + 1) + stripJson(eng.bus[b]) + ",\"effects\":" + fxListJson(kBusFx + b) + "}";
            o += "]";
            o += ",\"patterns\":[";
            for (size_t i = 0; i < song.patterns.size(); ++i) {
                const Pattern& p = song.patterns[i];
                o += std::string(i ? "," : "") + "{\"id\":" + std::to_string(p.id) + ",\"name\":" + q(p.name) + ",\"channel\":" +
                     std::to_string(p.channel + 1) + ",\"length_beats\":" + num(p.length) + ",\"notes\":" + std::to_string(p.notes.size()) +
                     (p.groove.on() ? ",\"groove\":" + q(p.groove.name) : "") + "}";
            }
            o += "],\"groove_amount\":" + num(song.grooveAmount * 100) + ",\"tracks\":[";
            for (size_t i = 0; i < song.tracks.size(); ++i)
                o += std::string(i ? "," : "") + "{\"track\":" + std::to_string(i + 1) + ",\"name\":" + q(song.tracks[i].name) +
                     ",\"muted\":" + (song.tracks[i].muted ? "true" : "false") + "}";
            o += "],\"clips\":[";
            for (size_t i = 0; i < song.clips.size(); ++i) {
                const Clip& c = song.clips[i];
                o += std::string(i ? "," : "") + "{\"id\":" + std::to_string(c.id) + ",\"track\":" + std::to_string(c.track + 1) +
                     ",\"pattern\":" + std::to_string(c.patternId) + ",\"start_beat\":" + num(c.start) + ",\"length_beats\":" + num(c.length) +
                     ",\"muted\":" + (c.muted ? "true" : "false") + "}";
            }
            return o + "]}";
        }
        if (cmd == "presets") {
            std::string query, file;
            for (size_t i = 1; i < t.size(); ++i)
                if (lower(t[i]).rfind("soundfont=", 0) == 0) file = t[i].substr(10);
                else query += (query.empty() ? "" : " ") + lower(t[i]);
            std::string err;
            auto sf = Audio().OpenSoundFont(file.empty() ? eng.DefaultSoundFont() : soundFontPath(file), err);
            if (!sf) fail(err);
            std::string o = "{\"ok\":true,\"soundfont\":" + q(std::filesystem::path(sf->path).filename().string()) + ",\"presets\":[";
            bool first = true;
            for (const Preset& p : sf->presets) {
                if (!query.empty() && lower(p.name).find(query) == std::string::npos) continue;
                o += std::string(first ? "" : ",") + "{\"bank\":" + std::to_string(p.bank) + ",\"program\":" + std::to_string(p.program) +
                     ",\"name\":" + q(p.name) + "}";
                first = false;
            }
            return o + "]}";
        }
        if (cmd == "samples") {
            namespace fs = std::filesystem;
            std::vector<std::string> files;
            std::error_code ec;
            const fs::path dir = fs::path(st.root) / "resources" / "samples";
            for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                if (it->is_regular_file(ec) && (lower(it->path().extension().string()) == ".wav" || (lower(it->path().extension().string()) == ".flac" || lower(it->path().extension().string()) == ".ogg")))
                    files.push_back(it->path().string());
            std::sort(files.begin(), files.end());
            std::string o = "{\"ok\":true,\"samples\":[";
            for (size_t i = 0; i < files.size(); ++i) o += (i ? "," : "") + q(files[i]);
            return o + "]}";
        }
        if (cmd == "effects") {
            std::string o = "{\"ok\":true,\"effects\":[";
            bool first = true;
            for (const EffectType& et : EffectTypes()) {
                auto fx = MakeEffect(et.id);
                o += std::string(first ? "" : ",") + "{\"type\":" + q(et.id) + ",\"info\":" + q(et.info) + ",\"params\":[";
                first = false;
                const auto& ps = fx->Params();
                bool firstParam = true;
                for (size_t k = 0; k < ps.size(); ++k) {
                    const ParamInfo& p = ps[k];
                    if (p.kind == ParamInfo::Kind::Hidden) continue;
                    o += std::string(firstParam ? "" : ",") + "{\"name\":" + q(squash(p.name)) + ",\"default\":" + num(p.def);
                    firstParam = false;
                    if (p.kind == ParamInfo::Kind::SidechainRef) o += ",\"sidechain_id\":\"ID of a Sidechain effect (see its name, e.g. Sidechain #2), or off\"";
                    else if (p.kind == ParamInfo::Kind::Choice) {
                        o += ",\"choices\":[";
                        for (size_t c = 0; c < p.choices.size(); ++c) o += (c ? "," : "") + q(p.choices[c]);
                        o += "]";
                    } else if (p.kind == ParamInfo::Kind::Toggle) o += ",\"toggle\":true";
                    else o += ",\"min\":" + num(p.min) + ",\"max\":" + num(p.max) + ",\"unit\":" + q(p.unit);
                    o += "}";
                }
                o += "]";
                if (!fx->Presets().empty()) {
                    o += ",\"presets\":[";
                    for (size_t k = 0; k < fx->Presets().size(); ++k) o += (k ? "," : "") + q(fx->Presets()[k].name);
                    o += "]";
                }
                o += "}";
            }
            return o + "]}";
        }
        if (cmd == "new") {
            NewSong();
            if (t.size() > 1) song.bpm = std::clamp(toNum(t[1], "bpm"), 20.0, 400.0);
            st.touch();
            return "{\"ok\":true,\"pattern\":" + std::to_string(st.currentPattern) + "}";
        }
        if (cmd == "auto") { // auto <target> <beat>:<value> ... (value in the parameter's units: dB, Hz, %...): the lane's points
            const std::string target = arg(t, 1, "target (vol:3, pan:3, send:3:1, fx:3:1:echo:2, mono:4:17 ...)");
            const int id = AddAutomationLane(target);
            if (!id) fail("can not automate '" + target + "' (see auto_targets)");
            AutoLane* l = song.findLane(id);
            if (t.size() > 2) l->points.clear();
            for (size_t i = 2; i < t.size(); ++i) {
                const size_t c = t[i].find(':');
                if (c == std::string::npos) fail("points are beat:value ('" + t[i] + "')");
                float norm = 0;
                if (!AutoValueFromUnits(target, toNum(t[i].substr(c + 1), "value"), norm)) fail("bad value '" + t[i] + "'");
                l->points.push_back({std::max(0.0, toNum(t[i].substr(0, c), "beat")), norm});
            }
            std::sort(l->points.begin(), l->points.end(), [](const AutoPoint& a, const AutoPoint& b) { return a.beat < b.beat; });
            st.touch();
            return "{\"ok\":true,\"lane\":" + std::to_string(id) + ",\"label\":" + q(DescribeAutoTarget(target).label) + ",\"points\":" + std::to_string(l->points.size()) + "}";
        }
        if (cmd == "auto_clear") { // auto_clear [target]: one lane, or all
            if (t.size() > 1) {
                for (const AutoLane& l : song.automation)
                    if (l.target == t[1]) { RemoveAutomationLane(l.id); return OK; }
                fail("no lane for '" + t[1] + "'");
            }
            song.automation.clear();
            st.autoLane = 0;
            st.touch();
            return OK;
        }
        if (cmd == "auto_targets") { // auto_targets <channel|0|bN>: what can be automated there
            const int c = channelArg(arg(t, 1, "channel"), true, false);
            std::string o = "{\"ok\":true,\"targets\":[";
            bool first = true;
            for (const auto& [tg, label] : AutoTargetsFor(c)) {
                o += std::string(first ? "" : ",") + "{\"target\":" + q(tg) + ",\"name\":" + q(label) + "}";
                first = false;
            }
            return o + "]}";
        }
        if (cmd == "loop") { // loop <start beat> <end beat> | loop auto: the song loop (Song mode)
            const std::string a1 = lower(arg(t, 1, "start beat or auto"));
            if (a1 == "auto") song.loopStart = song.loopEnd = -1;
            else {
                const double a = toNum(a1, "start"), b = toNum(arg(t, 2, "end beat"), "end");
                if (a < 0 || b <= a) fail("the loop needs 0 <= start < end");
                song.loopStart = a;
                song.loopEnd = b;
            }
            st.touch();
            return "{\"ok\":true,\"loop_start\":" + num(song.LoopStart()) + ",\"loop_end\":" + num(song.LoopEnd()) + "}";
        }
        if (cmd == "audio_clip") { // audio_clip <path> [track 1-16] [beat] [fadein=ms] [fadeout=ms]: as a sample dropped on the playlist
            std::string path = arg(t, 1, "sample");
            if (!std::filesystem::path(path).is_absolute()) {
                const std::string inSamples = st.root + "/resources/samples/" + path;
                path = std::filesystem::exists(inSamples) ? inSamples : st.root + "/" + path;
            }
            size_t i = 2;
            const int track = t.size() > i && t[i].find('=') == std::string::npos ? toInt(t[i++], "track") - 1 : 0;
            const double beat = t.size() > i && t[i].find('=') == std::string::npos ? toNum(t[i++], "beat") : 0;
            std::string err;
            if (!AddPlaylistSample(path, track, beat, err)) fail(err);
            const int c = st.channel;
            for (const auto& [k, v] : options(t, i)) {
                if (k == "fadein") eng.sampler[c].attack = float(std::clamp(toNum(v, "fadein"), 0.0, 30000.0) / 1000);
                else if (k == "fadeout") eng.sampler[c].fadeOut = float(std::clamp(toNum(v, "fadeout"), 0.0, 30000.0) / 1000);
                else fail("unknown option '" + k + "' (fadein, fadeout)");
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + ",\"pattern\":" + std::to_string(st.currentPattern) + "}";
        }
        if (cmd == "block_save") { // block_save <pattern> <name>: into resources/presets/block/<name>.block
            const Pattern& p = patternArg(arg(t, 1, "pattern id"));
            std::string name = arg(t, 2, "block name");
            const std::string path = PresetRoot() + "/block/" + name + (name.size() > 6 && name.substr(name.size() - 6) == ".block" ? "" : ".block");
            std::string err;
            if (!SaveBlockFile(path, p.id, err)) fail(err);
            ++st.presetRevision;
            return "{\"ok\":true,\"path\":" + q(path) + "}";
        }
        if (cmd == "block_load") { // block_load <name or path> [track 1-16] [beat]: as a drop on the playlist
            std::string path = arg(t, 1, "block");
            if (!std::filesystem::path(path).is_absolute()) path = PresetRoot() + "/block/" + path;
            if (!std::filesystem::exists(path) && std::filesystem::exists(path + ".block")) path += ".block";
            const int track = t.size() > 2 ? toInt(t[2], "track") - 1 : 0;
            const double beat = t.size() > 3 ? toNum(t[3], "beat") : 0;
            std::string err;
            if (!LoadBlockFile(path, track, beat, err)) fail(err);
            return "{\"ok\":true,\"channel\":" + std::to_string(st.channel + 1) + ",\"pattern\":" + std::to_string(st.currentPattern) + "}";
        }
        if (cmd == "channel_replace") { // channel_replace <ch> soundfont|sample|hexwave|fm|wavetable|mono|slicer: patterns, mixer, effects stay
            const int c = channelArg(arg(t, 1, "channel"), false, false);
            const std::string kind = lower(arg(t, 2, "instrument kind"));
            if (kind != "soundfont" && kind != "sample" && kind != "hexwave" && kind != "fm" && kind != "dexed" && kind != "wavetable" && kind != "mono" && kind != "slicer" && kind != "drums" && kind != "string" && kind != "acid" && kind != "oldtimer" && kind != "noise" && kind != "empty" && kind != "chip" && kind != "drumsampler" && kind != "vocal" && kind != "granular" && kind != "additive" && kind != "spectral" && kind != "guitar" && kind != "pad" && kind != "one" && kind != "wavetable2" && kind != "squee")
                fail("channel_replace takes soundfont, sample, hexwave, fm, wavetable, mono, slicer, drums, string, acid, oldtimer, noise, empty, chip, drumsampler, vocal, granular, additive, spectral, guitar, pad, one, wavetable2 or squee");
            ReplaceInstrument(c, kind == "sample" ? Instrument::Sample : kind == "hexwave" ? Instrument::HexWave : kind == "mono" ? Instrument::Mono : kind == "drums" ? Instrument::Drums : kind == "string" ? Instrument::String : kind == "acid" ? Instrument::Acid : kind == "oldtimer" ? Instrument::Oldtimer : kind == "noise" ? Instrument::NoiseGen : kind == "empty" ? Instrument::Empty : kind == "drumsampler" ? Instrument::DrumSampler : kind == "vocal" ? Instrument::Vocal : kind == "granular" ? Instrument::Granular : kind == "additive" ? Instrument::Additive : kind == "spectral" ? Instrument::Spectral : kind == "guitar" ? Instrument::Guitar : kind == "pad" ? Instrument::Pad : kind == "one" ? Instrument::One : kind == "wavetable2" ? Instrument::Wavetable2 : kind == "squee" ? Instrument::Squee : kind == "chip" ? Instrument::Chip
                                 : kind == "slicer" ? Instrument::Slicer : kind == "wavetable" ? Instrument::Wavetable
                                 : kind == "fm" || kind == "dexed" ? Instrument::Dexed : Instrument::SoundFont);
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "channel_add") { // channel_add soundfont|sample|hexwave -> the new channel
            const std::string kind = lower(arg(t, 1, "soundfont, sample or hexwave"));
            if (kind != "soundfont" && kind != "sample" && kind != "hexwave" && kind != "fm" && kind != "wavetable" && kind != "dexed" && kind != "mono" && kind != "slicer" && kind != "drums" && kind != "string" && kind != "acid" && kind != "oldtimer" && kind != "noise" && kind != "empty" && kind != "chip" && kind != "drumsampler" && kind != "vocal" && kind != "granular" && kind != "additive" && kind != "spectral" && kind != "guitar" && kind != "pad" && kind != "one" && kind != "wavetable2" && kind != "squee")
                fail("channel_add takes soundfont, sample, hexwave, fm (Dexed), wavetable, mono, slicer, drums (Drum Synth), string, acid, oldtimer, noise, empty, chip, drumsampler, vocal, granular, additive, spectral, guitar, pad, one, wavetable2 or squee");
            const int c = AddInstrument(kind == "sample" ? Instrument::Sample : kind == "hexwave" ? Instrument::HexWave : kind == "mono" ? Instrument::Mono : kind == "drums" ? Instrument::Drums : kind == "string" ? Instrument::String : kind == "acid" ? Instrument::Acid : kind == "oldtimer" ? Instrument::Oldtimer : kind == "noise" ? Instrument::NoiseGen : kind == "empty" ? Instrument::Empty : kind == "drumsampler" ? Instrument::DrumSampler : kind == "vocal" ? Instrument::Vocal : kind == "granular" ? Instrument::Granular : kind == "additive" ? Instrument::Additive : kind == "spectral" ? Instrument::Spectral : kind == "guitar" ? Instrument::Guitar : kind == "pad" ? Instrument::Pad : kind == "one" ? Instrument::One : kind == "wavetable2" ? Instrument::Wavetable2 : kind == "squee" ? Instrument::Squee : kind == "chip" ? Instrument::Chip : kind == "slicer" ? Instrument::Slicer
                                        : kind == "wavetable" ? Instrument::Wavetable : kind == "dexed" || kind == "fm" ? Instrument::Dexed
                                        : Instrument::SoundFont);
            if (c < 0) fail("all " + std::to_string(kChannels) + " channels are in use");
            return "{\"ok\":true,\"channel\":" + std::to_string(c + 1) + "}";
        }
        if (cmd == "fm" || cmd == "dexed") { // dexed <ch> [voice=bank/name|bank:N|name|init] [engine=] [volume=] ... [opN=on|off]
            const int c = channelArg(arg(t, 1, "channel"), false);
            const auto opts = options(t, 2);
            const auto& ps = DexedParams::Params();
            std::optional<Dx7Voice> voice;
            bool init = false;
            if (auto vv = opts.find("voice"); vv != opts.end()) {
                if (squash(vv->second) == "init") init = true;
                else voice = findDx7Voice(vv->second);
            }
            std::vector<std::pair<int, float>> sets;
            int opsOn = 0, opsOff = 0; // bit masks (bit 5 - k = operator k+1)
            for (const auto& [k, val] : opts) {
                if (k == "voice") continue;
                if (k.size() == 3 && k.rfind("op", 0) == 0 && k[2] >= '1' && k[2] <= '6') {
                    (toBool(val) ? opsOn : opsOff) |= 1 << (5 - (k[2] - '1'));
                    continue;
                }
                int idx = -1;
                for (size_t i = 0; i < ps.size(); ++i)
                    if (squash(ps[i].name) == k) idx = int(i);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("FM (Dexed) has no parameter '" + k + "' (voice, " + names + ", op1..op6=on|off)");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v = -1;
                if (p.kind == ParamInfo::Kind::Choice) {
                    for (size_t i = 0; i < p.choices.size(); ++i)
                        if (squash(p.choices[i]) == squash(val)) v = float(i);
                    if (v < 0) fail(k + " must be modern, marki or opl");
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else {
                    v = float(toNum(val, k.c_str()));
                    if (v < p.min || v > p.max) fail(k + " must be " + num(p.min) + ".." + num(p.max));
                }
                sets.emplace_back(idx, v);
            }
            DexedParams& d = eng.dexed[c];
            if (!eng.IsDexed(c)) { d.Reset(); UseChannel(c); eng.SetDexed(c); }
            if (init || voice) {
                const uint8_t ops = d.voice[155];
                if (init) { d.voice = DexedParams::InitVoice(); d.name = "INIT VOICE"; }
                else { std::copy(voice->d.begin(), voice->d.end(), d.voice.begin()); d.name = voice->name; }
                d.voice[155] = ops ? ops : 0x3f;
            }
            d.voice[155] = uint8_t((d.voice[155] | opsOn) & ~opsOff & 0x3f);
            for (const auto& [i, v] : sets) d.Set(i, v);
            eng.SendDexedVoice(c);
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "dx7_voices") { // dx7_voices [search]: the DX7 banks under resources/dx7
            const std::string query = t.size() > 1 ? squash(t[1]) : "";
            std::string o = "{\"ok\":true,\"banks\":[";
            bool firstBank = true;
            for (const Dx7Bank& b : Dx7Banks(st.root, UserFilesDir() + "/dx7")) {
                std::string vs;
                for (size_t i = 0; i < b.voices.size(); ++i)
                    if (query.empty() || squash(b.voices[i].name).find(query) != std::string::npos)
                        vs += std::string(vs.empty() ? "" : ",") + q(std::to_string(i + 1) + " " + b.voices[i].name);
                if (vs.empty() && !query.empty()) continue;
                o += std::string(firstBank ? "" : ",") + "{\"bank\":" + q(b.name) + ",\"voices\":[" + vs + "]}";
                firstBank = false;
            }
            return o + "]}";
        }
        if (cmd == "wavetables") { // built-in and file wavetables
            std::string o = "{\"ok\":true,\"wavetables\":[";
            bool first = true;
            for (const WavetableInfo& w : WavetableList(st.root)) {
                o += std::string(first ? "" : ",") + q(w.id.rfind("builtin:", 0) == 0 ? w.name : "file:" + w.name);
                first = false;
            }
            return o + "]}";
        }
        if (cmd == "wavetable") { // wavetable <ch> [a=table] [b=table] [param=value ...]
            const int c = channelArg(arg(t, 1, "channel"), false);
            const auto opts = options(t, 2);
            const auto& ps = WtParams::Params();
            // check everything first: a bad name or value changes nothing
            std::string ids[2];
            for (int o = 0; o < 2; ++o)
                if (auto tv = opts.find(o ? "b" : "a"); tv != opts.end()) {
                    std::string want = tv->second;
                    if (want.rfind("file:", 0) == 0) want = want.substr(5);
                    for (const WavetableInfo& w : WavetableList(st.root))
                        if (squash(w.name) == squash(want) || w.id == tv->second) ids[o] = w.id;
                    std::error_code ec;
                    if (ids[o].empty() && lower(std::filesystem::path(want).extension().string()) == ".wav" && std::filesystem::is_regular_file(want, ec))
                        ids[o] = want; // any .wav file by its path
                    if (ids[o].empty()) fail("no wavetable '" + tv->second + "' (see wavetables, or give a .wav path)");
                }
            std::vector<std::pair<int, float>> sets;
            for (const auto& [k, val] : opts) {
                if (k == "a" || k == "b") continue;
                int idx = -1;
                for (size_t i = 0; i < ps.size(); ++i)
                    if (squash(ps[i].name) == k) idx = int(i);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("the wavetable synth has no parameter '" + k + "' (a=table, b=table, " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v = -1;
                if (p.kind == ParamInfo::Kind::Choice) {
                    auto norm = [](const std::string& x) { // "Sample & hold" = "sampleandhold"
                        std::string o;
                        for (char ch : squash(x)) o += ch == '&' ? std::string("and") : std::string(1, ch);
                        return o;
                    };
                    for (size_t i = 0; i < p.choices.size(); ++i)
                        if (norm(p.choices[i]) == norm(val)) v = float(i);
                    if (v < 0) {
                        std::string cs;
                        for (const char* ch : p.choices) cs += std::string(cs.empty() ? "" : ", ") + ch;
                        fail(k + " must be one of: " + cs);
                    }
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else {
                    v = float(toNum(val, k.c_str()));
                    if (v < p.min || v > p.max) fail(k + " must be " + num(p.min) + ".." + num(p.max));
                }
                sets.emplace_back(idx, v);
            }
            if (!eng.IsWavetable(c)) { eng.wt[c].Reset(); UseChannel(c); MakeWavetableSynth(c); }
            for (int o = 0; o < 2; ++o)
                if (!ids[o].empty()) {
                    std::string err;
                    if (!AssignWavetable(c, o, ids[o], err)) fail(err);
                }
            for (const auto& [i, v] : sets) eng.wt[c].Set(i, v);
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "wavetable2") { // wavetable2 <ch> [a=table] [b=table] [c=table] [preset=name] [param=value ...]
            const int c = channelArg(arg(t, 1, "channel"), false);
            const auto opts = options(t, 2);
            const auto& ps = Wt2Params::Params();
            // check everything first: a bad name or value changes nothing
            std::string ids[Wt2Params::kOscs];
            for (int o = 0; o < Wt2Params::kOscs; ++o)
                if (auto tv = opts.find(std::string(1, char('a' + o))); tv != opts.end()) {
                    std::string want = tv->second;
                    std::error_code ec;
                    if (squash(want) == "drawn") ids[o] = DefaultDrawnTableId();
                    else if (want.rfind("drawn:", 0) == 0) ids[o] = want;
                    else if (want.rfind("audio=", 0) == 0 || want.rfind("audio:", 0) == 0) {
                        if (!std::filesystem::is_regular_file(want.substr(6), ec)) fail("no such sound file: " + want.substr(6));
                        ids[o] = "audio:" + want.substr(6);
                    } else {
                        if (want.rfind("file:", 0) == 0) want = want.substr(5);
                        for (const WavetableInfo& w : WavetableList(st.root))
                            if (squash(w.name) == squash(want) || w.id == tv->second) ids[o] = w.id;
                        if (ids[o].empty() && lower(std::filesystem::path(want).extension().string()) == ".wav" && std::filesystem::is_regular_file(want, ec)) ids[o] = want;
                    }
                    if (ids[o].empty()) fail("no wavetable '" + tv->second + "' (see wavetables; or a .wav path, audio=/path/sound.wav, drawn)");
                }
            std::string presetPath;
            if (auto pr = opts.find("preset"); pr != opts.end()) {
                std::string names;
                std::error_code ec;
                for (const auto& f : std::filesystem::directory_iterator(InstrumentPresetDir("wavetable2"), ec)) {
                    if (f.path().extension() != ".preset") continue;
                    if (squash(f.path().stem().string()) == squash(pr->second)) presetPath = f.path().string();
                    names += (names.empty() ? "" : ", ") + f.path().stem().string();
                }
                if (presetPath.empty()) fail("no Wavetable 2 preset '" + pr->second + "' (has: " + names + ")");
            }
            std::vector<std::pair<int, float>> sets;
            for (const auto& [k, val] : opts) {
                if (k == "a" || k == "b" || k == "c" || k == "preset") continue;
                int idx = -1;
                for (size_t i = 0; i < ps.size(); ++i)
                    if (squash(ps[i].name) == k) idx = int(i);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("Wavetable 2 has no parameter '" + k + "' (a / b / c=table, preset=name, " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v = -1;
                if (p.kind == ParamInfo::Kind::Choice) {
                    auto norm = [](const std::string& x) { // "Sample & hold" = "sampleandhold", "FM (other osc)" = "fm"
                        std::string o;
                        for (char ch : squash(x)) {
                            if (ch == '(') break;
                            o += ch == '&' ? std::string("and") : std::string(1, ch);
                        }
                        return o;
                    };
                    for (size_t i = 0; i < p.choices.size(); ++i)
                        if (norm(p.choices[i]) == norm(val)) v = float(i);
                    if (v < 0) {
                        std::string cs;
                        for (const char* ch : p.choices) cs += std::string(cs.empty() ? "" : ", ") + ch;
                        fail(k + " must be one of: " + cs);
                    }
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else {
                    v = float(toNum(val, k.c_str()));
                    if (v < p.min || v > p.max) fail(k + " must be " + num(p.min) + ".." + num(p.max));
                }
                sets.emplace_back(idx, v);
            }
            if (!eng.IsWt2(c)) ReplaceInstrument(c, Instrument::Wavetable2);
            std::string err;
            if (!presetPath.empty() && !LoadInstrumentPreset(c, presetPath, err)) fail(err);
            for (int o = 0; o < Wt2Params::kOscs; ++o)
                if (!ids[o].empty() && !AssignWt2Table(c, o, ids[o], err)) fail(err);
            for (const auto& [i, v] : sets) eng.wt2[c].Set(i, v);
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "slicer") { // slicer <ch> [path] [param=value ...]: the beat slicer (path: absolute or in resources/samples)
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsSlicer(c)) { eng.slicer[c].Reset(); eng.SetSlicer(c); eng.SetSlices(c, nullptr); }
            size_t from = 2;
            if (t.size() > 2 && t[2].find('=') == std::string::npos) {
                std::string path = t[2];
                if (!std::filesystem::path(path).is_absolute()) {
                    const std::string inSamples = st.root + "/resources/samples/" + path;
                    path = std::filesystem::exists(inSamples) ? inSamples : st.root + "/" + path;
                }
                st.noticeTime = 0;
                if (!LoadSlicerSample(c, path)) fail(st.notice.empty() ? "cannot load " + path : st.notice);
                from = 3;
            }
            const auto& ps = SlicerParams::Params();
            bool reslice = false;
            for (const auto& [key, val] : options(t, from)) {
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("Slicer has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.slicer[c].Set(idx, v);
                reslice |= idx == SlicerParams::kSliceMode || idx == SlicerParams::kSensitivity || idx == SlicerParams::kBeats;
            }
            if (reslice) Reslice(c);
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "slicer_dump") { // slicer_dump <ch>: the slices into the channel's pattern
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsSlicer(c)) fail("channel " + std::to_string(c + 1) + " is not a Slicer");
            const int n = DumpSlices(c);
            if (!n) fail("the Slicer has no loop");
            return "{\"ok\":true,\"notes\":" + std::to_string(n) + ",\"pattern\":" + std::to_string(st.currentPattern) + "}";
        }
        if (cmd == "drums") { // drums <ch> [reset]: a Drum Synth channel (the default kit); reset: the default kit again
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsDrumSynth(c)) ReplaceInstrument(c, Instrument::Drums);
            for (size_t w = 2; w < t.size(); ++w)
                if (lower(t[w]) == "reset") eng.drum[c].Reset();
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "drum_pad") { // drum_pad <ch> <pad 1-48> [model=kick] [key=36|none|closed hi hat] [level=dB] [pan=] [tune=st] [decay=ms] [tone=%] [snap=%] [drive=%] [velocity=%] [choke=0-4]
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsDrumSynth(c)) fail("channel " + std::to_string(c + 1) + " is not a Drum Synth (drums <ch> makes one)");
            const int pad = toInt(arg(t, 2, "pad number"), "pad") - 1;
            if (pad < 0 || pad >= DrumKit::kPads) fail("pad must be 1.." + std::to_string(DrumKit::kPads));
            DrumKit& kit = eng.drum[c];
            const auto& ps = DrumPadParams::Params();
            const auto opts = options(t, 3);
            bool decaySet = opts.count("decay") > 0;
            for (const auto& [key, val] : opts) {
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("a pad has no setting '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v = -1;
                if (idx == DrumPadParams::kKey) { // a GM key number, "none", or (part of) its GM name
                    const std::string w = squash(val);
                    if (w == "none" || w == "0") v = 0;
                    else if (std::isdigit(static_cast<unsigned char>(val[0]))) {
                        const int k = toInt(val, "key");
                        v = DrumPadParams::KeyParam(k);
                        if (v == 0) fail("key must be a General MIDI drum key, 35..81 (or none)");
                    } else
                        for (int k = 35; k <= 81; ++k)
                            if (squash(DrumPadParams::GmName(k)).find(w) != std::string::npos) { v = DrumPadParams::KeyParam(k); break; }
                    if (v < 0) fail("no General MIDI drum named '" + val + "'");
                } else if (p.kind == ParamInfo::Kind::Choice) {
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0)
                        for (size_t k = 0; k < p.choices.size(); ++k)
                            if (squash(p.choices[k]).rfind(squash(val), 0) == 0) { v = float(k); break; }
                    if (v < 0) v = float(toInt(val, p.name));
                } else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                if (idx == DrumPadParams::kModel && !decaySet) kit.Set(pad, DrumPadParams::kDecay, DrumPadParams::DefaultDecay(int(v)));
                kit.Set(pad, idx, v);
            }
            kit.selected = pad;
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "string") { // string <ch> [param=value ...]: the String (plucked-string) synth
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsString(c)) ReplaceInstrument(c, Instrument::String);
            const auto& ps = StringParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("String has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.strings[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "guitar") { // guitar <ch> [preset=name] [param=value ...]: the Guitar (Revitar 2)
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsGuitar(c)) ReplaceInstrument(c, Instrument::Guitar);
            const auto& ps = GuitarParams::Params();
            const auto opts = options(t, 2);
            if (auto pr = opts.find("preset"); pr != opts.end()) { // a preset first, the other settings on top
                std::string err, path, names;
                std::error_code ec;
                for (const auto& f : std::filesystem::directory_iterator(InstrumentPresetDir("guitar"), ec)) {
                    if (f.path().extension() != ".preset") continue;
                    if (squash(f.path().stem().string()) == squash(pr->second)) path = f.path().string();
                    names += (names.empty() ? "" : ", ") + f.path().stem().string();
                }
                if (path.empty()) fail("no Guitar preset '" + pr->second + "' (has: " + names + ")");
                if (!LoadInstrumentPreset(c, path, err)) fail(err);
            }
            for (const auto& [key, val] : opts) {
                if (key == "preset") continue;
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("Guitar has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.guitar[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "pad") { // pad <ch> [shape=choir] [shape_b=glass] [preset=name] [param=value ...]: the Pad synth
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsPad(c)) ReplaceInstrument(c, Instrument::Pad);
            const auto& ps = PadParams::Params();
            const auto opts = options(t, 2);
            if (auto pr = opts.find("preset"); pr != opts.end()) { // a preset first, the other settings on top
                std::string err, path, names;
                std::error_code ec;
                for (const auto& f : std::filesystem::directory_iterator(InstrumentPresetDir("pad"), ec)) {
                    if (f.path().extension() != ".preset") continue;
                    if (squash(f.path().stem().string()) == squash(pr->second)) path = f.path().string();
                    names += (names.empty() ? "" : ", ") + f.path().stem().string();
                }
                if (path.empty()) fail("no Pad preset '" + pr->second + "' (has: " + names + ")");
                if (!LoadInstrumentPreset(c, path, err)) fail(err);
            }
            for (const char* sk : {"shape", "shapeb"}) // set A, set B
                if (auto sh = opts.find(sk); sh != opts.end()) {
                    static const char* known[] = {"sine", "saw", "square", "organ", "choir", "glass", "clear"};
                    const std::string v = squash(sh->second);
                    if (std::find_if(std::begin(known), std::end(known), [&](const char* k) { return v == k; }) == std::end(known))
                        fail(std::string(sk[5] ? "shape_b" : "shape") + " is sine, saw, square, organ, choir, glass or clear");
                    eng.pad[c].SetShape(v.c_str(), sk[5] != 0);
                }
            for (const auto& [key, val] : opts) {
                if (key == "preset" || key == "shape" || key == "shapeb") continue;
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("Pad has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.pad[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "sy1_banks") { // sy1_banks [bank]: the banks with their sizes, or a bank's patch names
            const auto banks = FindSy1Banks({st.root + "/resources/sy1", UserFilesDir() + "/sy1"});
            std::string o = "{\"ok\":true,";
            if (t.size() > 1) {
                const std::string want = squash(t[1]);
                for (const auto& b : banks) {
                    if (squash(b.name) != want) continue;
                    o += "\"bank\":" + q(b.name) + ",\"patches\":[";
                    for (size_t k = 0; k < b.files.size(); ++k) o += std::string(k ? "," : "") + q(Sy1PatchName(b.files[k]));
                    return o + "]}";
                }
                fail("no .sy1 bank '" + t[1] + "'");
            }
            o += "\"banks\":[";
            for (size_t k = 0; k < banks.size(); ++k) o += std::string(k ? "," : "") + "{\"name\":" + q(banks[k].name) + ",\"patches\":" + std::to_string(banks[k].files.size()) + "}";
            return o + "]}";
        }
        if (cmd == "one") { // one <ch> [sy1=path] [preset=name] [param=value ...]: the One synth (plays .sy1 patches)
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsOne(c)) ReplaceInstrument(c, Instrument::One);
            OneParams& op = eng.one[c];
            const auto& ps = OneParams::Params();
            const auto opts = options(t, 2);
            std::string err;
            if (auto sy = opts.find("sy1"); sy != opts.end() && !op.LoadSy1(sy->second, err)) fail(err); // a patch file first, then a preset, then the settings on top
            if (auto bk = opts.find("bank"); bk != opts.end()) { // a bank's patch: by its name or number (1 = the first)
                const auto banks = FindSy1Banks({st.root + "/resources/sy1", UserFilesDir() + "/sy1"});
                const Sy1Bank* bank = nullptr;
                std::string names;
                for (const auto& b : banks) {
                    if (squash(b.name) == squash(bk->second)) bank = &b;
                    names += (names.empty() ? "" : ", ") + b.name;
                }
                if (!bank) fail("no .sy1 bank '" + bk->second + "' (has: " + names + ")");
                const auto pt = opts.find("patch");
                std::string file;
                if (pt == opts.end()) file = bank->files.front();
                else {
                    for (const auto& f : bank->files)
                        if (squash(Sy1PatchName(f)) == squash(pt->second)) { file = f; break; }
                    if (file.empty()) {
                        const std::string& v = pt->second;
                        const bool num = !v.empty() && v.find_first_not_of("0123456789") == std::string::npos;
                        const int k = num && v.size() < 6 ? std::stoi(v) : 0;
                        if (k < 1 || k > int(bank->files.size()))
                            fail("no patch '" + v + "' in " + bank->name + " (a name or 1.." + std::to_string(bank->files.size()) + "; sy1_banks " + bank->name + " lists them)");
                        file = bank->files[size_t(k - 1)];
                    }
                }
                if (!op.LoadSy1(file, err)) fail(err);
            }
            if (auto pr = opts.find("preset"); pr != opts.end()) {
                std::string path, names;
                std::error_code ec;
                for (const auto& f : std::filesystem::directory_iterator(InstrumentPresetDir("one"), ec)) {
                    if (f.path().extension() != ".preset") continue;
                    if (squash(f.path().stem().string()) == squash(pr->second)) path = f.path().string();
                    names += (names.empty() ? "" : ", ") + f.path().stem().string();
                }
                if (path.empty()) fail("no One preset '" + pr->second + "' (has: " + names + ")");
                if (!LoadInstrumentPreset(c, path, err)) fail(err);
            }
            if (auto nm = opts.find("name"); nm != opts.end()) op.patchName = nm->second; // the patch's name (shown, saved)
            for (const auto& [key, val] : opts) {
                if (key == "sy1" || key == "preset" || key == "name" || key == "bank" || key == "patch") continue;
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (ps[k].kind != ParamInfo::Kind::Hidden && squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names = "sy1, bank, patch, preset, name";
                    for (const auto& p : ps)
                        if (p.kind != ParamInfo::Kind::Hidden) names += ", " + squash(p.name);
                    fail("One has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max) + (p.kind == ParamInfo::Kind::Choice ? " or a name" : ""));
                op.Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "squee_bank") { // squee_bank <path.syx>: its programs' names
            std::vector<SqueeProgram> progs;
            std::string err;
            if (!ReadSqueeBank(arg(t, 1, "a .syx path"), progs, err)) fail(err);
            std::string o = "{\"ok\":true,\"programs\":[";
            for (size_t k = 0; k < progs.size(); ++k) o += std::string(k ? "," : "") + q(progs[k].name);
            return o + "]}";
        }
        if (cmd == "squee") { // squee <ch> [syx=path] [patch=N|name] [preset=name] [name=] [param=value ...]
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsSquee(c)) ReplaceInstrument(c, Instrument::Squee);
            SqueeParams& sp = eng.squee[c];
            const auto& ps = SqueeParams::Params();
            const auto opts = options(t, 2);
            std::string err;
            if (auto sx = opts.find("syx"); sx != opts.end()) { // a program dump first, then a preset, then the settings on top
                std::vector<SqueeProgram> progs;
                if (!ReadSqueeBank(sx->second, progs, err)) fail(err);
                int k = 0;
                if (auto pt = opts.find("patch"); pt != opts.end()) {
                    k = -1;
                    for (size_t i = 0; i < progs.size() && k < 0; ++i)
                        if (squash(progs[i].name) == squash(pt->second)) k = int(i);
                    if (k < 0) {
                        const std::string& v = pt->second;
                        const bool isNum = !v.empty() && v.find_first_not_of("0123456789") == std::string::npos && v.size() < 6;
                        k = isNum ? std::stoi(v) - 1 : -1;
                        if (k < 0 || k >= int(progs.size())) fail("no program '" + v + "' in " + sx->second + " (a name or 1.." + std::to_string(progs.size()) + ")");
                    }
                }
                sp.ApplyProgram(progs[size_t(k)].data.data());
                sp.bankFile = sx->second;
                sp.program = k;
            } else if (opts.count("patch")) {
                if (sp.bankFile.empty()) fail("patch= needs a bank: give syx=/path.syx");
                const std::string& v = opts.at("patch");
                std::vector<SqueeProgram> progs;
                if (!ReadSqueeBank(sp.bankFile, progs, err)) fail(err);
                int k = -1;
                for (size_t i = 0; i < progs.size() && k < 0; ++i)
                    if (squash(progs[i].name) == squash(v)) k = int(i);
                if (k < 0) {
                    const bool isNum = !v.empty() && v.find_first_not_of("0123456789") == std::string::npos && v.size() < 6;
                    k = isNum ? std::stoi(v) - 1 : -1;
                }
                if (k < 0 || k >= int(progs.size())) fail("no program '" + v + "' in " + sp.bankFile + " (a name or 1.." + std::to_string(progs.size()) + ")");
                sp.ApplyProgram(progs[size_t(k)].data.data());
                sp.program = k;
            }
            if (auto pr = opts.find("preset"); pr != opts.end()) {
                std::string path, names;
                std::error_code ec;
                for (const auto& f : std::filesystem::directory_iterator(InstrumentPresetDir("squee"), ec)) {
                    if (f.path().extension() != ".preset") continue;
                    if (squash(f.path().stem().string()) == squash(pr->second)) path = f.path().string();
                    names += (names.empty() ? "" : ", ") + f.path().stem().string();
                }
                if (path.empty()) fail("no Squee preset '" + pr->second + "' (has: " + names + ")");
                if (!LoadInstrumentPreset(c, path, err)) fail(err);
            }
            if (auto nm = opts.find("name"); nm != opts.end()) sp.patchName = nm->second;
            for (const auto& [key, val] : opts) {
                if (key == "syx" || key == "preset" || key == "name" || key == "patch") continue;
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names = "syx, patch, preset, name";
                    for (const auto& p : ps) names += ", " + squash(p.name);
                    fail("Squee has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max) + (p.kind == ParamInfo::Kind::Choice ? " or a name" : ""));
                sp.Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "acid") { // acid <ch> [param=value ...]: the Acid (bass line) synth
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsAcid(c)) ReplaceInstrument(c, Instrument::Acid);
            const auto& ps = AcidParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("Acid has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.acid[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "live_note") { // live_note <ch> <key> <velocity>: as played on the keys (the recorder hears it)
            const int c = channelArg(arg(t, 1, "channel"), false);
            const int key = std::clamp(toInt(arg(t, 2, "key"), "key"), 0, 127), vel = std::clamp(toInt(arg(t, 3, "velocity"), "velocity"), 0, 127);
            if (vel > 0) eng.NoteOn(c, key, vel); else eng.NoteOff(c, key);
            return "{\"ok\":true}";
        }
        if (cmd == "history_dump") { // history_dump <minutes>: the play history into the current pattern
            std::string msg;
            const int n = DumpPlayHistory(std::max(0.01, std::atof(arg(t, 1, "minutes").c_str())), msg);
            return "{\"ok\":true,\"notes\":" + std::to_string(n) + ",\"message\":\"" + msg + "\"}";
        }
        if (cmd == "looper") { // the Keyboard window's MIDI recorder
            size_t first = 1;
            if (t.size() > 1 && t[1].find('=') == std::string::npos) {
                const std::string a1 = lower(t[1]);
                if (a1 == "rec") eng.LooperCommand(Engine::kLoopRec);
                else if (a1 == "play" || a1 == "stop") eng.LooperCommand(Engine::kLoopPlayStop);
                else if (a1 == "clear") eng.LooperCommand(Engine::kLoopClear);
                else fail("looper takes rec, play (stop) or clear");
                first = 2;
            }
            for (const auto& [k, v] : options(t, first)) {
                if (k == "len") st.recLen = std::clamp(toInt(v, "len"), 1, 256);
                else if (k == "first") st.recFirst = toBool(v);
                else if (k == "auto") st.recAuto = toBool(v);
                else if (k == "loop") st.recLoop = toBool(v);
                else if (k == "overdub") st.recOverdub = toBool(v);
                else fail("looper options: len, first, auto, loop, overdub");
            }
            eng.SetLooper(KeyboardChannel(), double(st.recLen), st.recFirst, st.recAuto, st.recLoop, st.recOverdub);
            static const char* const names[5] = {"idle", "armed", "recording", "playing", "overdub"};
            return "{\"ok\":true,\"state\":" + q(names[std::clamp(eng.LooperState(), 0, 4)]) + ",\"events\":" + std::to_string(eng.LooperCount()) +
                   ",\"pos\":" + num(eng.LooperPos()) + ",\"len\":" + std::to_string(st.recLen) +
                   ",\"voices\":" + std::to_string(eng.ActiveVoices()) + "}";
        }
        if (cmd == "export_wav") { // export_wav [path]: the playlist into a 24-bit WAV
            std::string path = t.size() > 1 ? t[1] : "";
            for (size_t i = 2; i < t.size(); ++i) path += " " + t[i]; // a path with spaces
            if (path.empty()) {
                std::error_code ec;
                std::filesystem::create_directories(ExportsDir(), ec);
                path = ExportsDir() + "/" + (st.songFile.empty() ? std::string("untitled") : std::filesystem::path(st.songFile).stem().string()) + ".wav";
            }
            if (std::filesystem::path(path).extension() != ".wav") path += ".wav";
            std::string err;
            double sec = 0;
            if (!ExportWav(path, err, &sec)) fail(err);
            return "{\"ok\":true,\"path\":" + q(path) + ",\"seconds\":" + num(sec) + "}";
        }
        if (cmd == "oldtimer") { // oldtimer <ch> [param=value ...]: the Oldtimer synth
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsOldtimer(c)) ReplaceInstrument(c, Instrument::Oldtimer);
            const auto& ps = OldParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("Oldtimer has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.old[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "noise") { // noise <ch> [param=value ...]: the Noise Generator
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsNoiseGen(c)) ReplaceInstrument(c, Instrument::NoiseGen);
            const auto& ps = NoiseGenParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("Noise Generator has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.ngen[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "clip_fade") { // clip_fade in|out|delete <from 0..1> <to 0..1>: the Audio Clips window's selected clip
            const std::string dir = lower(arg(t, 1, "in, out or delete"));
            if (dir != "in" && dir != "out" && dir != "delete" && dir != "normalize") fail("clip_fade in|out|delete|normalize <from> <to>");
            const float a = float(toNum(arg(t, 2, "from"), "from")), b = float(toNum(arg(t, 3, "to"), "to"));
            std::string err;
            if (dir == "delete" ? !DeleteClipRange(st.clipSel, a, b, err)
                : dir == "normalize" ? !NormalizeClipRange(st.clipSel, a, b, err) : !FadeClipRange(st.clipSel, a, b, dir == "in", err)) fail(err);
            auto smp = Audio().ChannelSample(st.clipSel);
            return "{\"ok\":true,\"file\":" + q(smp ? smp->path : std::string()) + "}";
        }
        if (cmd == "clip_record") { // clip_record start|stop: record what plays into a new Audio Clip (clip_N)
            const std::string a = lower(arg(t, 1, "start or stop"));
            if (a == "start") { ClipRecStart(); return OK; }
            if (a != "stop") fail("clip_record start|stop");
            ClipRecPoll();
            std::string err;
            const std::string name = ClipRecStop(err);
            if (name.empty()) fail(err);
            return "{\"ok\":true,\"clip\":" + q(name) + "}";
        }
        if (cmd == "granular") { // granular <ch> [sample=path] [position= scan= spray= grainsize= density= ... root=C4]
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsGranular(c)) ReplaceInstrument(c, Instrument::Granular);
            const auto& ps = GranularParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                if (key == "sample") {
                    std::string path = val;
                    if (!std::filesystem::path(path).is_absolute()) {
                        const std::string inSamples = st.root + "/resources/samples/" + path;
                        path = std::filesystem::exists(inSamples) ? inSamples : st.root + "/" + path;
                    }
                    st.noticeTime = 0;
                    if (!LoadGranularSample(c, path)) fail(st.notice.empty() ? "cannot load " + path : st.notice);
                    continue;
                }
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names = "sample";
                    for (const auto& p : ps) names += ", " + squash(p.name);
                    fail("Granular has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) fail(std::string(p.name) + " must be a note C1..C7 (e.g. C4)");
                } else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.gran[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "vocal") { // vocal <ch> [voice=us1|path|none] [sound=aah] [formant= vibrato= ...]: the Vocal instrument
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsVocal(c)) ReplaceInstrument(c, Instrument::Vocal);
            const auto& ps = VocalParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                if (key == "voice") {
                    st.noticeTime = 0;
                    if (!SetVocalVoiceFile(c, val == "none" ? std::string() : val)) fail(st.notice.empty() ? "cannot load voice " + val : st.notice);
                    continue;
                }
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names = "voice";
                    for (const auto& p : ps) names += ", " + squash(p.name);
                    fail("Vocal has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]).rfind(squash(val), 0) == 0) { v = float(k); break; } // "aah", "mmm", "random"
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.vocal[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "drumsampler") { // drumsampler <ch> [pad=1..16] [sample=path|none] [startingnote=C3] [volume= pitch= pan= highpass= lowpass=]
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsDrumSampler(c)) ReplaceInstrument(c, Instrument::DrumSampler);
            const auto opts = options(t, 2);
            int pad = std::clamp(st.drumPad, 0, DrumSamplerParams::kPads - 1);
            if (auto it = opts.find("pad"); it != opts.end()) {
                pad = toInt(it->second, "pad") - 1;
                if (pad < 0 || pad >= DrumSamplerParams::kPads) fail("pad must be 1-16");
            }
            const auto& ps = DrumSamplerParams::PadParams();
            for (const auto& [key, val] : opts) {
                if (key == "pad") continue;
                if (key == "sample") {
                    std::string path = lower(val) == "none" ? std::string() : val;
                    if (!path.empty() && !std::filesystem::path(path).is_absolute()) {
                        const std::string inSamples = st.root + "/resources/samples/" + path;
                        path = std::filesystem::exists(inSamples) ? inSamples : st.root + "/" + path;
                    }
                    st.noticeTime = 0;
                    if (!LoadDrumPad(c, pad, path)) fail(st.notice.empty() ? "cannot load " + path : st.notice);
                    continue;
                }
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names = "pad, sample";
                    for (const auto& p : ps) names += ", " + squash(p.name);
                    fail("Drum Sampler has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) fail(std::string(p.name) + " must be a note C1..C7 (e.g. C3)");
                } else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.dsamp[c].Set(idx == 0 ? DrumSamplerParams::kStart : DrumSamplerParams::Index(pad, idx - 1), v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "additive") { // additive <ch> [shape=sine|saw|square|triangle|organ|bell] [partials=100,50,...] [shape_b= partials_b= (set B)] [param=value ...]
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsAdditive(c)) ReplaceInstrument(c, Instrument::Additive);
            AdditiveParams& ap = eng.additive[c];
            const auto& ps = AdditiveParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                if (key == "shape" || key == "shapeb" || key == "shape_b") { // set A, or B
                    const std::string sh = lower(val);
                    if (sh != "sine" && sh != "saw" && sh != "square" && sh != "triangle" && sh != "organ" && sh != "bell") fail(std::string(key == "shape" ? "shape" : "shape_b") + " is sine, saw, square, triangle, organ or bell");
                    ap.SetShape(sh.c_str(), key != "shape");
                    continue;
                }
                if (key == "partials" || key == "partialsb" || key == "partials_b") { // the levels, 1st partial first (percent); the rest 0
                    const int first = key == "partials" ? AdditiveParams::kH1 : AdditiveParams::kB1;
                    std::stringstream ss(val);
                    int k = 0;
                    for (int i = 0; i < AdditiveParams::kPartials; ++i) ap.Set(first + i, 0);
                    for (std::string pv; std::getline(ss, pv, ',') && k < AdditiveParams::kPartials; ++k) ap.Set(first + k, float(toNum(pv, key.c_str())));
                    continue;
                }
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names = "shape, partials, shape_b, partials_b";
                    for (const auto& p : ps) names += ", " + squash(p.name);
                    fail("Additive has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                const float v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                ap.Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "spectral") { // spectral <ch> [shape=organ|bell|sweep|pad|riser|clear] [param=value ...]
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsSpectral(c)) ReplaceInstrument(c, Instrument::Spectral);
            SpectralParams& sp = eng.spectral[c];
            const auto& ps = SpectralParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                if (key == "shape") {
                    if (!sp.SetShape(lower(val))) fail("shape is organ, bell, sweep, pad, riser or clear");
                    continue;
                }
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names = "shape";
                    for (const auto& p : ps) names += ", " + squash(p.name);
                    fail("Spectral has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                const float v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                sp.Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "chip") { // chip <ch> [param=value ...]: the Chip instrument
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsChip(c)) ReplaceInstrument(c, Instrument::Chip);
            const auto& ps = ChipParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("Chip has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.chip[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "mono") { // mono <ch> [param=value ...]: the Mono bass synth
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (!eng.IsMono(c)) { eng.mono[c].Reset(); eng.SetMonoSynth(c); }
            const auto& ps = MonoParams::Params();
            for (const auto& [key, val] : options(t, 2)) {
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("Mono has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.mono[c].Set(idx, v);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "hexwave") {
            const int c = channelArg(arg(t, 1, "channel"), false);
            const auto opts = options(t, 2);
            if (!eng.IsHexSynth(c)) { eng.hex[c].Reset(); eng.SetHexSynth(c); }
            const auto& ps = HexParams::Params();
            auto apply = [&](const std::string& key, const std::string& val) {
                int idx = -1;
                for (size_t k = 0; k < ps.size(); ++k)
                    if (squash(ps[k].name) == key) idx = int(k);
                if (idx < 0) {
                    std::string names;
                    for (const auto& p : ps) names += std::string(names.empty() ? "" : ", ") + squash(p.name);
                    fail("HexWave has no parameter '" + key + "' (has: " + names + ")");
                }
                const ParamInfo& p = ps[size_t(idx)];
                float v;
                if (p.kind == ParamInfo::Kind::Choice) {
                    v = -1;
                    for (size_t k = 0; k < p.choices.size(); ++k)
                        if (squash(p.choices[k]) == squash(val)) v = float(k);
                    if (v < 0) v = float(toInt(val, p.name));
                } else if (p.kind == ParamInfo::Kind::Toggle) v = toBool(val) ? 1.f : 0.f;
                else v = float(toNum(val, p.name));
                if (v < p.min || v > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.hex[c].Set(idx, v);
            };
            if (auto w = opts.find("wave"); w != opts.end()) apply("wave", w->second); // the preset first, then shape edits
            for (const auto& [k, v] : opts)
                if (k != "wave") apply(k, v);
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "quantize") { // quantize <pattern> [grid=1/16|1/12|1/8d] [start=on] [strength=%] [sensitivity=%] [end=keep|snap|grid] [endstrength=%] [swing=%] [scale=name] [root=C] [dir=nearest|up|down]
            Pattern& p = patternArg(arg(t, 1, "pattern id"));
            QuantizeSettings q;
            for (const auto& [k, v] : options(t, 2)) {
                if (k == "grid") {
                    std::string g = lower(v);
                    const bool dotted = !g.empty() && g.back() == 'd';
                    if (dotted) g.pop_back();
                    const size_t sl = g.find('/');
                    const double den = sl == std::string::npos ? 0 : std::atof(g.c_str() + sl + 1), num = sl == std::string::npos ? 0 : std::atof(g.substr(0, sl).c_str());
                    if (den <= 0 || num <= 0) fail("grid must be like 1/16, 1/12 (triplet) or 1/8d (dotted)");
                    q.grid = 4.0 * num / den * (dotted ? 1.5 : 1.0);
                } else if (k == "start") q.start = toBool(v);
                else if (k == "strength") q.startStrength = float(std::clamp(toNum(v, "strength"), 0.0, 100.0) / 100);
                else if (k == "sensitivity") q.sensitivity = float(std::clamp(toNum(v, "sensitivity"), 0.0, 100.0) / 100);
                else if (k == "end") {
                    const std::string e = lower(v);
                    if (e == "keep") q.end = QuantizeSettings::KeepLength;
                    else if (e == "snap") q.end = QuantizeSettings::SnapEnd;
                    else if (e == "grid") q.end = QuantizeSettings::GridLength;
                    else fail("end must be keep, snap or grid");
                } else if (k == "endstrength") q.endStrength = float(std::clamp(toNum(v, "endstrength"), 0.0, 100.0) / 100);
                else if (k == "swing") q.swing = float(std::clamp(toNum(v, "swing"), 0.0, 100.0) / 100);
                else if (k == "scale") {
                    q.scale = -1;
                    for (size_t i = 0; i < QuantizeScales().size(); ++i)
                        if (squash(QuantizeScales()[i].first) == squash(v)) q.scale = int(i);
                    if (q.scale < 0) {
                        std::string names;
                        for (const auto& sc : QuantizeScales()) names += std::string(names.empty() ? "" : ", ") + squash(sc.first);
                        fail("unknown scale '" + v + "' (" + names + ")");
                    }
                } else if (k == "root") {
                    static const char* kRoots[] = {"c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "b"};
                    q.root = -1;
                    for (int i = 0; i < 12; ++i) if (lower(v) == kRoots[i]) q.root = i;
                    if (q.root < 0) fail("root must be C, C#, D ... B");
                } else if (k == "dir") {
                    const std::string d = lower(v);
                    q.dir = d == "up" ? QuantizeSettings::Up : d == "down" ? QuantizeSettings::Down : QuantizeSettings::Nearest;
                } else fail("unknown quantize option '" + k + "' (grid, start, strength, sensitivity, end, endstrength, swing, scale, root, dir)");
            }
            int changed = 0;
            for (Note& n : p.notes) {
                const Note b = n;
                QuantizeNote(n, q);
                changed += std::fabs(b.start - n.start) > 1e-9 || std::fabs(b.length - n.length) > 1e-9 || b.key != n.key;
            }
            st.touch();
            return "{\"ok\":true,\"changed\":" + std::to_string(changed) + "}";
        }
        if (cmd == "grooves") { // the groove files (resources/presets/groove, then the user's)
            std::string o = "{\"ok\":true,\"grooves\":[";
            const auto files = GrooveFiles();
            for (size_t i = 0; i < files.size(); ++i) o += std::string(i ? "," : "") + q(files[i].name);
            return o + "]}";
        }
        if (cmd == "grooveamount") { // grooveamount <0..130 %>: every pattern's groove
            if (t.size() > 1) { st.song.grooveAmount = std::clamp(toNum(t[1], "amount"), 0.0, 130.0) / 100; st.touch(); }
            return "{\"ok\":true,\"groove_amount\":" + num(st.song.grooveAmount * 100) + "}";
        }
        // groove <pattern> [name|none|extract|commit] [midi=/path.mid] [base=1/16|1/8|1/8t|1/16t|1/32|1/4] [quantize=%] [timing=%] [random=%] [velocity=%]
        if (cmd == "groove") {
            Pattern& p = patternArg(arg(t, 1, "pattern id"));
            std::string err, saved;
            for (size_t i = 2; i < t.size(); ++i) {
                const std::string w = t[i];
                const size_t eq = w.find('=');
                if (eq == std::string::npos) {
                    const std::string lw = lower(w);
                    if (lw == "none" || lw == "off") p.groove = Groove{};
                    else if (lw == "extract") {
                        Groove g;
                        if (p.notes.empty()) fail("the pattern has no notes");
                        ExtractGroove(p.notes, p.length, p.groove.on() ? p.groove.base : .25, p.name, g);
                        if (!SaveNewGroove(g, saved, err)) fail(err);
                        ++st.presetRevision;
                    } else if (lw == "commit") {
                        if (!CommitGroove(p, st.song.grooveAmount)) fail("the pattern has no groove");
                    } else {
                        std::string path;
                        for (const GrooveFile& f : GrooveFiles())
                            if (squash(f.name) == squash(w)) path = f.path;
                        if (path.empty()) fail("unknown groove '" + w + "' (see: grooves)");
                        if (!AssignGroove(p, path, err)) fail(err);
                    }
                    continue;
                }
                const std::string k = lower(w.substr(0, eq)), v = w.substr(eq + 1);
                if (k == "midi") {
                    Groove g;
                    if (!GrooveFromMidi(v, p.groove.on() ? p.groove.base : .25, g, err) || !SaveNewGroove(g, saved, err) || !AssignGroove(p, saved, err)) fail(err);
                    ++st.presetRevision;
                    continue;
                }
                if (!p.groove.on()) fail("pick a groove first (groove <pattern> <name>)");
                Groove& g = p.groove;
                if (k == "base") {
                    std::string b = lower(v);
                    const bool trip = !b.empty() && b.back() == 't';
                    if (trip) b.pop_back();
                    const size_t sl = b.find('/');
                    const double den = sl == std::string::npos ? 0 : std::atof(b.c_str() + sl + 1);
                    if (den <= 0) fail("base must be like 1/16, 1/8 or 1/16t");
                    g.base = 4.0 / den * (trip ? 2.0 / 3 : 1.0);
                } else if (k == "quantize") g.quantize = float(std::clamp(toNum(v, k.c_str()), 0.0, 100.0) / 100);
                else if (k == "timing") g.amountTiming = float(std::clamp(toNum(v, k.c_str()), 0.0, 100.0) / 100);
                else if (k == "random") g.random = float(std::clamp(toNum(v, k.c_str()), 0.0, 100.0) / 100);
                else if (k == "velocity") g.amountVelocity = float(std::clamp(toNum(v, k.c_str()), 0.0, 100.0) / 100);
                else fail("unknown groove option '" + k + "' (base, quantize, timing, random, velocity, midi)");
            }
            st.touch();
            std::string o = "{\"ok\":true,\"pattern\":" + std::to_string(p.id) + ",\"groove\":" + (p.groove.on() ? q(p.groove.name) : "null");
            if (p.groove.on())
                o += ",\"base\":" + num(p.groove.base) + ",\"steps\":" + std::to_string(p.groove.timing.size()) + ",\"quantize\":" + num(p.groove.quantize * 100) +
                     ",\"timing\":" + num(p.groove.amountTiming * 100) + ",\"random\":" + num(p.groove.random * 100) + ",\"velocity\":" + num(p.groove.amountVelocity * 100);
            if (!saved.empty()) o += ",\"saved\":" + q(saved);
            return o + "}";
        }
        if (cmd == "metronome") { // metronome [on|off]
            if (t.size() > 1) eng.SetMetronome(toBool(t[1]));
            return std::string("{\"ok\":true,\"metronome\":") + (eng.Metronome() ? "true" : "false") + "}";
        }
        if (cmd == "bus_add") {
            if (!AddSendBus()) fail("all " + std::to_string(kMaxBuses) + " send buses exist");
            return "{\"ok\":true,\"bus\":" + std::to_string(eng.Buses()) + "}";
        }
        if (cmd == "bus_remove") { // the last send bus
            if (eng.Buses() == 0) fail("there is no send bus");
            RemoveSendBus();
            return OK;
        }
        if (cmd == "preset_file") { // preset_file instload|instsave|fxload|fxsave|midi <path>: as a browser drop / file dialog
            const std::string kind = lower(arg(t, 1, "kind"));
            if (kind != "instload" && kind != "instsave" && kind != "fxload" && kind != "fxsave" && kind != "midi")
                fail("kind must be instload, instsave, fxload, fxsave or midi");
            std::string path = arg(t, 2, "path");
            if (!std::filesystem::path(path).is_absolute()) path = PresetRoot() + "/" + path;
            st.fileKind = kind;
            st.filePath = path;
            return OK; // the panel takes it on the next frame
        }
        if (cmd == "instrument_random" || cmd == "instrument_reset") { // HexWave, FM, wavetable
            const int c = channelArg(arg(t, 1, "channel"), false);
            if (InstrumentKind(c).empty()) fail("channel " + std::to_string(c + 1) + " is not a HexWave, FM or wavetable channel");
            if (cmd == "instrument_random") RandomizeInstrument(c); else ResetInstrument(c);
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "channel_remove") {
            const int c = toInt(arg(t, 1, "channel"), "channel") - 1;
            if (!ChannelUsed(c)) fail("channel " + std::to_string(c + 1) + " is not in the rack");
            if (!RemoveChannel(c)) fail("channel " + std::to_string(c + 1) + " can not be removed");
            return OK;
        }
        if (cmd == "bpm") {
            song.bpm = std::clamp(toNum(arg(t, 1, "bpm"), "bpm"), 20.0, 400.0);
            st.touch();
            return OK;
        }
        if (cmd == "instrument") {
            const int c = channelArg(arg(t, 1, "channel"), false);
            const int bank = toInt(arg(t, 2, "bank"), "bank"), prog = toInt(arg(t, 3, "program"), "program");
            const auto opts = options(t, 4);
            // the SoundFont: soundfont=file, else the channel's own, else the default
            std::string path = eng.HasSoundFont(c) ? eng.ChannelSoundFont(c) : eng.DefaultSoundFont();
            if (auto f = opts.find("soundfont"); f != opts.end()) path = soundFontPath(f->second);
            std::string err;
            auto sf = eng.OpenSoundFont(path, err);
            if (!sf) fail(err);
            const bool has = std::any_of(sf->presets.begin(), sf->presets.end(), [&](const Preset& p) { return p.bank == bank && p.program == prog; });
            if (!has) fail(std::filesystem::path(path).filename().string() + " has no preset " + std::to_string(bank) + ":" + std::to_string(prog) + " (see presets)");
            if (path != eng.ChannelSoundFont(c) && !eng.SetChannelSoundFont(c, path, err)) fail(err);
            AssignPreset(c, bank, prog);
            ++st.sfRevision;
            const auto& ps = SfParams::Params();
            for (const auto& [k, v] : opts) { // envelope=on attack= decay= sustain= release= (ms, %)
                if (k == "soundfont") continue;
                int idx = -1;
                for (size_t i = 0; i < ps.size(); ++i)
                    if (squash(ps[i].name) == k || (k == "envelope" && i == SfParams::kEnvelope)) idx = int(i);
                if (idx < 0) fail("unknown SoundFont option '" + k + "' (soundfont, envelope, attack, decay, sustain, release)");
                const ParamInfo& p = ps[size_t(idx)];
                const float val = p.kind == ParamInfo::Kind::Toggle ? (toBool(v) ? 1.f : 0.f) : float(toNum(v, p.name));
                if (val < p.min || val > p.max) fail(std::string(p.name) + " must be " + num(p.min) + ".." + num(p.max));
                eng.sf[c].Set(idx, val);
                if (idx != SfParams::kEnvelope) eng.sf[c].Set(SfParams::kEnvelope, 1);
            }
            st.touch();
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "sample") {
            const int c = channelArg(arg(t, 1, "channel"), false);
            std::string path = arg(t, 2, "path");
            if (!std::filesystem::path(path).is_absolute()) {
                const std::string inSamples = st.root + "/resources/samples/" + path;
                path = std::filesystem::exists(inSamples) ? inSamples : st.root + "/" + path;
            }
            const auto opts = options(t, 3);
            st.noticeTime = 0;
            if (!AssignSample(c, path)) fail(st.notice.empty() ? "cannot load " + path : st.notice);
            SamplerParams& p = eng.sampler[c];
            for (const auto& [k, v] : opts) {
                if (k == "root") p.root = std::clamp(toInt(v, "root"), 0, 127);
                else if (k == "oneshot") p.oneShot = toBool(v);
                else if (k == "reverse") p.reverse = toBool(v);
                else if (k == "loop") p.loop = toBool(v);
                else if (k == "cut") p.cut = toBool(v);
                else if (k == "attack") p.attack = float(std::clamp(toNum(v, "attack"), 0.0, 10000.0) / 1000);
                else if (k == "release") p.release = float(std::clamp(toNum(v, "release"), 0.0, 10000.0) / 1000);
                else if (k == "start") p.start = float(std::clamp(toNum(v, "start"), 0.0, 100.0) / 100);
                else if (k == "end") p.end = float(std::clamp(toNum(v, "end"), 0.0, 100.0) / 100);
                else fail("unknown sampler option '" + k + "' (root, oneshot, reverse, loop, cut, attack, release, start, end)");
            }
            return "{\"ok\":true," + channelJson(c).substr(1) + "}";
        }
        if (cmd == "pattern_new") {
            const int c = channelArg(arg(t, 1, "channel"), false);
            const double len = toNum(arg(t, 2, "length in beats"), "length");
            if (len < .25 || len > 1024) fail("pattern length must be 0.25..1024 beats");
            Pattern& p = song.addPattern(c);
            p.length = len;
            if (t.size() > 3) {
                p.name.clear();
                for (size_t i = 3; i < t.size(); ++i) p.name += (i > 3 ? " " : "") + t[i];
            }
            const int id = p.id;
            st.selectPattern(id);
            st.touch();
            return "{\"ok\":true,\"id\":" + std::to_string(id) + "}";
        }
        if (cmd == "pattern_edit") {
            Pattern& p = patternArg(arg(t, 1, "pattern id"));
            for (const auto& [k, v] : options(t, 2)) {
                if (k == "name") p.name = v;
                else if (k == "channel") p.channel = channelArg(v, false);
                else if (k == "length") {
                    const double len = toNum(v, "length");
                    if (len < .25 || len > 1024) fail("pattern length must be 0.25..1024 beats");
                    p.length = len;
                } else fail("unknown pattern option '" + k + "' (name, channel, length)");
            }
            st.touch();
            return OK;
        }
        if (cmd == "pattern_delete") {
            const int id = patternArg(arg(t, 1, "pattern id")).id;
            auto& ps = song.patterns;
            ps.erase(std::remove_if(ps.begin(), ps.end(), [id](const Pattern& p) { return p.id == id; }), ps.end());
            auto& cl = song.clips;
            cl.erase(std::remove_if(cl.begin(), cl.end(), [id](const Clip& c) { return c.patternId == id; }), cl.end());
            if (ps.empty()) song.addPattern(st.channel);
            if (st.currentPattern == id) { st.currentPattern = 0; st.selectPattern(ps[0].id); }
            st.touch();
            return OK;
        }
        if (cmd == "pattern") {
            const Pattern& p = patternArg(arg(t, 1, "pattern id"));
            std::vector<Note> ns = p.notes;
            std::sort(ns.begin(), ns.end(), [](const Note& a, const Note& b) { return a.start != b.start ? a.start < b.start : a.key < b.key; });
            std::string o = "{\"ok\":true,\"id\":" + std::to_string(p.id) + ",\"name\":" + q(p.name) + ",\"channel\":" + std::to_string(p.channel + 1) +
                            ",\"length_beats\":" + num(p.length) + ",\"notes\":[";
            for (size_t i = 0; i < ns.size(); ++i)
                o += std::string(i ? "," : "") + "[" + std::to_string(ns[i].key) + "," + num(ns[i].start) + "," + num(ns[i].length) + "," +
                     std::to_string(ns[i].velocity) + "," + q(noteName(ns[i].key)) + "]";
            return o + "],\"note_format\":\"[key,start,length,velocity,name]\"}";
        }
        if (cmd == "notes") {
            Pattern& p = patternArg(arg(t, 1, "pattern id"));
            const std::string mode = lower(arg(t, 2, "replace|add"));
            if (mode != "replace" && mode != "add") fail("second word must be replace or add");
            std::vector<Note> add;
            for (size_t i = 3; i < t.size(); ++i) {
                double v[4] = {0, 0, 1, 100};
                std::stringstream ss(t[i]);
                std::string part;
                int k = 0;
                for (; k < 4 && std::getline(ss, part, ':'); ++k) v[k] = toNum(part, "note value");
                if (k < 3) fail("note '" + t[i] + "' must be key:start:length[:velocity]");
                if (v[0] < 0 || v[0] > 127 || v[0] != std::floor(v[0])) fail("note key must be 0..127: '" + t[i] + "'");
                if (v[1] < 0 || v[1] >= p.length) fail("note start must be 0..<pattern length (" + num(p.length) + " beats): '" + t[i] + "'");
                if (v[2] <= 0) fail("note length must be > 0: '" + t[i] + "'");
                Note n;
                n.key = int(v[0]);
                n.start = v[1];
                n.length = std::min(v[2], 1024.0);
                n.velocity = std::clamp(int(std::lround(v[3])), 1, 127);
                add.push_back(n);
            }
            if (mode == "replace") p.notes.clear();
            for (Note& n : add) { n.id = song.newId(); p.notes.push_back(n); }
            st.touch();
            return "{\"ok\":true,\"notes\":" + std::to_string(p.notes.size()) + "}";
        }
        if (cmd == "clip") {
            const int track = toInt(arg(t, 1, "track"), "track");
            if (track < 1 || track > int(song.tracks.size())) fail("track must be 1-" + std::to_string(song.tracks.size()));
            const Pattern& p = patternArg(arg(t, 2, "pattern id"));
            const double start = toNum(arg(t, 3, "start beat"), "start");
            const double len = t.size() > 4 ? toNum(t[4], "length") : p.length;
            if (start < 0 || len <= 0) fail("start must be >= 0 and length > 0 (beats)");
            Clip c;
            c.id = song.newId();
            c.track = track - 1;
            c.patternId = p.id;
            c.start = start;
            c.length = len;
            song.clips.push_back(c);
            st.touch();
            return "{\"ok\":true,\"id\":" + std::to_string(c.id) + "}";
        }
        if (cmd == "clip_delete") {
            const int id = toInt(arg(t, 1, "clip id"), "clip id");
            auto& cl = song.clips;
            const size_t before = cl.size();
            cl.erase(std::remove_if(cl.begin(), cl.end(), [id](const Clip& c) { return c.id == id; }), cl.end());
            if (cl.size() == before) fail("no clip with id " + std::to_string(id));
            st.touch();
            return OK;
        }
        if (cmd == "clips_clear") {
            auto& cl = song.clips;
            if (t.size() > 1) {
                const int track = toInt(t[1], "track") - 1;
                cl.erase(std::remove_if(cl.begin(), cl.end(), [track](const Clip& c) { return c.track == track; }), cl.end());
            } else cl.clear();
            st.touch();
            return OK;
        }
        if (cmd == "track") {
            const int track = toInt(arg(t, 1, "track"), "track");
            if (track < 1 || track > int(song.tracks.size())) fail("track must be 1-" + std::to_string(song.tracks.size()));
            std::string name;
            for (size_t i = 2; i < t.size(); ++i) name += (i > 2 ? " " : "") + t[i];
            if (name.empty()) fail("missing track name");
            song.tracks[size_t(track - 1)].name = name;
            st.touch();
            return OK;
        }
        if (cmd == "mixer") {
            const int c = channelArg(arg(t, 1, "channel"), true);
            Strip& s = c == kMasterFx ? eng.master : c >= kBusFx ? eng.bus[c - kBusFx] : eng.strip[c];
            for (const auto& [k, v] : options(t, 2)) {
                if (c < kChannels && k.size() == 5 && k.rfind("send", 0) == 0 && k[4] >= '1' && k[4] <= '4') { // sendN=percent to bus N
                    const int b = k[4] - '1';
                    if (b >= eng.Buses()) fail("there is no send bus " + std::to_string(b + 1));
                    s.send[b] = std::clamp(float(toNum(v, k.c_str()) / 100), 0.f, 1.f);
                    continue;
                }
                if (k == "pitch") { // the master Pitch, semitones (cents: 0.01)
                    if (c != kMasterFx) fail("pitch is the master's (channel 0)");
                    eng.masterPitch = std::clamp(float(toNum(v, "pitch")), -12.f, 12.f);
                    st.touch();
                }
                else if (k == "volume") s.gain = std::clamp(float(std::pow(10.0, toNum(v, "volume") / 20)), 0.f, 2.f);
                else if (k == "pan") s.pan = std::clamp(float(toNum(v, "pan")), -1.f, 1.f);
                else if (k == "mute") s.mute = toBool(v);
                else if (k == "solo") s.solo = toBool(v);
                else if (k == "pre") s.pre = toBool(v);
                else if (k == "route") s.route = std::clamp(toInt(v, "route"), -1, kChannels); // an Audio Clip: 0 = master, 1..32 = that channel
                else fail("unknown mixer option '" + k + "' (volume, pan, mute, solo, pre, send1..send4 = percent to that bus; the master: pitch = semitones)");
            }
            return "{\"ok\":true" + stripJson(s) + "}";
        }
        if (cmd == "fx_add") {
            const int c = channelArg(arg(t, 1, "channel"), true);
            const std::string type = lower(arg(t, 2, "effect type"));
            const auto opts = options(t, 3);
            Effect* fx = eng.AddFx(c, type);
            if (!fx) {
                auto probe = MakeEffect(type);
                if (!probe) fail("unknown effect '" + type + "' (see effects)");
                if (probe->IsNoteFx() && c == kMasterFx) fail(std::string(probe->Name()) + " is a note effect: it goes on a channel, not the master");
                fail("could not add " + type);
            }
            int at = 0;
            while (at < eng.FxCount(c) && eng.Fx(c, at) != fx) ++at; // its place (modulators and note effects go first)
            try { setFxParams(fx, opts); setModTargetOpt(c, at, opts); } catch (const Error&) { eng.RemoveFx(c, at); throw; }
            return "{\"ok\":true,\"index\":" + std::to_string(at + 1) + ",\"chain\":" + fxListJson(c) + "}";
        }
        if (cmd == "fx_set" || cmd == "fx_remove") {
            const int c = channelArg(arg(t, 1, "channel"), true);
            const int i = toInt(arg(t, 2, "effect index"), "effect index") - 1;
            Effect* fx = eng.Fx(c, i);
            if (!fx) fail("no effect " + std::to_string(i + 1) + " on that channel (it has " + std::to_string(eng.FxCount(c)) + ")");
            if (cmd == "fx_remove") { SetModTarget(c, i, ""); eng.RemoveFx(c, i); } // a modulator gives its slider back
            else { const auto o = options(t, 3); setFxParams(fx, o); setModTargetOpt(c, i, o); }
            return "{\"ok\":true,\"chain\":" + fxListJson(c) + "}";
        }
        if (cmd == "fx_move") { // fx_move <ch|0> <index> up|down (within its section: note / audio)
            const int c = channelArg(arg(t, 1, "channel"), true);
            const int i = toInt(arg(t, 2, "effect index"), "effect index") - 1;
            const std::string dir = lower(arg(t, 3, "up or down"));
            if (dir != "up" && dir != "down") fail("fx_move takes up or down");
            if (!eng.Fx(c, i)) fail("no effect " + std::to_string(i + 1) + " on that channel");
            if (!eng.MoveFx(c, i, dir == "up" ? -1 : 1)) fail("can not move it further (note effects stay above audio effects)");
            return "{\"ok\":true,\"chain\":" + fxListJson(c) + "}";
        }
        if (cmd == "fx_clear") {
            eng.ClearFx(channelArg(arg(t, 1, "channel"), true));
            return OK;
        }
        if (cmd == "play") {
            for (size_t i = 1; i < t.size(); ++i) {
                const std::string a = lower(t[i]);
                if (a == "song") st.songMode = true;
                else if (a == "pattern") st.songMode = false;
                else eng.Locate(std::max(0.0, toNum(t[i], "start beat")));
            }
            eng.Play();
            return OK;
        }
        if (cmd == "pause") { eng.Pause(); return OK; }
        if (cmd == "stop") { eng.Stop(); eng.AllNotesOff(); return OK; }
        if (cmd == "window") { // window <playlist|pianoroll|channels|mixer|effects|instrument|keyboard|automation|quantize|settings> open|close
            const std::string w = lower(arg(t, 1, "window name")), a = lower(arg(t, 2, "open or close"));
            if (a != "open" && a != "close") fail("window <name> open|close");
            (a == "open" ? st.showWindow : st.hideWindow) = w;
            return OK;
        }
        if (cmd == "select") {
            const int c = channelArg(arg(t, 1, "channel"), true, false);
            if (c == kMasterFx) st.selectMaster();
            else if (c >= kBusFx) st.selectBus(c - kBusFx);
            else st.selectChannel(c);
            return OK;
        }
        if (cmd == "save") {
            SaveSession();
            return OK;
        }
        if (cmd == "songs") {
            namespace fs = std::filesystem;
            std::vector<std::pair<std::string, std::string>> files;
            std::error_code ec;
            for (const std::string& dir : {SongsDir(), ShippedSongsDir()}) { // the user's, then the shipped ones
                for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
                    if (it->path().extension() == ".dsong") files.push_back({it->path().stem().string(), it->path().string()});
                ec.clear();
            }
            std::sort(files.begin(), files.end());
            std::string o = "{\"ok\":true,\"dir\":" + q(SongsDir()) + ",\"current\":" + q(st.songFile) + ",\"songs\":[";
            for (size_t i = 0; i < files.size(); ++i) o += std::string(i ? "," : "") + "{\"name\":" + q(files[i].first) + ",\"path\":" + q(files[i].second) + "}";
            return o + "]}";
        }
        if (cmd == "song_save" || cmd == "song_load") {
            std::string name;
            for (size_t i = 1; i < t.size(); ++i) name += (i > 1 ? " " : "") + t[i];
            if (name.empty()) fail("missing song name");
            if (name.find("..") != std::string::npos) fail("song name must not contain '..'");
            const std::string path = SongFilePath(name, cmd == "song_save");
            std::string err;
            if (cmd == "song_save" ? !SaveSongFile(path, err) : !LoadSongFile(path, err)) fail(err);
            return "{\"ok\":true,\"path\":" + q(path) + "}";
        }
        fail("unknown command '" + t[0] + "'");
    } catch (const Error& e) {
        return "{\"ok\":false,\"error\":" + q(e.msg) + "}";
    }
}

} // namespace daw
