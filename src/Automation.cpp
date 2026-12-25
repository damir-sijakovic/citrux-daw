#include "Automation.h"
#include "AppState.h"
#include "audio/ModFx.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace daw {

namespace {

std::vector<std::string> split(const std::string& s)
{
    std::vector<std::string> out;
    std::stringstream ss(s);
    for (std::string x; std::getline(ss, x, ':');) out.push_back(x);
    return out;
}

int parseChain(const std::string& t) // "3" -> 2, "0" -> master, "b1" -> bus 0; -2 = bad
{
    if (t.empty()) return -2;
    if (t[0] == 'b') {
        const int b = std::atoi(t.c_str() + 1) - 1;
        return b >= 0 && b < kMaxBuses ? kBusFx + b : -2;
    }
    const int n = std::atoi(t.c_str());
    if (n == 0 && t == "0") return kMasterFx;
    return n >= 1 && n <= kChannels ? n - 1 : -2;
}

std::string chainName(int chain)
{
    char b[24];
    if (chain == kMasterFx) return "Master";
    if (chain >= kBusFx) { std::snprintf(b, sizeof b, "Bus %d", chain - kBusFx + 1); return b; }
    std::snprintf(b, sizeof b, "CH %02d", chain + 1);
    return b;
}

const ParamInfo kVolume{"Volume", ParamInfo::Kind::Linear, 0, 1, 0, ""};
const ParamInfo kPan{"Pan", ParamInfo::Kind::Linear, 0, 1, .5f, ""};
const ParamInfo kSend{"Send", ParamInfo::Kind::Linear, 0, 1, 0, ""};

struct Inst {
    const char* token;
    const char* name;
    SeqLane::Kind kind;
    const std::vector<ParamInfo>& (*params)();
};
const std::vector<ParamInfo>& monoP() { return MonoParams::Params(); }
const std::vector<ParamInfo>& wtP() { return WtParams::Params(); }
const std::vector<ParamInfo>& hexP() { return HexParams::Params(); }
const std::vector<ParamInfo>& fmP() { return DexedParams::Params(); }
const std::vector<ParamInfo>& sfP() { return SfParams::Params(); }
const std::vector<ParamInfo>& slP() { return SlicerParams::Params(); }
const std::vector<ParamInfo>& drP() { return DrumPadParams::Flat(); }
const std::vector<ParamInfo>& stP() { return StringParams::Params(); }
const std::vector<ParamInfo>& acP() { return AcidParams::Params(); }
const std::vector<ParamInfo>& olP() { return OldParams::Params(); }
const std::vector<ParamInfo>& ngP() { return NoiseGenParams::Params(); }
const std::vector<ParamInfo>& chP() { return ChipParams::Params(); }
const std::vector<ParamInfo>& vcP() { return VocalParams::Params(); }
const std::vector<ParamInfo>& grP() { return GranularParams::Params(); }
const std::vector<ParamInfo>& adP() { return AdditiveParams::Params(); }
const std::vector<ParamInfo>& spP() { return SpectralParams::Params(); }
const std::vector<ParamInfo>& gtP() { return GuitarParams::Params(); }
const std::vector<ParamInfo>& pdP() { return PadParams::Params(); }
const std::vector<ParamInfo>& onP() { return OneParams::Params(); }
const std::vector<ParamInfo>& w2P() { return Wt2Params::Params(); }
const std::vector<ParamInfo>& sqP() { return SqueeParams::Params(); }
const Inst kInst[] = {
    {"mono", "Mono", SeqLane::Mono, &monoP}, {"wt", "Wavetable", SeqLane::Wavetable, &wtP}, {"hex", "HexWave", SeqLane::Hex, &hexP},
    {"fm", "FM", SeqLane::Fm, &fmP},         {"sfenv", "SoundFont", SeqLane::SfEnv, &sfP},  {"slicer", "Slicer", SeqLane::Slicer, &slP},
    {"drums", "Drum Synth", SeqLane::Drums, &drP},
    {"string", "String", SeqLane::String, &stP},
    {"acid", "Acid", SeqLane::Acid, &acP},
    {"oldtimer", "Oldtimer", SeqLane::Oldtimer, &olP},
    {"noise", "Noise Generator", SeqLane::NoiseGen, &ngP},
    {"chip", "Chip", SeqLane::Chip, &chP},
    {"vocal", "Vocal", SeqLane::Vocal, &vcP},
    {"granular", "Granular", SeqLane::Granular, &grP},
    {"additive", "Additive", SeqLane::Additive, &adP},
    {"spectral", "Spectral", SeqLane::Spectral, &spP},
    {"guitar", "Guitar", SeqLane::Guitar, &gtP},
    {"pad", "Pad", SeqLane::Pad, &pdP},
    {"one", "One", SeqLane::One, &onP},
    {"wt2", "Wavetable 2", SeqLane::Wt2, &w2P},
    {"squee", "Squee", SeqLane::Squee, &sqP},
};
const Inst* inst(const std::string& token)
{
    for (const Inst& i : kInst)
        if (token == i.token) return &i;
    return nullptr;
}
bool automatable(const ParamInfo& p) { return p.kind != ParamInfo::Kind::Hidden && p.kind != ParamInfo::Kind::SidechainRef && p.kind != ParamInfo::Kind::ChannelRef && !p.inView; }

} // namespace

bool IsAutomated(const std::string& target)
{
    for (const AutoLane& l : State().song.automation)
        if (l.target == target) return true;
    return false;
}

std::string AutoChainToken(int chain)
{
    if (chain == kMasterFx) return "0";
    if (chain >= kBusFx) return "b" + std::to_string(chain - kBusFx + 1);
    return std::to_string(chain + 1);
}

bool ResolveAutoTarget(const std::string& target, SeqLane& out)
{
    const auto t = split(target);
    if (t.size() < 2) return false;
    out = {};
    if (t[0] == "vol" || t[0] == "pan") {
        const int c = parseChain(t[1]);
        if (c == -2) return false;
        out.kind = t[0] == "vol" ? SeqLane::Volume : SeqLane::Pan;
        out.ch = c == kMasterFx ? -1 : c;
        return !(out.kind == SeqLane::Pan && c == kMasterFx);
    }
    if (t[0] == "send" && t.size() == 3) {
        out.kind = SeqLane::Send;
        out.ch = parseChain(t[1]);
        out.index = std::atoi(t[2].c_str()) - 1;
        return out.ch >= 0 && out.ch < kChannels && out.index >= 0 && out.index < kMaxBuses;
    }
    if (t[0] == "fx" && t.size() == 5) {
        out.kind = SeqLane::Fx;
        out.ch = parseChain(t[1]);
        out.index = std::atoi(t[2].c_str()) - 1;
        out.fxType = t[3];
        out.param = std::atoi(t[4].c_str());
        return out.ch >= 0 && out.index >= 0;
    }
    if (const Inst* i = inst(t[0]); i && t.size() == 3) {
        out.kind = i->kind;
        out.ch = parseChain(t[1]);
        out.param = std::atoi(t[2].c_str());
        return out.ch >= 0 && out.ch < kChannels && out.param >= 0 && out.param < int(i->params().size());
    }
    return false;
}

AutoTarget DescribeAutoTarget(const std::string& target)
{
    AutoTarget d;
    SeqLane l;
    if (!ResolveAutoTarget(target, l)) return d;
    Engine& eng = Audio();
    const auto t = split(target);
    const int chain = l.kind == SeqLane::Volume || l.kind == SeqLane::Pan ? (l.ch == -1 ? kMasterFx : l.ch) : l.ch;
    std::string who = chainName(chain);
    if (chain >= 0 && chain < kChannels) who += " " + eng.ChannelName(chain);
    switch (l.kind) {
    case SeqLane::Volume: d.info = kVolume; d.label = who + " · Volume"; break;
    case SeqLane::Pan: d.info = kPan; d.label = who + " · Pan"; break;
    case SeqLane::Send: d.info = kSend; d.label = who + " · Send " + std::to_string(l.index + 1); break;
    case SeqLane::Fx: {
        const Effect* fx = eng.Fx(l.ch, l.index);
        if (!fx || l.fxType != fx->TypeId() || l.param >= int(fx->Params().size())) {
            d.label = who + " · effect " + std::to_string(l.index + 1) + " (" + l.fxType + ") missing";
            return d; // not valid: the chain changed
        }
        d.info = fx->Params()[size_t(l.param)];
        d.label = who + " · " + std::to_string(l.index + 1) + ". " + fx->DisplayName() + " · " + d.info.name;
        break;
    }
    default: {
        const Inst* i = inst(t[0]);
        d.info = i->params()[size_t(l.param)];
        d.label = who + " · " + d.info.name; // the channel name says which instrument
    }
    }
    d.valid = true;
    return d;
}

float AutoTargetValue(const std::string& target)
{
    SeqLane l;
    if (!ResolveAutoTarget(target, l)) return 0;
    Engine& eng = Audio();
    auto stripOf = [&](int c) -> const Strip* {
        if (c == -1) return &eng.master;
        if (c >= kBusFx) return &eng.bus[c - kBusFx];
        return &eng.strip[c];
    };
    switch (l.kind) {
    case SeqLane::Volume: return GainToFader(stripOf(l.ch)->gain.load());
    case SeqLane::Pan: return (stripOf(l.ch)->pan.load() + 1) / 2;
    case SeqLane::Send: return eng.strip[l.ch].send[l.index].load();
    case SeqLane::Fx: {
        const Effect* fx = eng.Fx(l.ch, l.index);
        return fx && fx->TypeId() == l.fxType ? ParamToNorm(fx->Params()[size_t(l.param)], fx->Get(l.param)) : 0;
    }
    case SeqLane::Mono: return ParamToNorm(MonoParams::Params()[size_t(l.param)], eng.mono[l.ch].Get(l.param));
    case SeqLane::Wavetable: return ParamToNorm(WtParams::Params()[size_t(l.param)], eng.wt[l.ch].Get(l.param));
    case SeqLane::Hex: return ParamToNorm(HexParams::Params()[size_t(l.param)], eng.hex[l.ch].Get(l.param));
    case SeqLane::Fm: return ParamToNorm(DexedParams::Params()[size_t(l.param)], eng.dexed[l.ch].Get(l.param));
    case SeqLane::SfEnv: return ParamToNorm(SfParams::Params()[size_t(l.param)], eng.sf[l.ch].Get(l.param));
    case SeqLane::Slicer: return ParamToNorm(SlicerParams::Params()[size_t(l.param)], eng.slicer[l.ch].Get(l.param));
    case SeqLane::String: return ParamToNorm(StringParams::Params()[size_t(l.param)], eng.strings[l.ch].Get(l.param));
    case SeqLane::Acid: return ParamToNorm(AcidParams::Params()[size_t(l.param)], eng.acid[l.ch].Get(l.param));
    case SeqLane::Oldtimer: return ParamToNorm(OldParams::Params()[size_t(l.param)], eng.old[l.ch].Get(l.param));
    case SeqLane::NoiseGen: return ParamToNorm(NoiseGenParams::Params()[size_t(l.param)], eng.ngen[l.ch].Get(l.param));
    case SeqLane::Chip: return ParamToNorm(ChipParams::Params()[size_t(l.param)], eng.chip[l.ch].Get(l.param));
    case SeqLane::Vocal: return ParamToNorm(VocalParams::Params()[size_t(l.param)], eng.vocal[l.ch].Get(l.param));
    case SeqLane::Granular: return ParamToNorm(GranularParams::Params()[size_t(l.param)], eng.gran[l.ch].Get(l.param));
    case SeqLane::Additive: return ParamToNorm(AdditiveParams::Params()[size_t(l.param)], eng.additive[l.ch].Get(l.param));
    case SeqLane::Spectral: return ParamToNorm(SpectralParams::Params()[size_t(l.param)], eng.spectral[l.ch].Get(l.param));
    case SeqLane::Guitar: return ParamToNorm(GuitarParams::Params()[size_t(l.param)], eng.guitar[l.ch].Get(l.param));
    case SeqLane::Pad: return ParamToNorm(PadParams::Params()[size_t(l.param)], eng.pad[l.ch].Get(l.param));
    case SeqLane::One: return ParamToNorm(OneParams::Params()[size_t(l.param)], eng.one[l.ch].Get(l.param));
    case SeqLane::Wt2: return ParamToNorm(Wt2Params::Params()[size_t(l.param)], eng.wt2[l.ch].Get(l.param));
    case SeqLane::Squee: return ParamToNorm(SqueeParams::Params()[size_t(l.param)], eng.squee[l.ch].Get(l.param));
    case SeqLane::Drums:
        return ParamToNorm(DrumPadParams::Params()[size_t(l.param % DrumPadParams::kCount)], eng.drum[l.ch].Get(l.param / DrumPadParams::kCount, l.param % DrumPadParams::kCount));
    }
    return 0;
}

std::string FormatAutoValue(const std::string& target, float norm)
{
    SeqLane l;
    if (!ResolveAutoTarget(target, l)) return "-";
    char b[32];
    if (l.kind == SeqLane::Volume) {
        const float db = GainToDb(FaderToGain(norm));
        if (db < -90) return "-inf dB";
        std::snprintf(b, sizeof b, "%+.1f dB", db);
        return b;
    }
    if (l.kind == SeqLane::Pan) {
        const int p = int(std::lround((norm * 2 - 1) * 100));
        if (p == 0) return "C";
        std::snprintf(b, sizeof b, "%c%d", p < 0 ? 'L' : 'R', std::abs(p));
        return b;
    }
    if (l.kind == SeqLane::Send) { std::snprintf(b, sizeof b, "%.0f %%", norm * 100); return b; }
    const AutoTarget d = DescribeAutoTarget(target);
    return d.valid ? FormatParam(d.info, ParamFromNorm(d.info, norm)) : "-";
}

bool AutoValueFromUnits(const std::string& target, double units, float& norm)
{
    SeqLane l;
    if (!ResolveAutoTarget(target, l)) return false;
    if (l.kind == SeqLane::Volume) norm = GainToFader(float(std::pow(10.0, units / 20)));                     // dB
    else if (l.kind == SeqLane::Pan) norm = float(std::clamp(units, -1.0, 1.0) + 1) / 2;                       // -1..1
    else if (l.kind == SeqLane::Send) norm = float(std::clamp(units, 0.0, 100.0) / 100);                      // %
    else {
        const AutoTarget d = DescribeAutoTarget(target);
        if (!d.valid) return false;
        norm = ParamToNorm(d.info, float(std::clamp(units, double(d.info.min), double(d.info.max))));
    }
    norm = std::clamp(norm, 0.f, 1.f);
    return true;
}

std::vector<std::pair<std::string, std::string>> AutoTargetsFor(int chain)
{
    Engine& eng = Audio();
    std::vector<std::pair<std::string, std::string>> out;
    const std::string ct = AutoChainToken(chain);
    out.push_back({"vol:" + ct, "Volume"});
    if (chain != kMasterFx) out.push_back({"pan:" + ct, "Pan"});
    if (chain >= 0 && chain < kChannels) {
        for (int b = 0; b < eng.Buses(); ++b) out.push_back({"send:" + ct + ":" + std::to_string(b + 1), "Send " + std::to_string(b + 1)});
        const char* tok = eng.IsMono(chain) ? "mono" : eng.IsWavetable(chain) ? "wt" : eng.IsHexSynth(chain) ? "hex" : eng.IsDexed(chain) ? "fm"
                          : eng.IsSlicer(chain) ? "slicer" : eng.IsDrumSynth(chain) ? "drums" : eng.IsString(chain) ? "string" : eng.IsAcid(chain) ? "acid" : eng.IsOldtimer(chain) ? "oldtimer" : eng.IsNoiseGen(chain) ? "noise" : eng.IsChip(chain) ? "chip" : eng.IsVocal(chain) ? "vocal" : eng.IsGranular(chain) ? "granular" : eng.IsAdditive(chain) ? "additive" : eng.IsSpectral(chain) ? "spectral" : eng.IsGuitar(chain) ? "guitar" : eng.IsPad(chain) ? "pad" : eng.IsOne(chain) ? "one" : eng.IsWt2(chain) ? "wt2" : eng.IsSquee(chain) ? "squee" : eng.HasSoundFont(chain) && !eng.IsSampler(chain) ? "sfenv" : nullptr;
        if (const Inst* i = tok ? inst(tok) : nullptr) {
            const auto& ps = i->params();
            for (size_t p = 0; p < ps.size(); ++p) {
                if (!automatable(ps[p])) continue;
                if (i->kind == SeqLane::Slicer && (p == SlicerParams::kSliceMode || p == SlicerParams::kSensitivity || p == SlicerParams::kBeats)) continue; // re-slicing
                if (i->kind == SeqLane::Fm && p == DexedParams::kEngine) continue;
                if (i->kind == SeqLane::String && (p == StringParams::kBody || p == StringParams::kNorm || p == StringParams::kGate)) continue; // switches
                if (i->kind == SeqLane::One && !OneParams::Automatable(int(p))) continue; // routing, polyphony
                if (i->kind == SeqLane::Pad && PadParams::IsSound(int(p))) continue; // the sound: a change rebuilds the loops
                if (i->kind == SeqLane::Guitar && (p == GuitarParams::kMode || p == GuitarParams::kBody || p == GuitarParams::kChordSet)) continue; // switches
                if (i->kind == SeqLane::Drums && (!DrumPadParams::Automatable(int(p)) // pads that play (a key)
                                                  || DrumPadParams::KeyOf(eng.drum[chain].Get(int(p) / DrumPadParams::kCount, DrumPadParams::kKey)) < 0))
                    continue;
                out.push_back({std::string(tok) + ":" + ct + ":" + std::to_string(p), std::string(i->name) + " · " + ps[p].name});
            }
        }
    }
    for (int n = 0; n < eng.FxCount(chain); ++n) {
        const Effect* fx = eng.Fx(chain, n);
        if (fx->IsNoteFx()) continue;
        const auto& ps = fx->Params();
        for (size_t p = 0; p < ps.size(); ++p)
            if (automatable(ps[p]))
                out.push_back({"fx:" + ct + ":" + std::to_string(n + 1) + ":" + fx->TypeId() + ":" + std::to_string(p),
                               std::to_string(n + 1) + ". " + fx->DisplayName() + " · " + ps[p].name});
    }
    return out;
}

} // namespace daw

namespace daw {

namespace {
const char* tokenOfKind(SeqLane::Kind k)
{
    for (const Inst& i : kInst)
        if (i.kind == k) return i.token;
    return nullptr;
}
} // namespace

std::string ModTargetOf(int chain, int modIndex)
{
    Engine& eng = Audio();
    const Effect* m = eng.Fx(chain, modIndex);
    if (!m || !m->IsModFx()) return "";
    const int kind = int(m->Get(ModFx::kTKind)) - 1;
    if (kind < 0) return "";
    const std::string ct = AutoChainToken(chain);
    const int param = int(m->Get(ModFx::kTParam));
    if (kind == SeqLane::Fx) {
        const int idx = int(m->Get(ModFx::kTIndex));
        const Effect* t = eng.Fx(chain, idx);
        if (!t || t->IsModFx() || FxTypeHash(t->TypeId()) != uint32_t(m->Get(ModFx::kTHash))) return ""; // the chain changed
        return "fx:" + ct + ":" + std::to_string(idx + 1) + ":" + t->TypeId() + ":" + std::to_string(param);
    }
    const char* tok = tokenOfKind(SeqLane::Kind(kind));
    return tok ? std::string(tok) + ":" + ct + ":" + std::to_string(param) : "";
}

bool IsModulated(const std::string& target)
{
    SeqLane l;
    if (target.empty() || !ResolveAutoTarget(target, l)) return false;
    const int chain = l.ch;
    if (chain < 0 || chain >= kChannels) return false;
    for (int i = 0; i < Audio().ModFxCount(chain); ++i)
        if (ModTargetOf(chain, i) == target) return true;
    return false;
}

int ModTargetType(int chain, const std::string& target)
{
    SeqLane l;
    if (!ResolveAutoTarget(target, l) || l.kind != SeqLane::Fx) return 0;
    const Effect* fx = Audio().Fx(chain, l.index);
    return fx && fx->IsNoteFx() ? 1 : 2;
}

std::vector<std::pair<std::string, std::string>> ModTargetsFor(int chain, int type, const std::string& keep)
{
    std::vector<std::pair<std::string, std::string>> out;
    if (chain < 0 || chain >= kChannels) return out;
    Engine& eng = Audio();
    const std::string ct = AutoChainToken(chain);
    auto free = [&](const std::string& t) { return t == keep || (!IsAutomated(t) && !IsModulated(t)); };
    if (type == 0) { // the instrument's (as automation lists them)
        for (const auto& [t, label] : AutoTargetsFor(chain))
            if (t.rfind("vol:", 0) != 0 && t.rfind("pan:", 0) != 0 && t.rfind("send:", 0) != 0 && t.rfind("fx:", 0) != 0 && free(t)) {
                const size_t dot = label.find(" · "); // "HexWave · Cutoff": the Type already says Instrument
                out.push_back({t, dot == std::string::npos ? label : label.substr(dot + 4)});
            }
        return out;
    }
    for (int n = 0; n < eng.FxCount(chain); ++n) {
        const Effect* fx = eng.Fx(chain, n);
        if (fx->IsModFx() || fx->IsNoteFx() != (type == 1)) continue;
        const auto& ps = fx->Params();
        for (size_t p = 0; p < ps.size(); ++p) {
            if (!automatable(ps[p])) continue;
            const std::string t = "fx:" + ct + ":" + std::to_string(n + 1) + ":" + fx->TypeId() + ":" + std::to_string(p);
            if (free(t)) out.push_back({t, std::to_string(n + 1) + ". " + fx->DisplayName() + " · " + ps[p].name});
        }
    }
    return out;
}

void SetModTarget(int chain, int modIndex, const std::string& target)
{
    Engine& eng = Audio();
    Effect* m = eng.Fx(chain, modIndex);
    if (!m || !m->IsModFx()) return;
    const std::string old = ModTargetOf(chain, modIndex);
    if (old == target) return;
    m->Set(ModFx::kTKind, 0); // stop moving it first
    if (!old.empty()) { // the old slider back where it was
        SeqLane l;
        if (ResolveAutoTarget(old, l)) {
            const float base = m->Get(ModFx::kTBase) / kModBaseScale;
            const AutoTarget d = DescribeAutoTarget(old);
            if (d.valid) {
                if (l.kind == SeqLane::Fx) { if (Effect* t = eng.Fx(chain, l.index)) t->Set(l.param, ParamFromNorm(d.info, base)); }
                else {
                    // the instrument: through a one-point automation-like set (the engine's own path)
                    eng.SetNormNow(int(l.kind), chain, l.index, l.param, base);
                }
            }
        }
    }
    SeqLane l;
    if (target.empty() || !ResolveAutoTarget(target, l)) { State().touch(); return; }
    m->Set(ModFx::kTBase, AutoTargetValue(target) * kModBaseScale);
    m->Set(ModFx::kTIndex, float(l.kind == SeqLane::Fx ? l.index : 0));
    m->Set(ModFx::kTHash, l.kind == SeqLane::Fx && eng.Fx(chain, l.index) ? float(FxTypeHash(eng.Fx(chain, l.index)->TypeId())) : 0.f);
    m->Set(ModFx::kTParam, float(l.param));
    m->Set(ModFx::kTKind, float(int(l.kind) + 1)); // last: the audio thread starts moving it now
    State().touch();
}

} // namespace daw
