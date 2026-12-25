#include "Presets.h"
#include "AppState.h"
#include "Song.h"
#include "audio/Engine.h"
#include "audio/Wavetable.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <sstream>
#include <vector>

namespace daw {

namespace fs = std::filesystem;

namespace {

using Values = std::map<std::string, std::string>;

std::string key(const std::string& name) // "Filter decay" -> "filterdecay", "1/8 D" -> "1/8d"
{
    std::string o;
    for (char c : name)
        if (c != ' ' && c != '-' && c != '_' && c != '.') o += char(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

bool readFile(const std::string& path, Values& v, std::string& error)
{
    std::ifstream in(path);
    if (!in) { error = "can not read " + path; return false; }
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        v[line.substr(0, eq)] = line.substr(eq + 1);
    }
    if (v.find("kind") == v.end()) { error = fs::path(path).filename().string() + " is not a preset"; return false; }
    return true;
}

bool writeFile(const std::string& path, const std::string& text, std::string& error)
{
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream out(path);
    if (!out || !(out << text)) { error = "can not write " + path; return false; }
    return true;
}

// one line per parameter: name=value
template <class P>
std::string paramLines(const std::vector<ParamInfo>& ps, const P& get)
{
    std::ostringstream o;
    for (size_t i = 0; i < ps.size(); ++i) {
        if (ps[i].kind == ParamInfo::Kind::Hidden || ps[i].kind == ParamInfo::Kind::SidechainRef || ps[i].kind == ParamInfo::Kind::ChannelRef) continue;
        o << key(ps[i].name) << "=" << get(int(i)) << "\n";
    }
    return o.str();
}

// calls set(index, value) for every parameter the file names (in parameter order)
template <class S>
void applyParams(const std::vector<ParamInfo>& ps, const Values& v, const S& set)
{
    for (size_t i = 0; i < ps.size(); ++i) {
        if (ps[i].kind == ParamInfo::Kind::Hidden || ps[i].kind == ParamInfo::Kind::SidechainRef || ps[i].kind == ParamInfo::Kind::ChannelRef) continue;
        if (auto it = v.find(key(ps[i].name)); it != v.end()) set(int(i), float(std::atof(it->second.c_str())));
    }
}

// a wavetable in a preset: inside the project as a project-relative path (the preset works on any
// computer, and shows nothing of this one's folders); back to a full path when loading
std::string tableToFile(const std::string& t)
{
    const std::string root = State().root + "/";
    return t.rfind(root, 0) == 0 ? t.substr(root.size()) : t;
}
std::string tableFromFile(const std::string& t)
{
    return t.empty() || t.rfind("builtin:", 0) == 0 || t[0] == '/' ? t : State().root + "/" + t;
}
// Wavetable 2 also has "audio:<path>" (the path kept inside Citrux's folder relative, as above) and "drawn:" tables
std::string wt2TableToFile(const std::string& t) { return t.rfind("audio:", 0) == 0 ? "audio:" + tableToFile(t.substr(6)) : tableToFile(t); }
std::string wt2TableFromFile(const std::string& t)
{
    if (t.rfind("audio:", 0) == 0) return "audio:" + tableFromFile(t.substr(6));
    return t.rfind("drawn:", 0) == 0 ? t : tableFromFile(t);
}

std::mt19937& rng()
{
    static std::mt19937 r{std::random_device{}()};
    return r;
}
float rnd(float a = 0, float b = 1) { return std::uniform_real_distribution<float>(a, b)(rng()); }
int rndi(int a, int b) { return std::uniform_int_distribution<int>(a, b)(rng()); }

// A random value for a parameter, kept musical: short attacks, sustains that sound, a usable range.
float randomValue(const ParamInfo& p)
{
    if (p.kind == ParamInfo::Kind::Choice) return float(rndi(0, int(p.choices.size()) - 1));
    if (p.kind == ParamInfo::Kind::Toggle) return rnd() < .5f ? 0.f : 1.f;
    const std::string k = key(p.name);
    float lo = 0, hi = 1;
    if (k == "attack") hi = .45f;
    else if (k == "release") hi = .6f;
    else if (k == "decay" || k == "filterdecay" || k == "positiondecay") lo = .15f, hi = .8f;
    else if (k == "sustain") lo = .3f;
    else if (k == "cutoff") lo = .35f;
    else if (k == "resonance") hi = .7f;
    return ParamFromNorm(p, rnd(lo, hi));
}

bool keepOnRandom(const ParamInfo& p) // the output level stays where the user put it
{
    const std::string k = key(p.name);
    return k == "volume" || k == "engine" || k == "bendrange" || k == "wheelrange";
}

// A random DX7 voice: every operator and the voice settings, inside the DX7's ranges, no pitch envelope.
void randomDx7(std::array<uint8_t, 156>& v)
{
    for (int o = 0; o < 6; ++o) {
        uint8_t* d = v.data() + 21 * o;
        for (int k = 0; k < 4; ++k) d[k] = uint8_t(rndi(k == 0 ? 50 : 20, 99)); // rates
        d[4] = 99;                                                                // L1
        d[5] = uint8_t(rndi(50, 99));
        d[6] = uint8_t(rndi(30, 99));
        d[7] = 0;                                                                 // L4: silent after release
        d[8] = uint8_t(rndi(20, 70));                                             // break point
        d[9] = uint8_t(rndi(0, 40));
        d[10] = uint8_t(rndi(0, 40));
        d[11] = uint8_t(rndi(0, 3));
        d[12] = uint8_t(rndi(0, 3));
        d[13] = uint8_t(rndi(0, 3));                                              // rate scaling
        d[14] = uint8_t(rndi(0, 1));                                              // AM sensitivity
        d[15] = uint8_t(rndi(0, 4));                                              // velocity sensitivity
        d[16] = uint8_t(rndi(60, 99));                                            // output level
        d[17] = 0;                                                                // ratio mode
        d[18] = uint8_t(rnd() < .6f ? rndi(0, 2) : rndi(0, 8));                   // coarse
        d[19] = uint8_t(rnd() < .7f ? 0 : rndi(0, 99));                           // fine
        d[20] = uint8_t(rndi(4, 10));                                             // detune
    }
    for (int k = 126; k < 130; ++k) v[size_t(k)] = 99; // pitch EG rates
    for (int k = 130; k < 134; ++k) v[size_t(k)] = 50; // pitch EG levels: no bend
    v[134] = uint8_t(rndi(0, 31));                     // algorithm
    v[135] = uint8_t(rndi(0, 7));                      // feedback
    v[136] = 1;                                        // oscillator key sync
    v[137] = uint8_t(rndi(10, 60));                    // LFO speed
    v[138] = uint8_t(rndi(0, 40));                     // LFO delay
    v[139] = uint8_t(rnd() < .5f ? 0 : rndi(0, 15));   // pitch mod depth
    v[140] = uint8_t(rnd() < .5f ? 0 : rndi(0, 30));   // amp mod depth
    v[141] = 0;
    v[142] = uint8_t(rndi(0, 5));                      // LFO wave
    v[143] = uint8_t(rndi(0, 4));                      // pitch mod sensitivity
    v[144] = 24;                                       // transpose: none
    const char* name = "RANDOM    ";
    for (int k = 0; k < 10; ++k) v[size_t(145 + k)] = uint8_t(name[k]);
}

void startSynth(int ch, const std::string& kind)
{
    Engine& eng = Audio();
    if (kind == "hexwave") eng.SetHexSynth(ch);
    else if (kind == "wavetable") MakeWavetableSynth(ch);
    else if (kind == "fm") eng.SetDexed(ch);
    else if (kind == "mono") eng.SetMonoSynth(ch);
    else if (kind == "drumsynth") eng.SetDrumSynth(ch);
    else if (kind == "string") eng.SetStringSynth(ch);
    else if (kind == "guitar") eng.SetGuitar(ch);
    else if (kind == "pad") eng.SetPad(ch);
    else if (kind == "one") eng.SetOne(ch);
    else if (kind == "wavetable2") MakeWt2Synth(ch);
    else if (kind == "squee") eng.SetSquee(ch);
    else if (kind == "acid") eng.SetAcidSynth(ch);
    else if (kind == "oldtimer") eng.SetOldtimer(ch);
    else if (kind == "noise") eng.SetNoiseGen(ch);
    else if (kind == "chip") eng.SetChip(ch);
    else if (kind == "granular") eng.SetGranular(ch);
    else if (kind == "additive") eng.SetAdditive(ch);
    else if (kind == "spectral") eng.SetSpectral(ch);
}

} // namespace

std::string PresetRoot() { return State().root + "/resources/presets"; }

std::string InstrumentKind(int ch)
{
    Engine& eng = Audio();
    if (eng.IsHexSynth(ch)) return "hexwave";
    if (eng.IsWavetable(ch)) return "wavetable";
    if (eng.IsDexed(ch)) return "fm";
    if (eng.IsMono(ch)) return "mono";
    if (eng.IsDrumSynth(ch)) return "drumsynth";
    if (eng.IsString(ch)) return "string";
    if (eng.IsGuitar(ch)) return "guitar";
    if (eng.IsPad(ch)) return "pad";
    if (eng.IsOne(ch)) return "one";
    if (eng.IsWt2(ch)) return "wavetable2";
    if (eng.IsSquee(ch)) return "squee";
    if (eng.IsAcid(ch)) return "acid";
    if (eng.IsOldtimer(ch)) return "oldtimer";
    if (eng.IsNoiseGen(ch)) return "noise";
    if (eng.IsChip(ch)) return "chip";
    if (eng.IsGranular(ch)) return "granular";
    if (eng.IsAdditive(ch)) return "additive";
    if (eng.IsSpectral(ch)) return "spectral";
    return {};
}

std::string InstrumentPresetDir(const std::string& kind) { return PresetRoot() + "/instrument/" + kind; }

std::vector<PresetBank> FindPresetBanks(const std::string& kind)
{
    std::vector<PresetBank> banks;
    const fs::path root = InstrumentPresetDir(kind);
    std::error_code ec;
    std::vector<fs::path> dirs{root};
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec)) dirs.push_back(it->path());
    std::sort(dirs.begin() + 1, dirs.end());
    for (const fs::path& d : dirs) {
        PresetBank b;
        b.name = d == root ? std::string() : fs::relative(d, root, ec).generic_string();
        for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && it->path().extension() == ".preset") b.files.push_back(it->path().string());
        std::sort(b.files.begin(), b.files.end());
        if (!b.files.empty()) banks.push_back(std::move(b));
    }
    return banks;
}

std::string* PresetNameOf(int ch, std::string** file)
{
    Engine& eng = Audio();
    const std::string kind = InstrumentKind(ch);
    std::string *n = nullptr, *f = nullptr;
    if (kind == "mono") { n = &eng.mono[ch].presetName; f = &eng.mono[ch].presetFile; }
    else if (kind == "wavetable2") { n = &eng.wt2[ch].presetName; f = &eng.wt2[ch].presetFile; }
    else if (kind == "hexwave") { n = &eng.hex[ch].presetName; f = &eng.hex[ch].presetFile; }
    else if (kind == "guitar") { n = &eng.guitar[ch].presetName; f = &eng.guitar[ch].presetFile; }
    else if (kind == "wavetable") { n = &eng.wt[ch].presetName; f = &eng.wt[ch].presetFile; }
    if (file) *file = f;
    return n;
}

std::string EffectPresetDir(const Effect& fx)
{
    std::string name = fx.Name();
    std::replace(name.begin(), name.end(), '/', '-');
    return PresetRoot() + "/effect/" + name;
}

bool SaveInstrumentPreset(int ch, const std::string& path, std::string& error)
{
    Engine& eng = Audio();
    const std::string kind = InstrumentKind(ch);
    std::ostringstream o;
    o << "kind=" << kind << "\n";
    if (kind == "granular") { // its settings and its sample (a path)
        auto smp = eng.GranularSample(ch);
        o << "sample=" << (smp ? smp->path : std::string()) << "\n";
        o << paramLines(GranularParams::Params(), [&](int i) { return eng.gran[ch].Get(i); });
    } else if (kind == "additive") {
        o << paramLines(AdditiveParams::Params(), [&](int i) { return eng.additive[ch].Get(i); });
    } else if (kind == "spectral") {
        o << paramLines(SpectralParams::Params(), [&](int i) { return eng.spectral[ch].Get(i); });
        o << "picture=" << eng.spectral[ch].Encode() << "\n";
    } else if (kind == "chip") {
        o << paramLines(ChipParams::Params(), [&](int i) { return eng.chip[ch].Get(i); });
    } else if (kind == "noise") {
        o << paramLines(NoiseGenParams::Params(), [&](int i) { return eng.ngen[ch].Get(i); });
    } else if (kind == "oldtimer") {
        o << paramLines(OldParams::Params(), [&](int i) { return eng.old[ch].Get(i); });
    } else if (kind == "acid") {
        o << paramLines(AcidParams::Params(), [&](int i) { return eng.acid[ch].Get(i); });
    } else if (kind == "string") {
        o << paramLines(StringParams::Params(), [&](int i) { return eng.strings[ch].Get(i); });
    } else if (kind == "guitar") {
        o << paramLines(GuitarParams::Params(), [&](int i) { return eng.guitar[ch].Get(i); });
    } else if (kind == "pad") {
        o << paramLines(PadParams::Params(), [&](int i) { return eng.pad[ch].Get(i); });
    } else if (kind == "one") { // the rows, the mod wheel's routing (not a row), the patch's name
        const OneParams& op = eng.one[ch];
        const auto& ps = OneParams::Params();
        o << paramLines(ps, [&](int i) { return op.Get(i); });
        for (int i = 0; i < OneParams::kCount; ++i)
            if (ps[size_t(i)].kind == ParamInfo::Kind::Hidden) o << key(ps[size_t(i)].name) << "=" << op.Get(i) << "\n";
        o << "patchname=" << op.patchName << "\n";
    } else if (kind == "mono") {
        o << paramLines(MonoParams::Params(), [&](int i) { return eng.mono[ch].Get(i); });
    } else if (kind == "drumsynth") { // pad1model=..., pad1key=<MIDI key, -1 = none>, ...
        const DrumKit& kit = eng.drum[ch];
        const auto& ps = DrumPadParams::Params();
        for (int p = 0; p < DrumKit::kPads; ++p)
            for (int i = 0; i < DrumPadParams::kCount; ++i)
                o << "pad" << p + 1 << key(ps[size_t(i)].name) << "="
                  << (i == DrumPadParams::kKey ? float(DrumPadParams::KeyOf(kit.Get(p, i))) : kit.Get(p, i)) << "\n";
    } else if (kind == "hexwave") {
        o << paramLines(HexParams::Params(), [&](int i) { return eng.hex[ch].Get(i); });
    } else if (kind == "squee") {
        o << paramLines(SqueeParams::Params(), [&](int i) { return eng.squee[ch].Get(i); });
        o << "patchname=" << eng.squee[ch].patchName << "\n";
    } else if (kind == "wavetable2") {
        for (int k = 0; k < Wt2Params::kOscs; ++k) o << char('a' + k) << "=" << wt2TableToFile(eng.wt2[ch].table[k]) << "\n";
        o << paramLines(Wt2Params::Params(), [&](int i) { return eng.wt2[ch].Get(i); });
    } else if (kind == "wavetable") {
        o << "a=" << tableToFile(eng.wt[ch].table[0]) << "\nb=" << tableToFile(eng.wt[ch].table[1]) << "\n";
        o << paramLines(WtParams::Params(), [&](int i) { return eng.wt[ch].Get(i); });
    } else if (kind == "fm") {
        const DexedParams& d = eng.dexed[ch];
        char hx[3];
        o << "voicename=" << d.name << "\nvoice=";
        for (uint8_t b : d.voice) { std::snprintf(hx, sizeof hx, "%02x", b); o << hx; }
        o << "\n" << paramLines(DexedParams::Params(), [&](int i) { return d.Get(i); });
    } else {
        error = "only HexWave, FM, Wavetable, Wavetable 2, Mono, String, Guitar, Pad, One, Acid, Oldtimer, Noise Generator, Chip, Granular, Additive, Spectral and Drum Synth channels have presets";
        return false;
    }
    if (!writeFile(path, o.str(), error)) return false;
    std::string* file = nullptr;
    if (std::string* name = PresetNameOf(ch, &file)) { *name = fs::path(path).stem().string(); *file = path; }
    return true;
}

bool LoadInstrumentPreset(int ch, const std::string& path, std::string& error)
{
    Values v;
    if (!readFile(path, v, error)) return false;
    Engine& eng = Audio();
    const std::string kind = v["kind"] == "drums" ? std::string("drumsynth") : v["kind"]; // kits from before the rename
    if (kind == "granular") {
        GranularParams& gp = eng.gran[ch];
        gp.Reset();
        applyParams(GranularParams::Params(), v, [&](int i, float x) { gp.Set(i, x); });
        if (!v["sample"].empty()) { // its sample, when it is there
            std::string err;
            if (auto smp = LoadWav(v["sample"], err)) eng.SetGranularSample(ch, std::move(smp));
        }
    } else if (kind == "additive") {
        AdditiveParams& ap = eng.additive[ch];
        ap.Reset();
        applyParams(AdditiveParams::Params(), v, [&](int i, float x) { ap.Set(i, x); });
    } else if (kind == "spectral") {
        SpectralParams& sp = eng.spectral[ch];
        sp.Reset();
        applyParams(SpectralParams::Params(), v, [&](int i, float x) { sp.Set(i, x); });
        if (auto it = v.find("picture"); it != v.end()) sp.Decode(it->second);
    } else if (kind == "chip") {
        ChipParams& cp = eng.chip[ch];
        cp.Reset();
        applyParams(ChipParams::Params(), v, [&](int i, float x) { cp.Set(i, x); });
    } else if (kind == "noise") {
        NoiseGenParams& np = eng.ngen[ch];
        np.Reset();
        applyParams(NoiseGenParams::Params(), v, [&](int i, float x) { np.Set(i, x); });
    } else if (kind == "oldtimer") {
        OldParams& op = eng.old[ch];
        op.Reset();
        applyParams(OldParams::Params(), v, [&](int i, float x) { op.Set(i, x); });
    } else if (kind == "acid") {
        AcidParams& ap = eng.acid[ch];
        ap.Reset();
        applyParams(AcidParams::Params(), v, [&](int i, float x) { ap.Set(i, x); });
    } else if (kind == "string") {
        StringParams& sp = eng.strings[ch];
        sp.Reset();
        applyParams(StringParams::Params(), v, [&](int i, float x) { sp.Set(i, x); });
    } else if (kind == "pad") {
        PadParams& pp = eng.pad[ch];
        pp.Reset();
        applyParams(PadParams::Params(), v, [&](int i, float x) { pp.Set(i, x); });
    } else if (kind == "one") {
        OneParams& op = eng.one[ch];
        const auto& ps = OneParams::Params();
        op.Reset();
        applyParams(ps, v, [&](int i, float x) { op.Set(i, x); });
        for (int i = 0; i < OneParams::kCount; ++i)
            if (ps[size_t(i)].kind == ParamInfo::Kind::Hidden)
                if (auto it = v.find(key(ps[size_t(i)].name)); it != v.end()) op.Set(i, float(std::atof(it->second.c_str())));
        if (auto it = v.find("patchname"); it != v.end()) op.patchName = it->second;
        op.PatchLoaded();
    } else if (kind == "guitar") {
        GuitarParams& gp = eng.guitar[ch];
        gp.Reset();
        applyParams(GuitarParams::Params(), v, [&](int i, float x) { gp.Set(i, x); });
    } else if (kind == "mono") {
        MonoParams& m = eng.mono[ch];
        m.Reset();
        applyParams(MonoParams::Params(), v, [&](int i, float x) { m.Set(i, x); });
    } else if (kind == "drumsynth") {
        DrumKit& kit = eng.drum[ch];
        kit.Reset();
        const auto& ps = DrumPadParams::Params();
        for (int p = 0; p < DrumKit::kPads; ++p)
            for (int i = 0; i < DrumPadParams::kCount; ++i)
                if (auto it = v.find("pad" + std::to_string(p + 1) + key(ps[size_t(i)].name)); it != v.end()) {
                    const float x = float(std::atof(it->second.c_str()));
                    kit.Set(p, i, i == DrumPadParams::kKey ? DrumPadParams::KeyParam(int(x)) : x);
                }
    } else if (kind == "hexwave") {
        HexParams& h = eng.hex[ch];
        h.Reset();
        applyParams(HexParams::Params(), v, [&](int i, float x) { if (i != HexParams::kWave) h.Set(i, x); });
        if (auto it = v.find(key(HexParams::Params()[HexParams::kWave].name)); it != v.end()) // last: a wave sets its own shape
            if (int(std::atof(it->second.c_str())) != HexParams::Custom) h.Set(HexParams::kWave, float(std::atof(it->second.c_str())));
    } else if (kind == "squee") {
        SqueeParams& q = eng.squee[ch];
        q.Reset();
        applyParams(SqueeParams::Params(), v, [&](int i, float x) { q.Set(i, x); });
        if (auto it = v.find("patchname"); it != v.end()) q.patchName = it->second;
        q.bankFile.clear();
        q.program = -1;
    } else if (kind == "wavetable2") {
        Wt2Params& w = eng.wt2[ch];
        w.Reset();
        applyParams(Wt2Params::Params(), v, [&](int i, float x) { w.Set(i, x); });
        for (int k = 0; k < Wt2Params::kOscs; ++k)
            if (const std::string& t = v[std::string(1, char('a' + k))]; !t.empty()) w.table[k] = wt2TableFromFile(t);
    } else if (kind == "wavetable") {
        WtParams& w = eng.wt[ch];
        w.Reset();
        applyParams(WtParams::Params(), v, [&](int i, float x) { w.Set(i, x); });
        if (!v["a"].empty()) w.table[0] = tableFromFile(v["a"]);
        if (!v["b"].empty()) w.table[1] = tableFromFile(v["b"]);
    } else if (kind == "fm") {
        DexedParams& d = eng.dexed[ch];
        d.Reset();
        const std::string& hx = v["voice"];
        for (size_t k = 0; k < d.voice.size() && 2 * k + 1 < hx.size(); ++k) d.voice[k] = uint8_t(std::strtol(hx.substr(2 * k, 2).c_str(), nullptr, 16));
        if (!v["voicename"].empty()) d.name = v["voicename"];
        applyParams(DexedParams::Params(), v, [&](int i, float x) { d.Set(i, x); });
    } else {
        error = fs::path(path).filename().string() + " is not an instrument preset";
        return false;
    }
    eng.ClearSample(ch);
    startSynth(ch, kind);
    UseChannel(ch);
    std::string* file = nullptr;
    if (std::string* name = PresetNameOf(ch, &file)) { *name = fs::path(path).stem().string(); *file = path; }
    State().touch();
    return true;
}

void RandomizeInstrument(int ch)
{
    Engine& eng = Audio();
    const std::string kind = InstrumentKind(ch);
    if (kind == "granular") { // every option, but Volume and Root (not silent / too loud, the same key); the sample stays
        GranularParams& gp = eng.gran[ch];
        const auto& ps = GranularParams::Params();
        for (int i = 0; i < GranularParams::kCount; ++i)
            if (i != GranularParams::kVolume && i != GranularParams::kRoot) gp.Set(i, randomValue(ps[size_t(i)]));
    } else if (kind == "additive") { // other partials and shaping; the volume stays, the envelope playable
        AdditiveParams& ap = eng.additive[ch];
        const auto& ps = AdditiveParams::Params();
        for (int i = 0; i < AdditiveParams::kCount; ++i)
            if (i != AdditiveParams::kVolume) ap.Set(i, randomValue(ps[size_t(i)]));
        for (const int first : {int(AdditiveParams::kH1), int(AdditiveParams::kB1)}) { // sparser, falling towards the top: musical more often
            for (int i = 0; i < AdditiveParams::kPartials; ++i)
                ap.Set(first + i, rnd() < .35f ? 0.f : rnd(0, 100) / (1.f + float(i) * rnd(0, .5f)));
            ap.Set(first, rnd(50, 100));
        }
        ap.Set(AdditiveParams::kMorph, rnd() < .5f ? 0.f : rnd(0, 100));
        ap.Set(AdditiveParams::kStretch, rnd() < .7f ? 0.f : rnd(-40, 60));
        ap.Set(AdditiveParams::kAttack, ParamFromNorm(ps[AdditiveParams::kAttack], rnd(0, .6f)));
        ap.Set(AdditiveParams::kSustain, rnd(20, 100));
    } else if (kind == "spectral") { // another starting picture, length and loop; the volume stays, the envelope playable
        SpectralParams& sp = eng.spectral[ch];
        static const char* shapes[] = {"organ", "bell", "sweep", "pad", "riser"};
        sp.Set(SpectralParams::kRange, rnd(3, 7));
        sp.SetShape(shapes[int(rnd(0, 4.99f))]);
        sp.Set(SpectralParams::kLength, ParamFromNorm(SpectralParams::Params()[SpectralParams::kLength], rnd(.3f, .8f)));
        sp.Set(SpectralParams::kAttack, ParamFromNorm(SpectralParams::Params()[SpectralParams::kAttack], rnd(0, .5f)));
        sp.Set(SpectralParams::kRelease, ParamFromNorm(SpectralParams::Params()[SpectralParams::kRelease], rnd(.2f, .7f)));
        if (rnd() < .4f) sp.Set(SpectralParams::kNoise, rnd(0, 60));
    } else if (kind == "chip") { // another chip sound: a playable envelope, sweeps and arps sometimes
        ChipParams& cp = eng.chip[ch];
        const auto& ps = ChipParams::Params();
        for (int i = 0; i < ChipParams::kCount; ++i)
            if (i != ChipParams::kOutVolume && i != ChipParams::kPoly && i != ChipParams::kFrameRate) cp.Set(i, randomValue(ps[size_t(i)]));
        cp.Set(ChipParams::kVolume, rnd(9, 15));
        cp.Set(ChipParams::kAttack, rnd() < .7f ? 0.f : rnd(1, 10));
        cp.Set(ChipParams::kSweep, rnd() < .7f ? 0.f : rnd(-24, 24));
        cp.Set(ChipParams::kArp, rnd() < .6f ? 0.f : float(rndi(1, 9)));
        cp.Set(ChipParams::kVibDepth, rnd() < .5f ? 0.f : rnd(5, 40));
        cp.Set(ChipParams::kDutySweep, rnd() < .7f ? 0.f : rnd(2, 10));
    } else if (kind == "noise") { // another noise: the volume stays, the envelope playable
        NoiseGenParams& np = eng.ngen[ch];
        const auto& ps = NoiseGenParams::Params();
        for (int i = 0; i < NoiseGenParams::kCount; ++i)
            if (i != NoiseGenParams::kVolume) np.Set(i, randomValue(ps[size_t(i)]));
        np.Set(NoiseGenParams::kCutoff, ParamFromNorm(ps[NoiseGenParams::kCutoff], rnd(.5f, 1.f)));
        np.Set(NoiseGenParams::kHighPass, ParamFromNorm(ps[NoiseGenParams::kHighPass], rnd(0, .4f)));
        np.Set(NoiseGenParams::kSustain, rnd(40, 100));
    } else if (kind == "oldtimer") { // another patch: the switches and levels in useful places, the output stays
        OldParams& op = eng.old[ch];
        const auto& ps = OldParams::Params();
        for (int i = 0; i < OldParams::kCount; ++i)
            if (i != OldParams::kVolume && i != OldParams::kA440 && i != OldParams::kTune && i != OldParams::kBendRange && i != OldParams::kPriority)
                op.Set(i, randomValue(ps[size_t(i)]));
        op.Set(OldParams::kOn1, 1);
        op.Set(OldParams::kVol1, rnd(6, 10));
        op.Set(OldParams::kOsc3Ctrl, rnd() < .8f ? 1.f : 0.f);
        op.Set(OldParams::kFbOn, rnd() < .3f ? 1.f : 0.f);
        op.Set(OldParams::kNoiseOn, rnd() < .2f ? 1.f : 0.f);
        op.Set(OldParams::kCutoff, ParamFromNorm(ps[OldParams::kCutoff], rnd(.25f, .7f)));
        op.Set(OldParams::kEmphasis, rnd(0, 8));
        op.Set(OldParams::kASustain, rnd(4, 10));
        op.Set(OldParams::kModWheel, rnd() < .5f ? 0.f : rnd(0, 40));
    } else if (kind == "acid") { // another bass line: the volume stays, the filter in a useful range
        AcidParams& ap = eng.acid[ch];
        const auto& ps = AcidParams::Params();
        for (int i = 0; i < AcidParams::kCount; ++i)
            if (i != AcidParams::kVolume && i != AcidParams::kTuning) ap.Set(i, randomValue(ps[size_t(i)]));
        ap.Set(AcidParams::kCutoff, ParamFromNorm(ps[AcidParams::kCutoff], rnd(.2f, .6f)));
        ap.Set(AcidParams::kResonance, rnd(40, 92));
        ap.Set(AcidParams::kDrive, rnd() < .6f ? 0.f : rnd(10, 60));
    } else if (kind == "string") { // another string: the volume and the body type's amount stay sensible
        StringParams& sp = eng.strings[ch];
        const auto& ps = StringParams::Params();
        for (int i = 0; i < StringParams::kCount; ++i)
            if (i != StringParams::kVolume && i != StringParams::kGate && i != StringParams::kNorm) sp.Set(i, randomValue(ps[size_t(i)]));
        sp.Set(StringParams::kDecay, ParamFromNorm(ps[StringParams::kDecay], rnd(.35f, .8f)));
        sp.Set(StringParams::kStiffness, rnd() < .6f ? rnd(0, 20) : rnd(20, 90));
    } else if (kind == "pad") { // another pad: new partials and bands; the envelope stays slow, the volume stays
        PadParams& pp = eng.pad[ch];
        const auto& ps = PadParams::Params();
        for (int i = 0; i < PadParams::kFirstPlay; ++i) pp.Set(i, randomValue(ps[size_t(i)]));
        for (const int first : {int(PadParams::kH1), int(PadParams::kB1)}) {
            for (int i = 0; i < PadParams::kPartials; ++i) pp.Set(first + i, rnd() < .45f ? 0.f : rnd(0, 100));
            pp.Set(first, rnd(60, 100));
        }
        pp.Set(PadParams::kMorph, rnd() < .5f ? 0.f : rnd(0, 100));
        pp.Set(PadParams::kWidth, ParamFromNorm(ps[PadParams::kWidth], rnd(.35f, .85f)));
        pp.Set(PadParams::kStretch, rnd() < .7f ? 0.f : rnd(-30, 30));
        pp.Set(PadParams::kAttack, ParamFromNorm(ps[PadParams::kAttack], rnd(.4f, .8f)));
        pp.Set(PadParams::kRelease, ParamFromNorm(ps[PadParams::kRelease], rnd(.5f, .85f)));
    } else if (kind == "one") { // another sound: oscillators, filter, envelopes, mod env, LFOs; the voice, arpeggiator, effects and volume stay
        OneParams& op = eng.one[ch];
        const auto& ps = OneParams::Params();
        // (the .sy1 numbers: oscillators 0-8, mod env 10-13, filter 14-23, amp 25-28, LFOs 41-49 57 58, osc 1 detune 76, sub 95-97)
        static const int sound[] = {0, 1, 2, 3, 5, 6, 7, 8, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
                                    25, 26, 27, 28, 41, 42, 43, 44, 45, 46, 47, 48, 49, 57, 58, 71, 76, 95, 96, 97};
        for (int i : sound) op.Set(i, randomValue(ps[size_t(i)]));
        op.SetNative(19, int(rnd(30, 110)));  // cutoff: not closed
        op.SetNative(20, int(rnd(0, 90)));    // resonance: not screaming
        op.SetNative(25, rnd() < .6f ? int(rnd(0, 20)) : int(rnd(20, 90))); // amp attack: often quick
        op.SetNative(27, int(rnd(40, 127)));  // amp sustain: playable
        op.SetNative(45, rnd() < .7f ? 0 : int(rnd(0, 70))); // FM: sometimes
        op.SetNative(57, rnd() < .5f ? 1 : 0);
        op.SetNative(58, rnd() < .3f ? 1 : 0);
        op.patchName = "Random";
        op.patchFile.clear();
        op.PatchLoaded();
    } else if (kind == "guitar") { // another guitar: the play mode, chords and volume stay; damping and pick in playable ranges
        GuitarParams& gp = eng.guitar[ch];
        const auto& ps = GuitarParams::Params();
        for (int i = 0; i < GuitarParams::kCount; ++i)
            if (i < GuitarParams::kFirstPlay && i != GuitarParams::kTuning && i != GuitarParams::kSustain && i != GuitarParams::kPickNoise)
                gp.Set(i, randomValue(ps[size_t(i)]));
        gp.Set(GuitarParams::kStringDamp, rnd(30, 75));
        gp.Set(GuitarParams::kPalm, rnd() < .7f ? 0.f : rnd(10, 60));
        gp.Set(GuitarParams::kPickVolume, rnd(5, 40));
        gp.Set(GuitarParams::kBodyLevel, rnd(30, 70));
    } else if (kind == "mono") { // a bass that stays a bass: no wild pitch, the sub and filter in useful ranges
        MonoParams& m = eng.mono[ch];
        const auto& ps = MonoParams::Params();
        for (int i = 0; i < MonoParams::kCount; ++i)
            if (i != MonoParams::kPitch && i != MonoParams::kGain && !keepOnRandom(ps[size_t(i)])) m.Set(i, randomValue(ps[size_t(i)]));
        m.Set(MonoParams::kLfoPitch, rnd() < .8f ? 0.f : rnd(0, 15));
        m.Set(MonoParams::kCutoff, ParamFromNorm(ps[MonoParams::kCutoff], rnd(.2f, .7f)));
        m.Set(MonoParams::kAttack, ParamFromNorm(ps[MonoParams::kAttack], rnd(0, .3f)));
        m.Set(MonoParams::kDrive, rnd() < .5f ? 0.f : rnd(0, 60));
    } else if (kind == "drumsynth") { // the same kit, other sounds: model, key, choke, level and pan stay
        DrumKit& kit = eng.drum[ch];
        for (int p = 0; p < DrumKit::kPads; ++p) {
            const float def = DrumPadParams::DefaultDecay(int(kit.Get(p, DrumPadParams::kModel)));
            kit.Set(p, DrumPadParams::kTune, rnd() < .4f ? 0.f : float(rndi(-5, 5)));
            kit.Set(p, DrumPadParams::kDecay, def * rnd(.55f, 1.6f));
            kit.Set(p, DrumPadParams::kTone, rnd(15, 85));
            kit.Set(p, DrumPadParams::kSnap, rnd(15, 85));
            kit.Set(p, DrumPadParams::kDrive, rnd() < .6f ? 0.f : rnd(5, 45));
        }
    } else if (kind == "hexwave") {
        HexParams& h = eng.hex[ch];
        const auto& ps = HexParams::Params();
        for (int i = 0; i < HexParams::kCount; ++i)
            if (i != HexParams::kWave && !keepOnRandom(ps[size_t(i)])) h.Set(i, randomValue(ps[size_t(i)]));
        // a named wave half of the time (it sets the shape), else the random shape stays (Custom)
        if (rnd() < .5f) h.Set(HexParams::kWave, float(rndi(0, HexParams::Custom - 1)));
    } else if (kind == "wavetable") {
        WtParams& w = eng.wt[ch];
        const auto& ps = WtParams::Params();
        for (int i = 0; i < WtParams::kCount; ++i)
            if (!keepOnRandom(ps[size_t(i)])) w.Set(i, randomValue(ps[size_t(i)]));
        // oscillator A sounds; octaves / semitones stay near home
        w.Set(WtParams::kOscA + WtParams::kLevel, ParamFromNorm(ps[WtParams::kOscA + WtParams::kLevel], rnd(.6f, 1)));
        for (int o : {WtParams::kOscA, WtParams::kOscB}) {
            w.Set(o + WtParams::kOctave, float(rndi(-1, 1)));
            w.Set(o + WtParams::kSemi, rnd() < .7f ? 0.f : float(rndi(-7, 7)));
            w.Set(o + WtParams::kUnison, float(rndi(1, 5)));
        }
        std::vector<WavetableInfo> tables = WavetableList(State().root);
        if (!tables.empty())
            for (std::string& t : w.table) t = tables[size_t(rndi(0, int(tables.size()) - 1))].id;
        MakeWavetableSynth(ch);
    } else if (kind == "wavetable2") { // another sound; the volume, velocity, bend range and porta stay
        using P = Wt2Params;
        P& w = eng.wt2[ch];
        const auto& ps = P::Params();
        for (int i = 0; i < P::kCount; ++i)
            if (!keepOnRandom(ps[size_t(i)]) && (i < P::kVolume || i >= P::kOscC)) w.Set(i, randomValue(ps[size_t(i)]));
        w.Set(P::kOscA + P::kLevel, ParamFromNorm(ps[P::kOscA + P::kLevel], rnd(.6f, 1)));
        w.Set(P::kOscC + P::kLevel, rnd() < .6f ? 0.f : rnd(20, 70));
        for (int k = 0; k < 3; ++k) { // the mod osc now and then
            w.Set(P::kRingA + 2 * k, rnd() < .8f ? 0.f : rnd(10, 60));
            w.Set(P::kPhaseModA + 2 * k, rnd() < .8f ? 0.f : rnd(5, 40));
        }
        for (int o : {P::kOscA, P::kOscB, P::kOscC}) {
            w.Set(o + P::kOctave, float(rndi(2, 4)));
            w.Set(o + P::kSemi, rnd() < .7f ? 0.f : float(rndi(-7, 7)));
            w.Set(o + P::kFine, rnd(-15, 15));
            w.Set(o + P::kPan, rnd() < .7f ? 0.f : rnd(-40, 40));
            w.Set(o + P::kUnison, float(rndi(0, 4)));
            if (rnd() < .4f) w.Set(o + P::kWarp, 0);
        }
        w.Set(P::kSubLevel, rnd() < .6f ? 0.f : rnd(20, 70));
        w.Set(P::kNoiseLevel, rnd() < .7f ? 0.f : rnd(5, 30));
        w.Set(P::kF1Cutoff, ParamFromNorm(ps[P::kF1Cutoff], rnd(.45f, 1)));
        if (rnd() < .6f) w.Set(P::kF2Type, P::FOff);
        w.Set(P::kAAtt, ParamFromNorm(ps[P::kAAtt], rnd(0, .5f)));
        w.Set(P::kASus, rnd(40, 100));
        for (int k = 0; k < P::kSlots; ++k) { // about half the slots in use, moderate amounts
            if (rnd() < .5f) { w.Set(P::Slot(k, 0), P::SrcOff); continue; }
            w.Set(P::Slot(k, 2), rnd(-40, 40));
        }
        std::vector<WavetableInfo> tables = WavetableList(State().root);
        if (!tables.empty())
            for (std::string& t : w.table) t = rnd() < .1f ? DefaultDrawnTableId() : tables[size_t(rndi(0, int(tables.size()) - 1))].id;
        MakeWt2Synth(ch);
    } else if (kind == "squee") { // another program: waves, pitches, filter, envelopes, LFOs; the voice settings and volume stay
        using P = SqueeParams;
        P& q = eng.squee[ch];
        for (int o = 0; o < 3; ++o) {
            const int b = P::Osc(o);
            q.Set(b + P::kWave, float(rnd() < .7f ? rndi(0, 31) : rndi(32, P::kWaves - 1)));
            q.Set(b + P::kOct, float(rnd() < .6f ? 3 : rndi(2, 4)));
            q.Set(b + P::kSemi, rnd() < .75f ? 0.f : float(rndi(0, 11)));
            q.Set(b + P::kFine, rnd() < .5f ? 0.f : float(rndi(0, 8)));
            q.Set(b + P::kLevel, o == 0 ? float(rndi(50, 63)) : rnd() < .35f ? 0.f : float(rndi(35, 63)));
            q.Set(b + P::kOn, o == 0 || q.Get(b + P::kLevel) > 0 ? 1.f : 0.f);
            q.Set(b + P::kPSrc1, rnd() < .5f ? float(P::kSrcOff) : float(rndi(0, 2))); // an LFO now and then
            q.Set(b + P::kPAmt1, rnd(0, 6));
            q.Set(b + P::kPSrc2, float(P::kSrcOff));
            q.Set(b + P::kASrc1, rnd() < .75f ? float(P::kSrcOff) : float(rndi(0, 6)));
            q.Set(b + P::kAAmt1, rnd(-40, 40));
            q.Set(b + P::kASrc2, float(P::kSrcOff));
        }
        q.Set(P::kSync, rnd() < .15f ? 1.f : 0.f);
        q.Set(P::kAM, rnd() < .1f ? 1.f : 0.f);
        q.Set(P::kCutoff, rnd(20, 100));
        q.Set(P::kRes, rnd() < .5f ? rnd(0, 8) : rnd(8, 26));
        q.Set(P::kKeyTrack, rnd(20, 63));
        q.Set(P::kFSrc1, float(rndi(4, 6))); // env 1..3
        q.Set(P::kFAmt1, rnd(-10, 63));
        q.Set(P::kFSrc2, rnd() < .7f ? float(P::kSrcOff) : float(rndi(0, 2)));
        q.Set(P::kFAmt2, rnd(-20, 20));
        for (int e = 0; e < 4; ++e) {
            const int b = P::Env(e);
            q.Set(b + P::kL1, e == 3 ? 63.f : rnd(-20, 63));
            q.Set(b + P::kL2, rnd(e == 3 ? 20 : -40, 63));
            q.Set(b + P::kL3, rnd(e == 3 ? 0 : -40, e == 3 ? 63 : 40));
            q.Set(b + P::kT1, rnd() < .6f ? 0.f : rnd(0, 40));
            q.Set(b + P::kT2, rnd(10, 45));
            q.Set(b + P::kT3, rnd(10, 50));
            q.Set(b + P::kT4, rnd(10, 45));
            q.Set(b + P::kVelLevel, rnd() < .5f ? 0.f : rnd(5, 40));
        }
        for (int l = 0; l < 3; ++l) {
            const int b = P::Lfo(l);
            q.Set(b + P::kLWave, float(rndi(0, 3)));
            q.Set(b + P::kLFreq, rnd(10, 45));
            q.Set(b + P::kLL1, rnd() < .6f ? 0.f : rnd(0, 30));
            q.Set(b + P::kLL2, rnd() < .5f ? 0.f : rnd(0, 40));
            q.Set(b + P::kLDelay, rnd() < .6f ? 0.f : rnd(0, 40));
            q.Set(b + P::kLMod, rnd() < .5f ? float(P::kSrcOff) : 11.f); // the wheel
        }
        q.Set(P::kCycle, 0);
        q.patchName = "RANDOM";
    } else if (kind == "fm") {
        DexedParams& d = eng.dexed[ch];
        const uint8_t ops = d.voice[155];
        randomDx7(d.voice);
        d.voice[155] = ops ? ops : 0x3f;
        d.name = "RANDOM";
        eng.SendDexedVoice(ch);
    }
    if (std::string* name = PresetNameOf(ch)) *name = "RANDOM";
    State().touch();
}

void ResetInstrument(int ch)
{
    Engine& eng = Audio();
    const std::string kind = InstrumentKind(ch);
    if (kind == "mono") eng.mono[ch].Reset();
    else if (kind == "string") eng.strings[ch].Reset();
    else if (kind == "guitar") eng.guitar[ch].Reset();
    else if (kind == "pad") eng.pad[ch].Reset();
    else if (kind == "one") eng.one[ch].Reset();
    else if (kind == "acid") eng.acid[ch].Reset();
    else if (kind == "oldtimer") eng.old[ch].Reset();
    else if (kind == "noise") eng.ngen[ch].Reset();
    else if (kind == "chip") eng.chip[ch].Reset();
    else if (kind == "additive") eng.additive[ch].Reset();
    else if (kind == "spectral") eng.spectral[ch].Reset();
    else if (kind == "granular") eng.gran[ch].Reset(); // (the sample stays)
    else if (kind == "drumsynth") eng.drum[ch].Reset();
    else if (kind == "hexwave") eng.hex[ch].Reset();
    else if (kind == "wavetable") { eng.wt[ch].Reset(); MakeWavetableSynth(ch); }
    else if (kind == "wavetable2") { eng.wt2[ch].Reset(); MakeWt2Synth(ch); }
    else if (kind == "squee") eng.squee[ch].Reset();
    else if (kind == "fm") { eng.dexed[ch].Reset(); eng.SendDexedVoice(ch); }
    if (std::string* name = PresetNameOf(ch)) *name = "INIT";
    State().touch();
}

bool SaveEffectPreset(const Effect& fx, const std::string& path, std::string& error)
{
    std::ostringstream o;
    o << "kind=effect\ntype=" << fx.TypeId() << "\n" << paramLines(fx.Params(), [&](int i) { return fx.Get(i); });
    if (fx.UsesFile() && !fx.FilePath().empty()) o << "file=" << fx.FilePath() << "\n";
    if (const std::string d = fx.Data(); !d.empty()) o << "data=" << d << "\n";
    return writeFile(path, o.str(), error);
}

std::string EffectPresetType(const std::string& path, std::string& error)
{
    Values v;
    if (!readFile(path, v, error)) return {};
    if (v["kind"] != "effect" || v["type"].empty()) { error = fs::path(path).filename().string() + " is not an effect preset"; return {}; }
    return v["type"];
}

bool ApplyEffectPreset(Effect& fx, const std::string& path, std::string& error)
{
    Values v;
    if (!readFile(path, v, error)) return false;
    if (v["kind"] != "effect" || v["type"] != fx.TypeId()) {
        error = fs::path(path).stem().string() + " is a preset for another effect";
        return false;
    }
    // defaults first (a preset from before a newer parameter leaves it at its default)
    for (size_t i = 0; i < fx.Params().size(); ++i) {
        const auto k = fx.Params()[i].kind;
        if (k != ParamInfo::Kind::Hidden && k != ParamInfo::Kind::SidechainRef && k != ParamInfo::Kind::ChannelRef) fx.Set(int(i), fx.Params()[i].def);
    }
    applyParams(fx.Params(), v, [&](int i, float x) { fx.Set(i, x); });
    if (fx.UsesFile() && !v["file"].empty()) fx.SetFilePath(v["file"]);
    fx.SetData(v["data"]); // (none in the preset: empty)
    State().touch();
    return true;
}

/* ------------------------------------------------------------ MIDI */

bool ReadMidiNotes(const std::string& path, std::vector<MidiNote>& out, std::string& error)
{
    out.clear();
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "can not read " + path; return false; }
    const std::vector<uint8_t> d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto u32 = [&](size_t i) { return uint32_t(d[i]) << 24 | uint32_t(d[i + 1]) << 16 | uint32_t(d[i + 2]) << 8 | d[i + 3]; };
    auto u16 = [&](size_t i) { return unsigned(d[i]) << 8 | d[i + 1]; };
    if (d.size() < 14 || std::string(d.begin(), d.begin() + 4) != "MThd") { error = fs::path(path).filename().string() + " is not a MIDI file"; return false; }
    const size_t hlen = u32(4);
    const unsigned tracks = u16(10);
    int division = int(u16(12));
    if (division & 0x8000) division = 480; // SMPTE time: no beats in the file; read as 480 ticks a beat
    if (division <= 0) division = 480;

    struct Raw { uint64_t on, off; int key, vel; };
    std::vector<Raw> notes;
    size_t pos = 8 + hlen;
    for (unsigned t = 0; t < tracks && pos + 8 <= d.size(); ++t) {
        const bool isTrack = std::string(d.begin() + long(pos), d.begin() + long(pos) + 4) == "MTrk";
        const size_t len = u32(pos + 4), end = std::min(d.size(), pos + 8 + len);
        size_t i = pos + 8;
        pos = end;
        if (!isTrack) { --t; continue; } // an unknown chunk
        uint64_t tick = 0;
        uint8_t status = 0;
        std::map<int, std::vector<std::pair<uint64_t, int>>> open; // (channel << 8 | key) -> starts (tick, velocity)
        auto vlq = [&]() { uint32_t v = 0; for (int k = 0; k < 4 && i < end; ++k) { const uint8_t b = d[i++]; v = v << 7 | (b & 0x7f); if (!(b & 0x80)) break; } return v; };
        auto close = [&](int ck) {
            auto& s = open[ck];
            if (s.empty()) return;
            notes.push_back({s.front().first, tick, ck & 0xff, s.front().second});
            s.erase(s.begin());
        };
        while (i < end) {
            tick += vlq();
            if (i >= end) break;
            uint8_t b = d[i];
            if (b == 0xff) { // meta
                i += 2;
                const uint32_t l = vlq();
                i += l;
                continue;
            }
            if (b == 0xf0 || b == 0xf7) { ++i; i += vlq(); continue; } // sysex
            if (b & 0x80) { status = b; ++i; } // else running status
            if (!status) break;
            const int type = status & 0xf0, chn = status & 0x0f;
            const int n = type == 0xc0 || type == 0xd0 ? 1 : 2;
            if (i + size_t(n) > end) break;
            const int a = d[i], v = n == 2 ? d[i + 1] : 0;
            i += size_t(n);
            if (type == 0x90 && v > 0) open[chn << 8 | a].push_back({tick, v});
            else if (type == 0x80 || (type == 0x90 && v == 0)) close(chn << 8 | a);
        }
        for (auto& [ck, s] : open) // notes never released: end with the track
            while (!s.empty()) close(ck);
    }
    if (notes.empty()) { error = fs::path(path).filename().string() + " has no notes"; return false; }
    std::sort(notes.begin(), notes.end(), [](const Raw& a, const Raw& b) { return a.on != b.on ? a.on < b.on : a.key < b.key; });

    for (const Raw& r : notes)
        out.push_back({double(r.on) / division, std::max(double(r.off - r.on) / division, 1.0 / 64), std::clamp(r.key, 0, 127), std::clamp(r.vel, 1, 127)});
    return true;
}

bool ImportMidi(Song& song, int patternId, const std::string& path, std::string& error, double at)
{
    Pattern* pat = song.findPattern(patternId);
    if (!pat) { error = "no pattern"; return false; }
    std::vector<MidiNote> notes;
    if (!ReadMidiNotes(path, notes, error)) return false;
    const bool insert = at >= 0; // added where it was dropped (the pattern's notes stay)
    if (!insert) pat->notes.clear();
    const double ofs = insert ? at : 0;
    double last = 0;
    for (const MidiNote& r : notes) {
        Note n;
        n.id = song.newId();
        n.key = r.key;
        n.start = ofs + r.start;
        n.length = r.length;
        n.velocity = r.vel;
        last = std::max(last, n.start + n.length);
        pat->notes.push_back(n);
    }
    const double bars = std::max(4.0, std::ceil(last / 4 - 1e-6) * 4); // whole bars
    pat->length = insert ? std::max(pat->length, bars) : bars;
    if (!insert && (pat->name.empty() || pat->name.rfind("Pattern", 0) == 0)) pat->name = fs::path(path).stem().string();
    State().touch();
    return true;
}

bool ExportMidi(const Song& song, int patternId, const std::string& path, std::string& error)
{
    const Pattern* pat = nullptr;
    for (const Pattern& p : song.patterns)
        if (p.id == patternId) pat = &p;
    if (!pat) { error = "no pattern"; return false; }
    if (pat->notes.empty()) { error = "the pattern has no notes"; return false; }
    constexpr int kTicks = 480;
    const int chn = pat->channel & 15;
    struct Ev { uint64_t tick; int order; uint8_t a, b, c; }; // order: note offs before ons at the same tick
    std::vector<Ev> ev;
    for (const Note& n : pat->notes) {
        const uint64_t on = uint64_t(std::llround(std::max(0.0, n.start) * kTicks));
        const uint64_t off = std::max(on + 1, uint64_t(std::llround(std::max(0.0, n.start + n.length) * kTicks)));
        ev.push_back({on, 1, uint8_t(0x90 | chn), uint8_t(std::clamp(n.key, 0, 127)), uint8_t(std::clamp(n.velocity, 1, 127))});
        ev.push_back({off, 0, uint8_t(0x80 | chn), uint8_t(std::clamp(n.key, 0, 127)), 0});
    }
    std::stable_sort(ev.begin(), ev.end(), [](const Ev& x, const Ev& y) { return x.tick != y.tick ? x.tick < y.tick : x.order < y.order; });
    std::vector<uint8_t> trk;
    auto vlq = [&](uint32_t v) {
        uint8_t b[5];
        int n = 0;
        b[n++] = v & 0x7f;
        while (v >>= 7) b[n++] = uint8_t(0x80 | (v & 0x7f));
        while (n) trk.push_back(b[--n]);
    };
    const std::string name = pat->name.empty() ? "Pattern" : pat->name.substr(0, 127);
    vlq(0); trk.insert(trk.end(), {0xff, 0x03, uint8_t(name.size())}); trk.insert(trk.end(), name.begin(), name.end()); // track name
    const uint32_t usq = uint32_t(std::llround(60e6 / std::max(1.0, song.bpm))); // tempo: microseconds a beat
    vlq(0); trk.insert(trk.end(), {0xff, 0x51, 0x03, uint8_t(usq >> 16), uint8_t(usq >> 8), uint8_t(usq)});
    vlq(0); trk.insert(trk.end(), {0xff, 0x58, 0x04, 4, 2, 24, 8}); // 4/4
    uint64_t now = 0;
    for (const Ev& e : ev) {
        vlq(uint32_t(e.tick - now));
        now = e.tick;
        trk.insert(trk.end(), {e.a, e.b, e.c});
    }
    const uint64_t end = std::max(now, uint64_t(std::llround(pat->length * kTicks))); // the file lasts the pattern
    vlq(uint32_t(end - now));
    trk.insert(trk.end(), {0xff, 0x2f, 0x00});
    std::ofstream out(path, std::ios::binary);
    if (!out) { error = "can not write " + path; return false; }
    auto be = [&](uint32_t v, int bytes) { for (int k = bytes - 1; k >= 0; --k) out.put(char((v >> (8 * k)) & 255)); };
    out.write("MThd", 4); be(6, 4); be(0, 2); be(1, 2); be(kTicks, 2);
    out.write("MTrk", 4); be(uint32_t(trk.size()), 4);
    out.write(reinterpret_cast<const char*>(trk.data()), std::streamsize(trk.size()));
    if (!out) { error = "can not write " + path; return false; }
    return true;
}

} // namespace daw
