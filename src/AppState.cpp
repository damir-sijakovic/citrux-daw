#include "AppState.h"
#include "Groove.h"
#include <RmlUi/Core/ElementDocument.h>
#include "Automation.h"
#include "audio/Engine.h"
#include "audio/MidiIn.h"
#include "ui/ColorScheme.h"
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
    Midi().selectedChannel = KeyboardChannel();
}

int KeyboardChannel()
{
    const AppState& st = State();
    return !st.kbAuto && ChannelUsed(st.kbChannel) ? st.kbChannel : st.channel;
}

void SetKeyboardTarget(bool autoSwitch, int ch)
{
    AppState& st = State();
    st.kbAuto = autoSwitch;
    st.kbChannel = std::clamp(ch, 0, kChannels - 1);
    Midi().selectedChannel = KeyboardChannel();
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

bool LoadGranularSample(int ch, const std::string& path)
{
    Engine& eng = Audio();
    std::string err;
    auto s = LoadWav(path, err);
    if (!s) { State().notify(err); return false; }
    if (!eng.IsGranular(ch)) { eng.gran[ch].Reset(); eng.SetGranular(ch); }
    eng.SetGranularSample(ch, std::move(s));
    State().touch();
    return true;
}

bool LoadDrumPad(int ch, int pad, const std::string& path)
{
    Engine& eng = Audio();
    if (pad < 0 || pad >= DrumSamplerParams::kPads) return false;
    std::shared_ptr<const SampleData> s;
    if (!path.empty()) {
        std::string err;
        s = LoadWav(path, err);
        if (!s) { State().notify(err); return false; }
    }
    if (!eng.IsDrumSampler(ch)) { eng.dsamp[ch].Reset(); eng.SetDrumSampler(ch); }
    auto set = std::make_shared<DrumPadSet>();
    if (auto old = eng.DrumPads(ch)) *set = *old;
    set->pad[pad] = std::move(s);
    eng.SetDrumPads(ch, std::move(set));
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

int AddAutomationLane(const std::string& target)
{
    AppState& st = State();
    SeqLane check;
    if (!ResolveAutoTarget(target, check)) { st.notify("CAN NOT AUTOMATE " + target); return 0; }
    if (IsModulated(target)) { st.notify("A MODULATOR MOVES IT: REMOVE THE MODULATOR (OR ITS TARGET) FIRST"); return 0; }
    for (const AutoLane& l : st.song.automation)
        if (l.target == target) { st.autoLane = l.id; return l.id; }
    AutoLane l;
    l.id = st.song.newId();
    l.target = target;
    l.points.push_back({0, AutoTargetValue(target)}); // flat at the value it has now
    st.song.automation.push_back(l);
    st.autoLane = l.id;
    st.touch();
    return l.id;
}

void RemoveAutomationLane(int id)
{
    AppState& st = State();
    auto& v = st.song.automation;
    v.erase(std::remove_if(v.begin(), v.end(), [id](const AutoLane& l) { return l.id == id; }), v.end());
    if (st.autoLane == id) st.autoLane = v.empty() ? 0 : v.front().id;
    st.touch();
}

bool IsClipChannel(int ch) { return Audio().IsSampler(ch) && Audio().sampler[ch].clip.load(); }

void SyncClipPattern(int ch)
{
    AppState& st = State();
    Engine& eng = Audio();
    auto s = eng.ChannelSample(ch);
    if (!IsClipChannel(ch) || !s || s->rate <= 0) return;
    const SamplerParams& sp = eng.sampler[ch];
    const double secs = std::fabs(sp.end.load() - sp.start.load()) * double(s->frames) / s->rate;
    const double beats = std::max(1.0 / 16, secs * st.song.bpm / 60.0);
    Pattern* p = nullptr;
    for (Pattern& x : st.song.patterns)
        if (x.channel == ch) { p = &x; break; }
    if (!p) p = &st.song.addPattern(ch);
    const bool same = p->notes.size() == 1 && std::fabs(p->notes[0].length - beats) < 1e-6 && p->notes[0].key == sp.root.load() &&
                      std::fabs(p->length - beats) < 1e-6 && p->name == s->name;
    if (same) return;
    p->notes.clear();
    Note n;
    n.id = st.song.newId();
    n.key = sp.root.load(); // plays the sample at its own pitch
    n.start = 0;
    n.length = beats;
    n.velocity = 100;
    p->notes.push_back(n);
    p->length = beats;
    p->name = s->name;
    for (Clip& c : st.song.clips) // its clips: as long as the sample
        if (c.patternId == p->id) c.length = beats;
    st.touch();
}

void SyncClipPatterns()
{
    for (int c : UsedChannels())
        if (IsClipChannel(c)) SyncClipPattern(c);
}

bool AssignSample(int ch, const std::string& path)
{
    Engine& eng = Audio();
    if (eng.IsSlicer(ch)) return LoadSlicerSample(ch, path);
    if (eng.IsDrumSampler(ch)) return LoadDrumPad(ch, State().drumPad, path); // onto the selected pad
    if (eng.IsGranular(ch)) return LoadGranularSample(ch, path);
    if (IsClipChannel(ch)) { // an Audio Clip keeps its settings; the pattern follows the new file
        std::string err;
        if (!eng.LoadSample(ch, path, err)) { State().notify(err); return false; }
        SyncClipPattern(ch);
        return true;
    }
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
        o << s.gain.load() << ',' << s.pan.load() << ',' << s.mute.load() << ',' << s.solo.load() << ',' << s.pre.load() << ',' << s.route.load();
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
        if (eng.IsString(c)) {
            o << "string";
            for (int k = 0; k < StringParams::kCount; ++k) o << ',' << eng.strings[c].Get(k);
        }
        if (eng.IsGuitar(c)) {
            o << "guitar";
            for (int k = 0; k < GuitarParams::kCount; ++k) o << ',' << eng.guitar[c].Get(k);
        }
        if (eng.IsPad(c)) {
            o << "pad";
            for (int k = 0; k < PadParams::kCount; ++k) o << ',' << eng.pad[c].Get(k);
        }
        if (eng.IsWt2(c)) {
            o << "wt2" << eng.wt2[c].table[0] << '|' << eng.wt2[c].table[1] << '|' << eng.wt2[c].table[2];
            for (int k = 0; k < Wt2Params::kCount; ++k) o << ',' << eng.wt2[c].Get(k);
        }
        if (eng.IsSquee(c)) {
            o << "squee" << eng.squee[c].patchName << '|' << eng.squee[c].bankFile;
            for (int k = 0; k < SqueeParams::kCount; ++k) o << ',' << eng.squee[c].Get(k);
        }
        if (eng.IsOne(c)) {
            o << "one" << eng.one[c].patchName;
            for (int k = 0; k < OneParams::kCount; ++k) o << ',' << eng.one[c].Get(k);
        }
        if (eng.IsAcid(c)) {
            o << "acid";
            for (int k = 0; k < AcidParams::kCount; ++k) o << ',' << eng.acid[c].Get(k);
        }
        if (eng.IsOldtimer(c)) {
            o << "oldtimer";
            for (int k = 0; k < OldParams::kCount; ++k) o << ',' << eng.old[c].Get(k);
        }
        if (eng.IsEmptyChannel(c)) o << "empty";
        if (eng.IsNoiseGen(c)) {
            o << "noise";
            for (int k = 0; k < NoiseGenParams::kCount; ++k) o << ',' << eng.ngen[c].Get(k);
        }
        if (eng.IsChip(c)) {
            o << "chip";
            for (int k = 0; k < ChipParams::kCount; ++k) o << ',' << eng.chip[c].Get(k);
        }
        if (eng.IsAdditive(c)) {
            o << "additive";
            for (int k = 0; k < AdditiveParams::kCount; ++k) o << ',' << eng.additive[c].Get(k);
        }
        if (eng.IsSpectral(c)) { // (the picture: a checksum of its pixels)
            o << "spectral";
            for (int k = 0; k < SpectralParams::kCount; ++k) o << ',' << eng.spectral[c].Get(k);
            uint32_t h = 2166136261u;
            for (uint8_t b : eng.spectral[c].Picture()) h = (h ^ b) * 16777619u;
            o << ',' << h;
        }
        if (eng.IsGranular(c)) {
            o << "granular" << (eng.GranularSample(c) ? eng.GranularSample(c)->path : std::string());
            for (int k = 0; k < GranularParams::kCount; ++k) o << ',' << eng.gran[c].Get(k);
        }
        if (eng.IsVocal(c)) {
            o << "vocal" << eng.VocalVoice(c);
            for (int k = 0; k < VocalParams::kCount; ++k) o << ',' << eng.vocal[c].Get(k);
        }
        if (eng.IsDrumSampler(c)) {
            o << "dsamp";
            for (int k = 0; k < DrumSamplerParams::kCount; ++k) o << ',' << eng.dsamp[c].Get(k);
            if (auto ps = eng.DrumPads(c))
                for (const auto& smp : ps->pad) o << '|' << (smp ? smp->path : std::string());
        }
        if (eng.IsDexed(c)) {
            o << eng.dexed[c].name << '|';
            for (uint8_t b : eng.dexed[c].voice) o << int(b) << '.';
            for (int k = 0; k < DexedParams::kCount; ++k) o << ',' << eng.dexed[c].Get(k);
        }
        if (eng.IsDrumSynth(c)) {
            o << "drum";
            for (int p = 0; p < DrumKit::kPads; ++p)
                for (int k = 0; k < DrumPadParams::kCount; ++k) o << ',' << eng.drum[c].Get(p, k);
        }
        if (eng.IsWavetable(c)) {
            o << eng.wt[c].table[0] << '|' << eng.wt[c].table[1];
            for (int k = 0; k < WtParams::kCount; ++k) o << ',' << eng.wt[c].Get(k);
        }
        if (auto s = eng.ChannelSample(c)) o << s->path;
        const SamplerParams& p = eng.sampler[c];
        o << p.root.load() << p.oneShot.load() << p.reverse.load() << p.loop.load() << p.cut.load() << p.attack.load() << p.release.load() << p.start.load() << p.end.load();
        strip(eng.strip[c]);
        fx(c);
    }
    strip(eng.master);
    fx(kMasterFx);
    o << "buses" << eng.Buses() << "mp" << eng.masterPitch.load();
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

std::vector<int> RackChannels()
{
    std::vector<int> out;
    for (int c : UsedChannels())
        if (!IsClipChannel(c)) out.push_back(c);
    return out;
}

std::vector<int> ClipChannels()
{
    std::vector<int> out;
    for (int c : UsedChannels())
        if (IsClipChannel(c)) out.push_back(c);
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
    eng.strip[ch].route = -1; // its own mixer strip (an Audio Clip sets its route below)
    if (kind != Instrument::Slicer) eng.SetSlices(ch, nullptr);     // a Slicer's loop goes
    if (kind != Instrument::DrumSampler) eng.SetDrumPads(ch, nullptr); // a Drum Sampler's samples
    if (kind != Instrument::Granular) eng.SetGranularSample(ch, nullptr); // a Granular's
    if (kind != Instrument::SoundFont) eng.ClearChannelSoundFont(ch); // and a SoundFont file
    if (kind == Instrument::Sample) { eng.ClearSample(ch); eng.SetEmptySampler(ch); }
    else if (kind == Instrument::PlaylistSample) { // an audio clip: gated (the clip's end stops it), short release
        eng.ClearSample(ch);
        eng.SetEmptySampler(ch);
        SamplerParams& sp = eng.sampler[ch];
        sp.clip = true;
        sp.oneShot = false;
        sp.release = .01f;
        eng.strip[ch].route = 0; // into the master (the Audio Clips window picks a mixer channel)
    }
    else if (kind == Instrument::HexWave) { eng.hex[ch].Reset(); eng.SetHexSynth(ch); }
    else if (kind == Instrument::Mono) { eng.mono[ch].Reset(); eng.SetMonoSynth(ch); }
    else if (kind == Instrument::String) { eng.strings[ch].Reset(); eng.SetStringSynth(ch); }
    else if (kind == Instrument::Guitar) { eng.guitar[ch].Reset(); eng.SetGuitar(ch); }
    else if (kind == Instrument::Pad) { eng.pad[ch].Reset(); eng.SetPad(ch); }
    else if (kind == Instrument::One) { eng.one[ch].Reset(); eng.SetOne(ch); }
    else if (kind == Instrument::Wavetable2) { eng.wt2[ch].Reset(); MakeWt2Synth(ch); }
    else if (kind == Instrument::Squee) { eng.squee[ch].Reset(); eng.SetSquee(ch); }
    else if (kind == Instrument::Acid) { eng.acid[ch].Reset(); eng.SetAcidSynth(ch); }
    else if (kind == Instrument::Oldtimer) { eng.old[ch].Reset(); eng.SetOldtimer(ch); }
    else if (kind == Instrument::NoiseGen) { eng.ngen[ch].Reset(); eng.SetNoiseGen(ch); }
    else if (kind == Instrument::Chip) { eng.chip[ch].Reset(); eng.SetChip(ch); }
    else if (kind == Instrument::Additive) { eng.additive[ch].Reset(); eng.SetAdditive(ch); }
    else if (kind == Instrument::Spectral) { eng.spectral[ch].Reset(); eng.SetSpectral(ch); }
    else if (kind == Instrument::DrumSampler) { eng.dsamp[ch].Reset(); eng.SetDrumSampler(ch); eng.SetDrumPads(ch, nullptr); }
    else if (kind == Instrument::Granular) { eng.gran[ch].Reset(); eng.SetGranular(ch); eng.SetGranularSample(ch, nullptr); }
    else if (kind == Instrument::Vocal) { // the first voice found (none: it says so in the Instrument window)
        eng.vocal[ch].Reset();
        eng.SetVocal(ch);
        if (eng.VocalVoice(ch).empty()) {
            const auto voices = VocalVoiceFiles();
            if (!voices.empty()) SetVocalVoiceFile(ch, voices.front());
            else State().notify("NO MBROLA VOICES: PUT ONE (E.G. US1) IN DOCUMENTS/CITRUX-FILES/VOICES");
        }
    }
    else if (kind == Instrument::Empty) eng.SetEmptyChannel(ch); // no instrument (its SoundFont went above)
    else if (kind == Instrument::Drums) { eng.drum[ch].Reset(); eng.SetDrumSynth(ch); } // the default kit (GM keys)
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
    s.gain = 1.f; s.pan = 0.f; s.mute = false; s.solo = false; s.pre = false; s.route = -1;
    setInstrument(ch, kind);
    st.used[size_t(ch)] = true;
    st.selectChannel(ch);
    st.openInstrument = true;
    st.touch();
    return ch;
}

bool AssignWt2Table(int ch, int osc, const std::string& id, std::string& error)
{
    auto t = WavetableGet(State().root, id, error);
    if (!t) return false;
    Audio().SetWt2Table(ch, osc, std::move(t));
    State().touch();
    return true;
}

void MakeWt2Synth(int ch)
{
    Engine& eng = Audio();
    for (int o = 0; o < Wt2Params::kOscs; ++o) {
        const std::string id = eng.wt2[ch].table[o];
        std::string err;
        if (!AssignWt2Table(ch, o, id, err)) { // a missing file: the default table, and say so
            State().notify(err);
            AssignWt2Table(ch, o, WavetableDefaultId(), err);
        }
    }
    eng.SetWt2(ch);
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
    s.gain = 1.f; s.pan = 0.f; s.mute = false; s.solo = false; s.pre = false; s.route = -1;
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
    st.song.bpm = st.newSongBpm; // Settings: the tempo a new song starts with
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
        s.pre = false;
        s.route = -1;
        for (auto& x : s.send) x = 0.f;
    }
    eng.ClearFx(kMasterFx);
    eng.SetBuses(0);
    eng.masterPitch = 0.f;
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

// The notes and automation the engine plays: the playlist (Song mode) or the current pattern.
static std::shared_ptr<Sequence> buildSequence(bool songMode)
{
    AppState& st = State();
    Song& song = st.song;
    auto seq = std::make_shared<Sequence>();
    auto addPattern = [&](const Pattern& p, double at, double len) {
        if (p.length <= 0) return;
        const bool groove = p.groove.on() && song.grooveAmount > 0;
        int r = 0;
        for (double rep = 0; rep < len - 1e-9; rep += p.length, ++r)
            for (const Note& n : p.notes) {
                if (n.start >= p.length) continue;
                double start = n.start;
                int vel = n.velocity;
                if (groove) GrooveNote(p.groove, song.grooveAmount, n, r, start, vel); // the pattern's feel (its notes stay)
                const double b = at + rep + std::min(start, p.length - 1.0 / 64);
                if (b >= at + len - 1e-9) continue;
                const double l = std::min(n.length, at + len - b);
                seq->notes.push_back({b, std::max(l, 1.0 / 64), uint8_t(p.channel), uint8_t(n.key), uint8_t(std::clamp(vel, 1, 127))});
            }
    };
    if (songMode) {
        for (const Clip& c : song.clips) {
            if (c.muted || c.track < 0 || c.track >= int(song.tracks.size()) || song.tracks[c.track].muted) continue;
            if (const Pattern* p = song.findPattern(c.patternId)) addPattern(*p, c.start, c.length);
        }
        seq->loopStart = song.LoopStart();
        seq->loopEnd = song.LoopEnd();
        for (const AutoLane& l : song.automation) { // automation (Song mode)
            SeqLane sl;
            if (!l.on || l.points.empty() || !ResolveAutoTarget(l.target, sl)) continue;
            for (const AutoPoint& p : l.points) sl.points.push_back({p.beat, p.value});
            seq->lanes.push_back(std::move(sl));
        }
    } else if (const Pattern* p = song.findPattern(st.currentPattern)) {
        addPattern(*p, 0, p->length);
        seq->loopEnd = p->length;
    }
    std::sort(seq->notes.begin(), seq->notes.end(), [](const SeqNote& a, const SeqNote& b) { return a.beat < b.beat; });
    return seq;
}

void PublishSequence()
{
    Audio().SetSequence(buildSequence(State().songMode));
    Audio().SetBpm(State().song.bpm);
}

int DumpPlayHistory(double minutes, std::string& message)
{
    AppState& st = State();
    Pattern* p = st.pattern();
    if (!p) { message = "NO PATTERN"; return 0; }
    const std::vector<Engine::HistNote> ev = Audio().PlayHistory(minutes * 60);
    const double bps = Audio().Bpm() / 60; // beats per second
    // pair the note-ons with their note-offs (ago: seconds before now; held keys end now)
    struct N { double start, len; int key, vel; };
    std::vector<N> notes;
    double startAt[32][128];
    int velAt[32][128];
    for (auto& row : startAt) std::fill(std::begin(row), std::end(row), -1.0);
    for (const auto& e : ev) {
        const int c = e.ch & 31, k = e.key & 127;
        if (e.on) {
            if (startAt[c][k] >= 0) notes.push_back({startAt[c][k], startAt[c][k] - e.ago, k, velAt[c][k]}); // retriggered
            startAt[c][k] = e.ago;
            velAt[c][k] = std::max(1, int(e.vel));
        } else if (startAt[c][k] >= 0) {
            notes.push_back({startAt[c][k], startAt[c][k] - e.ago, k, velAt[c][k]});
            startAt[c][k] = -1;
        }
    }
    for (int c = 0; c < 32; ++c)
        for (int k = 0; k < 128; ++k)
            if (startAt[c][k] >= 0) notes.push_back({startAt[c][k], startAt[c][k], k, velAt[c][k]});
    if (notes.empty()) { message = "NO NOTES PLAYED IN THE LAST " + std::to_string(int(minutes)) + " MIN"; return 0; }
    double first = 0;
    for (const N& n : notes) first = std::max(first, n.start); // the oldest (most seconds ago)
    double at = 0;
    for (const Note& n : p->notes) at = std::max(at, n.start + n.length);
    at = std::ceil(at / 4 - 1e-9) * 4; // after the pattern's notes, on a bar
    // to beats from the first note, in time order; silences longer than 2 bars shortened by whole
    // bars to 1 bar (the beats stay on the grid), so pauses do not fill the pattern
    for (N& n : notes) { n.start = (first - n.start) * bps; n.len = std::max(1.0 / 64, n.len * bps); }
    std::sort(notes.begin(), notes.end(), [](const N& a, const N& b) { return a.start < b.start; });
    double reach = 0, shift = 0;
    for (N& n : notes) {
        const double gap = n.start - shift - reach;
        if (gap > 8) shift += std::floor((gap - 4) / 4) * 4;
        n.start -= shift;
        reach = std::max(reach, n.start + n.len);
    }
    int added = 0, cut = 0;
    double end = 0;
    for (const N& n : notes) {
        if (at + n.start >= 1024) { ++cut; continue; } // the longest pattern
        Note note;
        note.id = st.song.newId();
        note.key = n.key;
        note.start = at + n.start;
        note.length = std::min(n.len, 1024 - note.start);
        note.velocity = n.vel;
        p->notes.push_back(note);
        end = std::max(end, note.start + note.length);
        ++added;
    }
    std::sort(p->notes.begin(), p->notes.end(), [](const Note& a, const Note& b) { return a.start < b.start; });
    if (end > p->length) p->length = std::min(1024.0, std::ceil(end / 4) * 4);
    st.touch();
    message = std::to_string(added) + " NOTES INTO " + p->name;
    if (cut) message += " (" + std::to_string(cut) + " PAST THE PATTERN LIMIT LEFT OUT)";
    return added;
}

bool ExportWav(const std::string& path, std::string& error, double* seconds)
{
    // the whole playlist, from the start to the end of the last clip, once (whatever PAT / SONG and
    // the loop are set to); then the sequence of the transport again
    AppState& st = State();
    auto seq = buildSequence(true);
    const double end = st.song.endBeat();
    seq->loopStart = 0;
    seq->loopEnd = end + 1e6; // never wraps
    Audio().SetBpm(st.song.bpm);
    const bool ok = Audio().ExportWav(path, std::move(seq), end, 4.0, error, seconds);
    PublishSequence();
    return ok;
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
    const std::string p = path.empty() || fs::path(path).is_absolute() ? path : State().root + "/" + path;
    std::string ext = fs::path(p).extension().string();
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".sf2" || ext == ".sf3" ? FindSoundFont(p) : p; // (a song from another computer: the distro's copy)
}

// Instruments, samples, effects and mixer (what a song needs besides its notes).
std::string fxKey(int chain) // fx0 = master, fxN = channel N, fxbN = send bus N
{
    if (chain == kMasterFx) return "fx0";
    if (chain >= kBusFx) return "fxb" + std::to_string(chain - kBusFx + 1);
    return "fx" + std::to_string(chain + 1);
}

std::string legacySf_; // a pre-per-channel song's one SoundFont (LoadSongFile -> applyRack)

// One channel's instrument from the values, keys suffixed n ("program3", "hex3"...): the
// SoundFont program / file / envelope, a sampler, or a synth with all its settings.
void applyInstrument(const Values& v, int c, const std::string& n)
{
    Engine& eng = Audio();
    auto it = v.find("program" + n);
    int bank = 0, prog = 0;
    if (it != v.end() && std::sscanf(it->second.c_str(), "%d,%d", &bank, &prog) == 2) eng.SetProgram(c, bank, prog);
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
        auto nv = v.find("wtname" + n);
        eng.wt[c].presetName = nv != v.end() ? nv->second : "INIT";
        eng.wt[c].presetFile.clear();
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
    if (auto dv = v.find("drums" + n); dv != v.end()) { // drumsN=the Drum Synth's pads, pad by pad (after the program line)
        DrumKit& kit = eng.drum[c];
        kit.Reset();
        int stride = DrumPadParams::kCountV1; // drumstrideN: values per pad (older songs: none, 11)
        if (auto sv = v.find("drumstride" + n); sv != v.end()) stride = std::clamp(std::atoi(sv->second.c_str()), 1, 64);
        std::stringstream ps(dv->second);
        int k = 0;
        for (std::string x; std::getline(ps, x, ',') && k < DrumKit::kPads * stride; ++k)
            if (k % stride < DrumPadParams::kCount) kit.Set(k / stride, k % stride, float(std::atof(x.c_str())));
        for (int p = (k + stride - 1) / stride; p < DrumKit::kPads; ++p)
            kit.Set(p, DrumPadParams::kKey, 0); // a song from before there were so many pads: those pads stay silent
        eng.SetDrumSynth(c);
    }
    if (auto sv = v.find("string" + n); sv != v.end()) { // stringN=parameters (after the program line)
        eng.strings[c].Reset();
        std::stringstream ps(sv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < StringParams::kCount; ++k) eng.strings[c].Set(k, float(std::atof(pv.c_str())));
        eng.SetStringSynth(c);
    }
    if (auto gv = v.find("guitar" + n); gv != v.end()) { // guitarN=parameters (after the program line)
        eng.guitar[c].Reset();
        std::stringstream ps(gv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < GuitarParams::kCount; ++k) eng.guitar[c].Set(k, float(std::atof(pv.c_str())));
        auto nv = v.find("guitarname" + n);
        eng.guitar[c].presetName = nv != v.end() ? nv->second : "INIT";
        eng.guitar[c].presetFile.clear();
        eng.SetGuitar(c);
    }
    if (auto pv = v.find("padsynth" + n); pv != v.end()) { // padsynthN=parameters (after the program line)
        eng.pad[c].Reset();
        std::stringstream ps(pv->second);
        int k = 0;
        for (std::string x; std::getline(ps, x, ',') && k < PadParams::kCount; ++k) eng.pad[c].Set(k, float(std::atof(x.c_str())));
        eng.SetPad(c);
    }
    if (auto wv = v.find("wavetable2" + n); wv != v.end()) { // wavetable2N=parameters, wavetable2aN / bN / cN=tables
        eng.wt2[c].Reset();
        std::stringstream ps(wv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < Wt2Params::kCount; ++k) eng.wt2[c].Set(k, float(std::atof(pv.c_str())));
        for (int o = 0; o < Wt2Params::kOscs; ++o)
            if (auto tb = v.find(std::string("wavetable2") + char('a' + o) + n); tb != v.end() && !tb->second.empty()) eng.wt2[c].table[o] = tb->second;
        auto nv = v.find("wavetable2name" + n);
        eng.wt2[c].presetName = nv != v.end() ? nv->second : "INIT";
        eng.wt2[c].presetFile.clear();
        MakeWt2Synth(c);
    }
    if (auto qv = v.find("squee" + n); qv != v.end()) { // squeeN=parameters, squeenameN=the program's name, squeebankN=its .syx
        eng.squee[c].Reset();
        std::stringstream ps(qv->second);
        int k = 0;
        for (std::string x; std::getline(ps, x, ',') && k < SqueeParams::kCount; ++k) eng.squee[c].Set(k, float(std::atof(x.c_str())));
        auto nv = v.find("squeename" + n), bv = v.find("squeebank" + n);
        eng.squee[c].patchName = nv != v.end() ? nv->second : "INIT";
        eng.squee[c].bankFile = bv != v.end() ? bv->second : "";
        if (auto pv2 = v.find("squeeprog" + n); pv2 != v.end()) eng.squee[c].program = std::atoi(pv2->second.c_str());
        eng.SetSquee(c);
    }
    if (auto ov = v.find("onesynth" + n); ov != v.end()) { // onesynthN=parameters, onenameN=the patch's name
        eng.one[c].Reset();
        std::stringstream ps(ov->second);
        int k = 0;
        for (std::string x; std::getline(ps, x, ',') && k < OneParams::kCount; ++k) eng.one[c].Set(k, float(std::atof(x.c_str())));
        if (auto nv = v.find("onename" + n); nv != v.end()) eng.one[c].patchName = nv->second;
        eng.one[c].PatchLoaded();
        eng.SetOne(c);
    }
    if (auto av = v.find("acid" + n); av != v.end()) { // acidN=parameters (after the program line)
        eng.acid[c].Reset();
        std::stringstream ps(av->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < AcidParams::kCount; ++k) eng.acid[c].Set(k, float(std::atof(pv.c_str())));
        eng.SetAcidSynth(c);
    }
    if (auto ov = v.find("oldtimer" + n); ov != v.end()) { // oldtimerN=parameters (after the program line)
        eng.old[c].Reset();
        std::stringstream ps(ov->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < OldParams::kCount; ++k) eng.old[c].Set(k, float(std::atof(pv.c_str())));
        eng.SetOldtimer(c);
    }
    if (v.count("empty" + n)) { // emptyN=1: no instrument
        eng.ClearChannelSoundFont(c);
        eng.SetEmptyChannel(c);
        return;
    }
    if (auto gv = v.find("granular" + n); gv != v.end()) { // granularN=parameters, granularsmpN=the sample
        eng.gran[c].Reset();
        std::stringstream ps(gv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < GranularParams::kCount; ++k) eng.gran[c].Set(k, float(std::atof(pv.c_str())));
        eng.SetGranular(c);
        eng.SetGranularSample(c, nullptr);
        if (auto sp = v.find("granularsmp" + n); sp != v.end() && !sp->second.empty()) {
            std::string err;
            if (auto smp = LoadWav(loadPath(sp->second), err)) eng.SetGranularSample(c, std::move(smp));
            else State().notify(err);
        }
    }
    if (auto vv = v.find("vocal" + n); vv != v.end()) { // vocalN=parameters, vocalvoiceN=the voice
        eng.vocal[c].Reset();
        std::stringstream ps(vv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < VocalParams::kCount; ++k) eng.vocal[c].Set(k, float(std::atof(pv.c_str())));
        eng.SetVocal(c);
        if (auto vp = v.find("vocalvoice" + n); vp != v.end() && !vp->second.empty()) {
            std::string path = loadPath(vp->second);
            std::error_code ec;
            if (!std::filesystem::exists(path, ec)) path = std::filesystem::path(path).filename().string(); // moved: the same name elsewhere
            SetVocalVoiceFile(c, path);
        }
    }
    if (auto dv = v.find("dsamp" + n); dv != v.end()) { // dsampN=parameters, dsamppadsN=the pads' samples (| between)
        eng.dsamp[c].Reset();
        std::stringstream ps(dv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < DrumSamplerParams::kCount; ++k) eng.dsamp[c].Set(k, float(std::atof(pv.c_str())));
        eng.SetDrumSampler(c);
        auto set = std::make_shared<DrumPadSet>();
        if (auto pv = v.find("dsamppads" + n); pv != v.end()) {
            std::stringstream pp(pv->second);
            int pad = 0;
            for (std::string path; std::getline(pp, path, '|') && pad < DrumSamplerParams::kPads; ++pad) {
                if (path.empty()) continue;
                std::string err;
                set->pad[pad] = LoadWav(loadPath(path), err);
                if (!set->pad[pad]) State().notify(err);
            }
        }
        eng.SetDrumPads(c, std::move(set));
    }
    if (auto av = v.find("additive" + n); av != v.end()) { // additiveN=parameters (after the program line)
        eng.additive[c].Reset();
        std::stringstream ps(av->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < AdditiveParams::kCount; ++k) eng.additive[c].Set(k, float(std::atof(pv.c_str())));
        eng.SetAdditive(c);
    }
    if (auto sv = v.find("spectral" + n); sv != v.end()) { // spectralN=parameters, spectralimgN=the picture
        eng.spectral[c].Reset();
        std::stringstream ps(sv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < SpectralParams::kCount; ++k) eng.spectral[c].Set(k, float(std::atof(pv.c_str())));
        if (auto iv = v.find("spectralimg" + n); iv != v.end()) eng.spectral[c].Decode(iv->second);
        eng.SetSpectral(c);
    }
    if (auto cv = v.find("chip" + n); cv != v.end()) { // chipN=parameters (after the program line)
        eng.chip[c].Reset();
        std::stringstream ps(cv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < ChipParams::kCount; ++k) eng.chip[c].Set(k, float(std::atof(pv.c_str())));
        eng.SetChip(c);
    }
    if (auto nv = v.find("noise" + n); nv != v.end()) { // noiseN=parameters (after the program line)
        eng.ngen[c].Reset();
        std::stringstream ps(nv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < NoiseGenParams::kCount; ++k) eng.ngen[c].Set(k, float(std::atof(pv.c_str())));
        eng.SetNoiseGen(c);
    }
    if (auto mv = v.find("mono" + n); mv != v.end()) { // monoN=parameters (after the program line)
        eng.mono[c].Reset();
        std::stringstream ps(mv->second);
        int k = 0;
        for (std::string pv; std::getline(ps, pv, ',') && k < MonoParams::kCount; ++k) eng.mono[c].Set(k, float(std::atof(pv.c_str())));
        auto nv = v.find("mononame" + n);
        eng.mono[c].presetName = nv != v.end() ? nv->second : "INIT";
        eng.mono[c].presetFile.clear();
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
        auto nv = v.find("hexname" + n);
        eng.hex[c].presetName = nv != v.end() ? nv->second : "INIT";
        eng.hex[c].presetFile.clear();
        eng.SetHexSynth(c);
    }
    it = v.find("sample" + n);
    if (it != v.end() && it->second.empty()) eng.SetEmptySampler(c);
    if (it != v.end() && !it->second.empty()) {
        std::string err;
        if (!eng.LoadSample(c, loadPath(it->second), err)) State().notify(err);
    }
    if (it != v.end()) { // samplerN=root,oneshot,reverse,attack,release,start,end[,fadeout,clip[,loop,cut]]
        SamplerParams& sp = eng.sampler[c];
        int root = 60, one = 1, rev = 0, clip = 0, loop = 0, cut = 0;
        float att = 0, rel = .05f, a = 0, b = 1, fo = 0;
        auto s = v.find("sampler" + n);
        const int got = s == v.end() ? 0 : std::sscanf(s->second.c_str(), "%d,%d,%d,%f,%f,%f,%f,%f,%d,%d,%d", &root, &one, &rev, &att, &rel, &a, &b, &fo, &clip, &loop, &cut);
        sp.loop = got >= 10 && loop != 0;
        sp.cut = got >= 11 && cut != 0;
        if (got >= 7) {
            sp.root = std::clamp(root, 0, 127);
            sp.oneShot = one != 0;
            sp.reverse = rev != 0;
            sp.attack = std::clamp(att, 0.f, 10.f);
            sp.release = std::clamp(rel, 0.f, 10.f);
            sp.start = std::clamp(a, 0.f, 1.f);
            sp.end = std::clamp(b, 0.f, 1.f);
        }
        if (got >= 9) {
            sp.fadeOut = std::clamp(fo, 0.f, 30.f);
            sp.clip = clip != 0;
        }
    }
    if (auto sfv = v.find("sf" + n); sfv != v.end()) { // sfN=the channel's SoundFont, sfenvN=its envelope
        std::string path = loadPath(sfv->second);
        if (!fs::exists(path)) { // from another machine: the same file name here, else the default
            const fs::path here = fs::path(State().root) / "resources" / "soundfonts" / fs::path(path).filename();
            path = fs::exists(here) ? here.string() : eng.DefaultSoundFont();
        }
        std::string err;
        if (!eng.SetChannelSoundFont(c, path, err)) State().notify(err);
        if (auto ev = v.find("sfenv" + n); ev != v.end()) {
            std::stringstream ps(ev->second);
            int k = 0;
            for (std::string x; std::getline(ps, x, ',') && k < SfParams::kCount; ++k) eng.sf[c].Set(k, float(std::atof(x.c_str())));
        }
    }
}

// One effect chain: key=type:bypass:p0,p1,...;type:bypass:...
// an effect's file in the song: relative to the program folder when inside it; ; : % and line
// breaks escaped (they separate the effects and their parts)
std::string encodeFxFile(std::string path)
{
    const std::string root = State().root + "/";
    if (path.rfind(root, 0) == 0) path = path.substr(root.size());
    std::string o;
    for (char ch : path) {
        if (ch == '%' || ch == ';' || ch == ':' || ch == '\n' || ch == '\r') { char b[4]; std::snprintf(b, sizeof b, "%%%02X", unsigned(static_cast<unsigned char>(ch))); o += b; }
        else o += ch;
    }
    return o;
}

std::string decodeFxFile(const std::string& s)
{
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) { o += char(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16)); i += 2; }
        else o += s[i];
    }
    if (!o.empty() && o[0] != '/') o = State().root + "/" + o; // inside the program folder
    return o;
}

void applyChain(const Values& v, int chain, const std::string& key)
{
    Engine& eng = Audio();
    auto it = v.find(key);
    if (it == v.end()) return;
    std::stringstream list(it->second);
    for (std::string item; std::getline(list, item, ';');) {
        std::stringstream f(item);
        std::string type, byp, vals;
        std::getline(f, type, ':');
        std::getline(f, byp, ':');
        std::getline(f, vals, ':');
        std::string file; // a file the effect uses (Convolution's sample), after the values
        std::getline(f, file, ':');
        std::string data; // more the effect keeps (Note Circle's drawing), after the file
        std::getline(f, data);
        Effect* fx = eng.AddFx(chain, type);
        if (!fx) { std::fprintf(stderr, "unknown effect '%s'\n", type.c_str()); continue; }
        fx->bypass = byp == "1";
        std::stringstream ps(vals);
        int i = 0;
        for (std::string pv; std::getline(ps, pv, ',');) fx->Set(i++, float(std::atof(pv.c_str())));
        fx->Upgrade(i); // a song from before the effect's newer parameters keeps its sound
        if (fx->UsesFile() && !file.empty()) fx->SetFilePath(decodeFxFile(file));
        if (!data.empty()) fx->SetData(data);
    }
}


void applyRack(const Values& v)
{
    Engine& eng = Audio();
    auto strip = [&](const std::string& key, Strip& s) {
        auto it = v.find(key);
        if (it == v.end()) return;
        float g = 1, p = 0;
        int m = 0, so = 0, pr = 0, ro = -1;
        if (std::sscanf(it->second.c_str(), "%f,%f,%d,%d,%d,%d", &g, &p, &m, &so, &pr, &ro) >= 2) {
            s.route = std::clamp(ro, -1, kChannels); // an Audio Clip's mixer channel (older songs: -1)
            s.gain = std::clamp(g, 0.f, 2.f);
            s.pan = std::clamp(p, -1.f, 1.f);
            s.mute = m != 0;
            s.solo = so != 0;
            s.pre = pr != 0; // pre-fader sends (older songs: off)
        }
    };
    for (int c = 0; c < kChannels; ++c) {
        const std::string n = std::to_string(c + 1);
        strip("strip" + n, eng.strip[c]);
        applyInstrument(v, c, n);
    }
    // send buses: buses=N, busN=strip; sends: sendN=bus,level
    if (auto bv = v.find("buses"); bv != v.end()) eng.SetBuses(std::atoi(bv->second.c_str()));
    { // the master Pitch (semitones; not in older songs: 0)
        auto mv = v.find("masterpitch");
        eng.masterPitch = mv == v.end() ? 0.f : std::clamp(float(std::atof(mv->second.c_str())), -12.f, 12.f);
    }
    for (int b = 0; b < eng.Buses(); ++b) strip("bus" + std::to_string(b + 1), eng.bus[b]);
    for (int c = 0; c < kChannels; ++c)
        if (auto sv = v.find("send" + std::to_string(c + 1)); sv != v.end()) { // sendN=level to bus 1,level to bus 2,...
            std::stringstream ls(sv->second);
            int b = 0;
            for (std::string x; std::getline(ls, x, ',') && b < eng.Buses(); ++b) eng.strip[c].send[b] = std::clamp(float(std::atof(x.c_str())), 0.f, 1.f);
        }
    // effects: fxN=type:bypass:p0,p1,...;type:bypass:...   (fx0 = master bus, fxbN = send bus N)
    for (int c = 0; c < kBusFx + eng.Buses(); ++c) applyChain(v, c, fxKey(c));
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
        if (v.find("sf" + n) != v.end()) continue; // applyInstrument loaded it
        if (!legacySf_.empty() && ChannelUsed(c) && !eng.IsSampler(c) && !eng.IsSynth(c))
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
    for (int c : ClipChannels()) // Audio Clips of older songs (their own strip before): into the master
        if (eng.strip[c].route.load() < 0) eng.strip[c].route = 0;
    if (!RackChannels().empty() && !ChannelUsed(st.channel)) st.selectChannel(RackChannels().front());
}

// One channel's instrument as values with keys suffixed n (see applyInstrument).
void writeInstrument(std::ostream& out, int c, const std::string& n, bool withSoundFont)
{
    Engine& eng = Audio();
    out << "program" << n << "=" << eng.ChannelBank(c) << "," << eng.ChannelProgram(c) << "\n";
    if (eng.IsEmptyChannel(c)) { out << "empty" << n << "=1\n"; return; } // no instrument
    if (eng.HasSoundFont(c) && withSoundFont) { // sfN=the channel's SoundFont, sfenvN=its envelope
        out << "sf" << n << "=" << storePath(eng.ChannelSoundFont(c)) << "\nsfenv" << n << "=";
        for (int k = 0; k < SfParams::kCount; ++k) out << (k ? "," : "") << eng.sf[c].Get(k);
        out << "\n";
    }
    if (eng.IsDexed(c)) { // dexedN=the DX7 voice + operator switches (hex), dexedpN=settings, dexednameN
        const DexedParams& d = eng.dexed[c];
        char hx[3];
        out << "dexedname" << n << "=" << d.name << "\ndexed" << n << "=";
        for (uint8_t b : d.voice) { std::snprintf(hx, sizeof hx, "%02x", b); out << hx; }
        out << "\ndexedp" << n << "=";
        for (int k = 0; k < DexedParams::kCount; ++k) out << (k ? "," : "") << d.Get(k);
        out << "\n";
    }
    if (eng.IsWavetable(c)) { // wtN=all synth parameters, wtaN / wtbN=the two tables
        out << "wta" << n << "=" << eng.wt[c].table[0] << "\nwtb" << n << "=" << eng.wt[c].table[1] << "\nwt" << n << "=";
        for (int k = 0; k < WtParams::kCount; ++k) out << (k ? "," : "") << eng.wt[c].Get(k);
        out << "\n" << "wtname" << n << "=" << eng.wt[c].presetName << "\n";
    }
    if (eng.IsSlicer(c)) { // slicerN=the loop, slicerpN=parameters, slicerrevN=reversed slices
        auto sl = eng.Slices(c);
        out << "slicer" << n << "=" << (sl && sl->sample ? storePath(sl->sample->path) : std::string()) << "\nslicerp" << n << "=";
        for (int k = 0; k < SlicerParams::kCount; ++k) out << (k ? "," : "") << eng.slicer[c].Get(k);
        out << "\nslicerrev" << n << "=";
        bool first = true;
        if (sl)
            for (size_t i = 0; i < sl->reverse.size(); ++i)
                if (sl->reverse[i]) { out << (first ? "" : ",") << i; first = false; }
        out << "\n";
    }
    if (eng.IsDrumSynth(c)) { // drumsN=every pad's settings (pad 1 first)
        out << "drumstride" << n << "=" << DrumPadParams::kCount << "\ndrums" << n << "=";
        for (int p = 0; p < DrumKit::kPads; ++p)
            for (int k = 0; k < DrumPadParams::kCount; ++k) out << (p || k ? "," : "") << eng.drum[c].Get(p, k);
        out << "\n";
    }
    if (eng.IsString(c)) { // stringN=all synth parameters
        out << "string" << n << "=";
        for (int k = 0; k < StringParams::kCount; ++k) out << (k ? "," : "") << eng.strings[c].Get(k);
        out << "\n";
    }
    if (eng.IsGuitar(c)) { // guitarN=all synth parameters
        out << "guitar" << n << "=";
        for (int k = 0; k < GuitarParams::kCount; ++k) out << (k ? "," : "") << eng.guitar[c].Get(k);
        out << "\n" << "guitarname" << n << "=" << eng.guitar[c].presetName << "\n";
    }
    if (eng.IsPad(c)) { // padsynthN=all synth parameters
        out << "padsynth" << n << "=";
        for (int k = 0; k < PadParams::kCount; ++k) out << (k ? "," : "") << eng.pad[c].Get(k);
        out << "\n";
    }
    if (eng.IsWt2(c)) { // wavetable2N=all synth parameters, wavetable2aN / bN / cN=the tables
        for (int o = 0; o < Wt2Params::kOscs; ++o) out << "wavetable2" << char('a' + o) << n << "=" << eng.wt2[c].table[o] << "\n";
        out << "wavetable2" << n << "=";
        for (int k = 0; k < Wt2Params::kCount; ++k) out << (k ? "," : "") << eng.wt2[c].Get(k);
        out << "\n" << "wavetable2name" << n << "=" << eng.wt2[c].presetName << "\n";
    }
    if (eng.IsSquee(c)) { // squeeN=all synth parameters, squeenameN / squeebankN=the program's name, its .syx
        out << "squee" << n << "=";
        for (int k = 0; k < SqueeParams::kCount; ++k) out << (k ? "," : "") << eng.squee[c].Get(k);
        out << "\n" << "squeename" << n << "=" << eng.squee[c].patchName << "\n";
        if (!eng.squee[c].bankFile.empty()) out << "squeebank" << n << "=" << eng.squee[c].bankFile << "\n" << "squeeprog" << n << "=" << eng.squee[c].program << "\n";
    }
    if (eng.IsOne(c)) { // onesynthN=all synth parameters, onenameN=the patch's name
        out << "onesynth" << n << "=";
        for (int k = 0; k < OneParams::kCount; ++k) out << (k ? "," : "") << eng.one[c].Get(k);
        out << "\n" << "onename" << n << "=" << eng.one[c].patchName << "\n";
    }
    if (eng.IsAcid(c)) { // acidN=all synth parameters
        out << "acid" << n << "=";
        for (int k = 0; k < AcidParams::kCount; ++k) out << (k ? "," : "") << eng.acid[c].Get(k);
        out << "\n";
    }
    if (eng.IsOldtimer(c)) { // oldtimerN=all synth parameters
        out << "oldtimer" << n << "=";
        for (int k = 0; k < OldParams::kCount; ++k) out << (k ? "," : "") << eng.old[c].Get(k);
        out << "\n";
    }
    if (eng.IsGranular(c)) { // granularN=all parameters, granularsmpN=the sample
        out << "granular" << n << "=";
        for (int k = 0; k < GranularParams::kCount; ++k) out << (k ? "," : "") << eng.gran[c].Get(k);
        out << "\ngranularsmp" << n << "=" << (eng.GranularSample(c) ? storePath(eng.GranularSample(c)->path) : std::string()) << "\n";
    }
    if (eng.IsVocal(c)) { // vocalN=all parameters, vocalvoiceN=the voice database
        out << "vocal" << n << "=";
        for (int k = 0; k < VocalParams::kCount; ++k) out << (k ? "," : "") << eng.vocal[c].Get(k);
        out << "\nvocalvoice" << n << "=" << storePath(eng.VocalVoice(c)) << "\n";
    }
    if (eng.IsDrumSampler(c)) { // dsampN=all parameters, dsamppadsN=the pads' samples
        out << "dsamp" << n << "=";
        for (int k = 0; k < DrumSamplerParams::kCount; ++k) out << (k ? "," : "") << eng.dsamp[c].Get(k);
        out << "\ndsamppads" << n << "=";
        auto ps = eng.DrumPads(c);
        for (int p = 0; p < DrumSamplerParams::kPads; ++p) out << (p ? "|" : "") << (ps && ps->pad[p] ? storePath(ps->pad[p]->path) : std::string());
        out << "\n";
    }
    if (eng.IsAdditive(c)) { // additiveN=all parameters
        out << "additive" << n << "=";
        for (int k = 0; k < AdditiveParams::kCount; ++k) out << (k ? "," : "") << eng.additive[c].Get(k);
        out << "\n";
    }
    if (eng.IsSpectral(c)) { // spectralN=all parameters, spectralimgN=the picture (run-length, base64)
        out << "spectral" << n << "=";
        for (int k = 0; k < SpectralParams::kCount; ++k) out << (k ? "," : "") << eng.spectral[c].Get(k);
        out << "\nspectralimg" << n << "=" << eng.spectral[c].Encode() << "\n";
    }
    if (eng.IsChip(c)) { // chipN=all parameters
        out << "chip" << n << "=";
        for (int k = 0; k < ChipParams::kCount; ++k) out << (k ? "," : "") << eng.chip[c].Get(k);
        out << "\n";
    }
    if (eng.IsNoiseGen(c)) { // noiseN=all parameters
        out << "noise" << n << "=";
        for (int k = 0; k < NoiseGenParams::kCount; ++k) out << (k ? "," : "") << eng.ngen[c].Get(k);
        out << "\n";
    }
    if (eng.IsMono(c)) { // monoN=all synth parameters
        out << "mono" << n << "=";
        for (int k = 0; k < MonoParams::kCount; ++k) out << (k ? "," : "") << eng.mono[c].Get(k);
        out << "\n" << "mononame" << n << "=" << eng.mono[c].presetName << "\n";
    }
    if (eng.IsHexSynth(c)) { // hexN=all synth parameters
        out << "hex" << n << "=";
        for (int k = 0; k < HexParams::kCount; ++k) out << (k ? "," : "") << eng.hex[c].Get(k);
        out << "\n" << "hexname" << n << "=" << eng.hex[c].presetName << "\n";
    }
    if (eng.IsSampler(c)) { // sampleN=file ("" = empty), samplerN=settings
        const SamplerParams& sp = eng.sampler[c];
        char b[160];
        std::snprintf(b, sizeof b, "%d,%d,%d,%.4f,%.4f,%.5f,%.5f,%.4f,%d,%d,%d", sp.root.load(), sp.oneShot ? 1 : 0, sp.reverse ? 1 : 0,
                      sp.attack.load(), sp.release.load(), sp.start.load(), sp.end.load(), sp.fadeOut.load(), sp.clip ? 1 : 0, sp.loop ? 1 : 0, sp.cut ? 1 : 0);
        auto s = eng.ChannelSample(c);
        out << "sample" << n << "=" << (s ? storePath(s->path) : std::string()) << "\nsampler" << n << "=" << b << "\n";
    }
}

void writeChain(std::ostream& out, int chain, const std::string& key)
{
    Engine& eng = Audio();
    if (!eng.FxCount(chain)) return;
    out << key << "=";
    for (int i = 0; i < eng.FxCount(chain); ++i) {
        const Effect* fx = eng.Fx(chain, i);
        out << (i ? ";" : "") << fx->TypeId() << ":" << (fx->bypass ? 1 : 0) << ":";
        for (size_t k = 0; k < fx->Params().size(); ++k) out << (k ? "," : "") << fx->Get(int(k));
        const std::string data = fx->Data();
        if ((fx->UsesFile() && !fx->FilePath().empty()) || !data.empty()) out << ":" << (fx->UsesFile() ? encodeFxFile(fx->FilePath()) : std::string());
        if (!data.empty()) out << ":" << data;
    }
    out << "\n";
}

void writeRack(std::ostream& out)
{
    Engine& eng = Audio();
    auto strip = [&](const Strip& s) {
        char b[96];
        std::snprintf(b, sizeof b, "%.4f,%.3f,%d,%d,%d,%d", s.gain.load(), s.pan.load(), s.mute ? 1 : 0, s.solo ? 1 : 0, s.pre ? 1 : 0, s.route.load());
        return std::string(b);
    };
    out << "channels=";
    for (int c : UsedChannels()) out << (c == UsedChannels().front() ? "" : ",") << c + 1;
    out << "\n";
    for (int c = 0; c < kChannels; ++c) {
        writeInstrument(out, c, std::to_string(c + 1), ChannelUsed(c));
        out << "strip" << c + 1 << "=" << strip(eng.strip[c]) << "\n";
    }
    out << "buses=" << eng.Buses() << "\n";
    if (eng.masterPitch.load() != 0) out << "masterpitch=" << eng.masterPitch.load() << "\n";
    for (int b = 0; b < eng.Buses(); ++b) out << "bus" << b + 1 << "=" << strip(eng.bus[b]) << "\n";
    for (int c = 0; c < kChannels; ++c)
        if (std::any_of(std::begin(eng.strip[c].send), std::begin(eng.strip[c].send) + eng.Buses(), [](const auto& x) { return x.load() > 0; })) {
            out << "send" << c + 1 << "=";
            for (int b = 0; b < eng.Buses(); ++b) out << (b ? "," : "") << eng.strip[c].send[b].load();
            out << "\n";
        }
    for (int c = 0; c < kBusFx + eng.Buses(); ++c) writeChain(out, c, fxKey(c));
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
    auto gets = [&](const std::string& k, const std::string& def) { auto it = v.find(k); return it == v.end() || it->second.empty() ? def : it->second; };
    // settings first: the audio device starts after this, a new song takes the tempo
    st.confirmExit = geti("confirm_exit", 1) != 0;
    st.newSongBpm = std::clamp(geti("new_song_bpm", 120), 20, 300);
    st.uiScale = std::clamp(geti("ui_scale", 100), 50, 250) / 100.f;
    st.keyLayout = std::clamp(geti("keyboard_layout", 0), 0, 2);
    st.keyReverse = geti("keyboard_reverse", 0) != 0;
    st.keyQwertz = geti("keyboard_qwertz", 0) != 0;
    { // the default backdrop only when the setting is missing (an empty value is the user's "None")
        auto it = v.find("backdrop");
        st.backdrop = it == v.end() ? "Plastic-Dinner-Plate-1.JPG" : it->second;
    }
    st.backdropTint = geti("backdrop_tint", 0) != 0;
    st.language = gets("language", "en");
    Audio().SetDeviceOptions(gets("audio_device", "default"), std::clamp(geti("audio_buffer_ms", 20), 2, 500));
    Audio().SetMetronomeVolume(std::clamp(geti("metronome_volume", 70), 0, 100) / 100.f);
    { // the stylesheet follows when the window is loaded; saved by name ("colors"), older settings by number
        int cs = kSchemeHornet;
        const std::string name = gets("colors", "");
        const auto& names = ColorSchemeNames();
        for (int i = 0; i < int(names.size()); ++i)
            if (name == names[i]) cs = i;
        if (name.empty()) { // the old "color_scheme" number (0 the removed Default, 9 Hornet; 1-8 unchanged)
            const int old = geti("color_scheme", 0);
            if (old >= 1 && old <= 8) cs = old;
        }
        SetColorScheme(cs);
    }
    NewSong(true);
    st.octave = std::clamp(geti("octave", 4), 0, 8);
    st.velocity = std::clamp(geti("velocity", 100), 1, 127);
    st.kbAuto = geti("kb_auto", 1) != 0;
    st.kbChannel = std::clamp(geti("kb_channel", 1) - 1, 0, kChannels - 1);
    st.recLen = std::clamp(geti("rec_len", 16), 1, 256);
    st.recFirst = geti("rec_first_note", 1) != 0;
    st.recAuto = geti("rec_auto_play", 1) != 0;
    st.recLoop = geti("rec_loop", 1) != 0;
    st.recOverdub = geti("rec_overdub", 1) != 0;
    Midi().route = geti("midi_route", 0) ? MidiIn::Route::Multi : MidiIn::Route::Follow;
    st.songMode = geti("song_mode", 1) != 0;
    Audio().SetMetronome(geti("metronome", 0) != 0);
    st.autoNested = geti("auto_nested", 0) != 0;
}

void SaveSession()
{
    std::error_code ec;
    const fs::path p = sessionPath();
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p);
    if (!out) return;
    const AppState& st = State();
    out << "# Citrux preferences (songs are .dsong files: Open / Save Song)\n";
    out << "soundfont=" << Audio().DefaultSoundFont() << "\n"; // the default for new SoundFont channels
    out << "octave=" << st.octave << "\nvelocity=" << st.velocity << "\n";
    out << "kb_auto=" << (st.kbAuto ? 1 : 0) << "\nkb_channel=" << st.kbChannel + 1 << "\n";
    out << "rec_len=" << st.recLen << "\nrec_first_note=" << (st.recFirst ? 1 : 0) << "\nrec_auto_play=" << (st.recAuto ? 1 : 0)
        << "\nrec_loop=" << (st.recLoop ? 1 : 0) << "\nrec_overdub=" << (st.recOverdub ? 1 : 0) << "\n";
    out << "song_mode=" << (st.songMode ? 1 : 0) << "\n";
    out << "metronome=" << (Audio().Metronome() ? 1 : 0) << "\n";
    out << "auto_nested=" << (st.autoNested ? 1 : 0) << "\n";
    out << "midi_route=" << (Midi().route == MidiIn::Route::Multi ? 1 : 0) << "\n";
    out << "audio_device=" << Audio().Device() << "\naudio_buffer_ms=" << Audio().BufferMs() << "\n";
    out << "metronome_volume=" << int(std::lround(Audio().MetronomeVolume() * 100)) << "\n";
    out << "confirm_exit=" << (st.confirmExit ? 1 : 0) << "\nnew_song_bpm=" << st.newSongBpm << "\n";
    out << "ui_scale=" << int(std::lround(st.uiScale * 100)) << "\n";
    out << "colors=" << ColorSchemeNames()[size_t(ColorScheme())] << "\n";
    out << "keyboard_layout=" << st.keyLayout << "\nkeyboard_reverse=" << (st.keyReverse ? 1 : 0) << "\nkeyboard_qwertz=" << (st.keyQwertz ? 1 : 0) << "\n";
    out << "backdrop=" << st.backdrop << "\nbackdrop_tint=" << (st.backdropTint ? 1 : 0) << "\nlanguage=" << st.language << "\n";
}

/* ------------------------------------------------------------ song files */

std::string FindSoundFont(const std::string& path)
{
    std::error_code ec;
    if (path.empty() || fs::is_regular_file(path, ec)) return path;
    const fs::path name = fs::path(path).filename();
    const char* home = std::getenv("HOME");
    const std::string dirs[] = {State().root + "/resources/soundfonts", "/usr/share/sounds/sf2", "/usr/share/soundfonts",
                                "/usr/local/share/soundfonts", "/usr/local/share/sounds/sf2",
                                std::string(home ? home : "") + "/.local/share/soundfonts"};
    for (const auto& d : dirs)
        if (fs::is_regular_file(fs::path(d) / name, ec)) return (fs::path(d) / name).string();
    return path;
}

std::string SongsDir() { return UserFilesDir() + "/songs"; } // the user's songs (~/Documents/citrux-files/songs)
std::string ShippedSongsDir() { return State().root + "/resources/songs"; }
std::string ExportsDir() { return State().root + "/resources/exports"; }

std::string UserFilesDir()
{
    const char* home = std::getenv("HOME");
    return std::string(home && *home ? home : ".") + "/Documents/citrux-files";
}

std::vector<std::string> BackdropFiles()
{
    namespace fs = std::filesystem;
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(fs::path(State().root) / "resources" / "backdrops", ec)) {
        std::string ext = e.path().extension().string();
        for (char& c : ext) c = char(std::tolower((unsigned char)c));
        if (e.is_regular_file(ec) && (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".gif" || ext == ".bmp" || ext == ".tga"))
            out.push_back(e.path().filename().string());
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return std::tolower((unsigned char)x) < std::tolower((unsigned char)y); });
    });
    return out;
}

void ApplyBackdrop(Rml::ElementDocument* doc)
{
    Rml::Element* w = doc ? doc->GetElementById("workspace") : nullptr;
    if (!w) return;
    const std::string& b = State().backdrop;
    std::error_code ec;
    if (b.empty() || b.find('/') != std::string::npos || !std::filesystem::exists(State().root + "/resources/backdrops/" + b, ec)) {
        w->SetProperty("decorator", "none"); // None: the scheme's background color only
        return;
    }
    std::string deco = "image(../../resources/backdrops/" + b + " repeat)"; // tiled from the top left
    if (State().backdropTint) { // the scheme's background color over it, mostly opaque
        w->RemoveProperty("decorator");
        const Rml::Colourb c = w->GetProperty<Rml::Colourb>("background-color");
        char col[32];
        std::snprintf(col, sizeof col, "#%02x%02x%02xc0", c.red, c.green, c.blue);
        deco = "linear-gradient(180deg, " + std::string(col) + ", " + col + "), " + deco; // the first is drawn on top
    }
    w->SetProperty("decorator", deco);
}

std::vector<std::string> VocalVoiceFiles()
{
    namespace fs = std::filesystem;
    std::vector<std::string> out;
    std::error_code ec;
    for (const fs::path& dir : {fs::path(UserFilesDir()) / "voices", fs::path(State().root) / "resources" / "voices"})
        for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::string ext = it->path().extension().string();
            for (char& c : ext) c = char(std::tolower((unsigned char)c));
            // an MBROLA voice: a file without an extension (us1, de2...), not small; its readme and samples are not
            if (!ext.empty() || it->file_size(ec) < 100000) continue;
            out.push_back(it->path().string());
        }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return fs::path(a).filename() < fs::path(b).filename(); });
    return out;
}

bool SetVocalVoiceFile(int ch, const std::string& pathOrName)
{
    namespace fs = std::filesystem;
    std::string path = pathOrName;
    if (!path.empty() && path.find('/') == std::string::npos) // a name: the voice with that file name
        for (const std::string& f : VocalVoiceFiles())
            if (fs::path(f).filename() == path) { path = f; break; }
    std::string err;
    if (!Audio().SetVocalVoice(ch, path, err)) { State().notify(err); return false; }
    State().touch();
    return true;
}

void MakeUserFilesDir()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path user = UserFilesDir();
    fs::create_directories(user, ec);
    if (ec) { std::fprintf(stderr, "cannot create %s: %s\n", user.c_str(), ec.message().c_str()); return; }
    for (const auto& e : fs::directory_iterator(fs::path(State().root) / "resources", ec)) // resources/'s folders (not their contents)
        if (e.is_directory(ec)) fs::create_directories(user / e.path().filename(), ec);
    fs::create_directories(user / "voices", ec); // MBROLA voices for the Vocal instrument (not shipped: their licences)
    fs::create_directories(user / "squee", ec);  // the user's .syx program dumps for Squee (none shipped)
    fs::create_directories(user / "dx7", ec);    // the user's DX7 .syx banks for the FM instrument (resources/dx7 ships a public-domain collection)
}

std::string SongFilePath(const std::string& nameOrPath, bool forSave)
{
    std::string p = nameOrPath;
    if (fs::path(p).extension() != ".dsong") p += ".dsong";
    if (fs::path(p).is_absolute() || p.find('/') != std::string::npos) return p;
    // the user's folder; a name only the shipped songs have loads from there (saving one goes to the user's)
    const std::string user = SongsDir() + "/" + p, shipped = ShippedSongsDir() + "/" + p;
    std::error_code ec;
    return !forSave && !fs::exists(user, ec) && fs::exists(shipped, ec) ? shipped : user;
}

bool SaveSongFile(const std::string& path, std::string& error)
{
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp);
        if (!out) { error = "cannot write " + path; return false; }
        out << "# Citrux song: instruments, samples, effects and mixer, then the song after " << kSongMarker << "\n";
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
    if (!song.load(in)) { error = "not a Citrux song file: " + path; return false; }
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

/* ------------------------------------------------------------ blocks */

// A block (resources/presets/block/*.block): one channel's instrument and effects with one
// pattern. Dropped on the playlist it becomes a new channel, pattern and clip (no link after).
constexpr const char* kBlockMarker = "dsdaw2-block 1";

bool SaveBlockFile(const std::string& path, int patternId, std::string& error)
{
    AppState& st = State();
    const Pattern* p = st.song.findPattern(patternId);
    if (!p) { error = "no pattern in the piano roll"; return false; }
    std::ostringstream o;
    o << kBlockMarker << "\nname=" << p->name << "\nlength=" << p->length << "\nnotes=";
    for (size_t i = 0; i < p->notes.size(); ++i) {
        const Note& n = p->notes[i];
        o << (i ? ";" : "") << n.key << ":" << n.start << ":" << n.length << ":" << n.velocity;
    }
    o << "\n";
    writeInstrument(o, p->channel, "1", true); // the instrument and effects; no volume / pan
    writeChain(o, p->channel, "fx1");
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream out(path);
    if (!out || !(out << o.str())) { error = "can not write " + path; return false; }
    return true;
}

bool LoadBlockFile(const std::string& path, int track, double beat, std::string& error)
{
    AppState& st = State();
    Engine& eng = Audio();
    std::ifstream in(path);
    std::string first;
    if (!in || !std::getline(in, first)) { error = "can not read " + path; return false; }
    if (first.rfind("dsdaw2-block", 0) != 0) { error = fs::path(path).filename().string() + " is not a block"; return false; }
    const Values v = readValues(in);
    int ch = -1;
    for (int c = 0; c < kChannels && ch < 0; ++c)
        if (!st.used[size_t(c)]) ch = c;
    if (ch < 0) { error = "all 32 channels are in use"; return false; }
    // a clean channel, then the block's instrument and effects
    eng.AllNotesOff();
    eng.ClearFx(ch);
    Strip& s = eng.strip[ch];
    s.gain = 1.f; s.pan = 0.f; s.mute = false; s.solo = false; s.pre = false; s.route = -1;
    for (auto& x : s.send) x = 0.f;
    eng.sampler[ch].Reset();
    eng.ClearSample(ch);
    eng.SetSlices(ch, nullptr);
    eng.ClearChannelSoundFont(ch);
    if (eng.IsSynth(ch)) eng.SetProgram(ch, 0, 0); // a synth left on the free slot goes
    applyInstrument(v, ch, "1");
    applyChain(v, ch, "fx1");
    UseChannel(ch);
    // its pattern and a clip where it was dropped
    Pattern& p = st.song.addPattern(ch);
    if (auto it = v.find("name"); it != v.end() && !it->second.empty()) p.name = it->second;
    else p.name = fs::path(path).stem().string();
    if (auto it = v.find("length"); it != v.end()) p.length = std::clamp(std::atof(it->second.c_str()), .25, 1024.0);
    if (auto it = v.find("notes"); it != v.end()) {
        std::stringstream ns(it->second);
        for (std::string item; std::getline(ns, item, ';');) {
            double x[4] = {60, 0, 1, 100};
            std::stringstream is(item);
            int k = 0;
            for (std::string part; k < 4 && std::getline(is, part, ':'); ++k) x[k] = std::atof(part.c_str());
            if (k < 3) continue;
            Note n;
            n.id = st.song.newId();
            n.key = std::clamp(int(x[0]), 0, 127);
            n.start = std::max(0.0, x[1]);
            n.length = std::max(1.0 / 64, x[2]);
            n.velocity = std::clamp(int(x[3]), 1, 127);
            p.notes.push_back(n);
        }
    }
    const int pid = p.id;
    const double len = p.length;
    st.song.clips.push_back({st.song.newId(), std::clamp(track, 0, int(st.song.tracks.size()) - 1), pid, std::max(0.0, beat), len, false});
    ++st.sfRevision;
    st.selectPattern(pid);
    st.touch();
    return true;
}

static int addClipChannel(const std::string& path, std::string& error);

// interleaved float audio -> a 24-bit PCM WAV
static bool writeWav24(const std::string& path, const std::vector<float>& data, int channels, int rate, std::string& error)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { error = "can not write " + path; return false; }
    const size_t frames = data.size() / size_t(std::max(1, channels));
    const uint16_t ch = uint16_t(channels), bits = 24, format = 1, align = uint16_t(ch * bits / 8);
    const uint32_t r = uint32_t(rate), byteRate = r * align, fmtLen = 16, dataBytes = uint32_t(frames * align), riff = 36 + dataBytes;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmtLen, 4, 1, f); std::fwrite(&format, 2, 1, f); std::fwrite(&ch, 2, 1, f);
    std::fwrite(&r, 4, 1, f); std::fwrite(&byteRate, 4, 1, f); std::fwrite(&align, 2, 1, f); std::fwrite(&bits, 2, 1, f);
    std::fwrite("data", 1, 4, f); std::fwrite(&dataBytes, 4, 1, f);
    std::vector<uint8_t> bytes;
    bytes.reserve(frames * align);
    for (size_t i = 0; i < frames * ch; ++i) {
        const int32_t v = int32_t(std::lround(std::clamp(data[i], -1.f, 1.f) * 8388607.f));
        bytes.push_back(uint8_t(v & 255));
        bytes.push_back(uint8_t((v >> 8) & 255));
        bytes.push_back(uint8_t((v >> 16) & 255));
    }
    std::fwrite(bytes.data(), 1, bytes.size(), f);
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) error = "writing " + path + " failed";
    return ok;
}

// a clip's audio after an edit (fade / delete), into a file: the user's own one changed in place,
// else an edited copy (shipped samples stay as they are); the clip plays it, its settings kept
static bool saveClipEdit(int ch, const SampleData& smp, const std::vector<float>& data, std::string& error);

bool FadeClipRange(int ch, float a, float b, bool fadeIn, std::string& error)
{
    Engine& eng = Audio();
    auto smp = eng.IsSampler(ch) ? eng.ChannelSample(ch) : nullptr; // (an Audio Clip or a Sampler)
    if (!smp || smp->frames < 2) { error = "no sample"; return false; }
    a = std::clamp(a, 0.f, 1.f);
    b = std::clamp(b, a, 1.f);
    const size_t f0 = size_t(a * float(smp->frames)), f1 = std::max(f0 + 1, size_t(b * float(smp->frames)));
    std::vector<float> data = smp->data;
    const size_t chs = size_t(smp->channels);
    for (size_t f = f0; f < f1 && f < smp->frames; ++f) { // a straight line from / to silence over the range
        const float t = float(f - f0) / float(std::max<size_t>(1, f1 - f0 - 1));
        const float g = fadeIn ? t : 1 - t;
        for (size_t c = 0; c < chs; ++c) data[f * chs + c] *= g;
    }
    return saveClipEdit(ch, *smp, data, error);
}

bool NormalizeClipRange(int ch, float a, float b, std::string& error)
{
    Engine& eng = Audio();
    auto smp = eng.IsSampler(ch) ? eng.ChannelSample(ch) : nullptr; // (an Audio Clip or a Sampler)
    if (!smp || smp->frames < 2) { error = "no sample"; return false; }
    if (a < 0 || b <= a) { a = 0; b = 1; } // nothing selected: all of it
    a = std::clamp(a, 0.f, 1.f);
    b = std::clamp(b, a, 1.f);
    const size_t n = smp->frames, chs = size_t(smp->channels);
    const size_t f0 = std::min(n, size_t(a * float(n))), f1 = std::min(n, std::max(f0 + 1, size_t(b * float(n))));
    float peak = 0;
    for (size_t i = f0 * chs; i < f1 * chs; ++i) peak = std::max(peak, std::fabs(smp->data[i]));
    if (peak < 1e-6f) { error = "that part is silent"; return false; }
    const float gain = std::pow(10.f, -.1f / 20.f) / peak; // the loudest peak to -0.1 dBFS
    std::vector<float> data = smp->data;
    for (size_t i = f0 * chs; i < f1 * chs; ++i) data[i] *= gain;
    return saveClipEdit(ch, *smp, data, error);
}

bool DeleteClipRange(int ch, float a, float b, std::string& error)
{
    Engine& eng = Audio();
    auto smp = eng.IsSampler(ch) ? eng.ChannelSample(ch) : nullptr; // (an Audio Clip or a Sampler)
    if (!smp || smp->frames < 2) { error = "no sample"; return false; }
    a = std::clamp(a, 0.f, 1.f);
    b = std::clamp(b, a, 1.f);
    const size_t n = smp->frames, chs = size_t(smp->channels);
    const size_t f0 = std::min(n, size_t(a * float(n))), f1 = std::min(n, std::max(f0 + 1, size_t(b * float(n))));
    const size_t cut = f1 - f0;
    if (cut >= n - 1) { error = "that is all of the sound: nothing would be left"; return false; }
    std::vector<float> data;
    data.reserve((n - cut) * chs);
    data.insert(data.end(), smp->data.begin(), smp->data.begin() + long(f0 * chs));
    data.insert(data.end(), smp->data.begin() + long(f1 * chs), smp->data.end());
    // Start / End keep pointing at the same sound (shifted by the cut; inside it: where it was)
    SamplerParams& p = eng.sampler[ch];
    const double nn = double(n - cut);
    auto remap = [&](float v) {
        const double f = double(v) * double(n);
        const double g = f <= double(f0) ? f : f >= double(f1) ? f - double(cut) : double(f0);
        return float(std::clamp(g / nn, 0.0, 1.0));
    };
    const float ns = remap(p.start.load()), ne = remap(p.end.load());
    if (!saveClipEdit(ch, *smp, data, error)) return false;
    p.start = ns;
    p.end = std::max(ne, ns + .001f);
    SyncClipPattern(ch); // the playlist clips: the new length
    State().touch();
    return true;
}

static bool saveClipEdit(int ch, const SampleData& smpRef, const std::vector<float>& data, std::string& error)
{
    namespace fs = std::filesystem;
    Engine& eng = Audio();
    const SampleData* smp = &smpRef;
    const size_t chs = size_t(smp->channels);
    // the user's own file: changed in place; else an edited copy (shipped samples stay as they are)
    const std::string user = UserFilesDir() + "/";
    std::string path = smp->path;
    if (path.rfind(user, 0) != 0) {
        const fs::path dir = fs::path(UserFilesDir()) / "samples" / "edited";
        std::error_code ec;
        fs::create_directories(dir, ec);
        const std::string stem = fs::path(smp->path).stem().string();
        path = (dir / (stem + ".wav")).string();
        for (int n = 2; fs::exists(path, ec); ++n) path = (dir / (stem + "_" + std::to_string(n) + ".wav")).string();
    } else if (fs::path(path).extension() != ".wav" && fs::path(path).extension() != ".WAV") { // (a FLAC of the user's: a WAV beside it)
        path = (fs::path(path).parent_path() / (fs::path(path).stem().string() + ".wav")).string();
    }
    if (!writeWav24(path, data, int(chs), smp->rate, error)) return false;
    if (!eng.LoadSample(ch, path, error)) return false; // (its settings stay)
    SyncClipPattern(ch);
    State().touch();
    return true;
}

namespace {
std::vector<float> gTake;
bool gTakeOn = false;
}

void ClipRecStart()
{
    gTake.clear();
    Audio().StartCapture();
    gTakeOn = true;
}

void ClipRecPoll()
{
    if (gTakeOn) Audio().DrainCapture(gTake);
}

std::string ClipRecStop(std::string& error)
{
    if (!gTakeOn) { error = "not recording"; return ""; }
    Audio().StopCapture();
    Audio().DrainCapture(gTake); // the last blocks
    gTakeOn = false;
    const std::string name = AddRecordedClip(gTake, error);
    gTake.clear();
    return name;
}

bool ClipRecording() { return gTakeOn; }
double ClipRecSeconds() { return double(gTake.size() / 2) / std::max(1, Audio().SampleRate()); }

std::string AddRecordedClip(const std::vector<float>& lr, std::string& error)
{
    namespace fs = std::filesystem;
    const size_t frames = lr.size() / 2;
    if (frames == 0) { error = "nothing was recorded"; return ""; }
    const int rate = Audio().SampleRate();
    // the next number after the highest clip_N.wav there
    const fs::path dir = fs::path(UserFilesDir()) / "samples" / "recordings";
    std::error_code ec;
    fs::create_directories(dir, ec);
    int next = 1;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        const std::string stem = e.path().stem().string();
        if (stem.rfind("clip_", 0) == 0 && e.path().extension() == ".wav") next = std::max(next, std::atoi(stem.c_str() + 5) + 1);
    }
    const std::string name = "clip_" + std::to_string(next);
    const fs::path path = dir / (name + ".wav");
    if (!writeWav24(path.string(), lr, 2, rate, error)) return "";
    if (addClipChannel(path.string(), error) < 0) return ""; // an Audio Clip (not put on the playlist: drag it there)
    return name;
}

// a new Audio Clip channel playing that file (its pattern: one note as long as the sample); -1: error
static int addClipChannel(const std::string& path, std::string& error)
{
    AppState& st = State();
    Engine& eng = Audio();
    int ch = -1;
    for (int c = 0; c < kChannels && ch < 0; ++c)
        if (!st.used[size_t(c)]) ch = c;
    if (ch < 0) { error = "all 32 channels are in use"; return -1; }
    eng.ClearFx(ch);
    Strip& s = eng.strip[ch];
    s.gain = 1.f; s.pan = 0.f; s.mute = false; s.solo = false; s.pre = false; s.route = -1;
    for (auto& x : s.send) x = 0.f;
    setInstrument(ch, Instrument::PlaylistSample); // (its route: the master)
    if (!eng.LoadSample(ch, path, error)) return -1;
    UseChannel(ch);
    SyncClipPattern(ch);
    st.clipSel = ch; // the new clip: selected in the Audio Clips window
    st.touch();
    return ch;
}

bool SendClipToPlaylist(int ch, double beat, std::string& error)
{
    AppState& st = State();
    if (!IsClipChannel(ch)) { error = "not an audio clip"; return false; }
    Pattern* p = nullptr;
    for (Pattern& x : st.song.patterns)
        if (x.channel == ch) { p = &x; break; }
    if (!p) { error = "the audio clip has no pattern"; return false; }
    beat = std::max(0.0, beat);
    int track = 0;
    bool found = false;
    for (int t = 0; t < int(st.song.tracks.size()) && !found; ++t) { // the first track with nothing there
        bool busy = false;
        for (const Clip& c : st.song.clips)
            busy |= c.track == t && c.start < beat + p->length && beat < c.start + c.length;
        if (!busy) { track = t; found = true; }
    }
    if (!found) { error = "every track is busy there"; return false; }
    st.song.clips.push_back({st.song.newId(), track, p->id, beat, p->length, false});
    st.touch();
    return true;
}

bool AddPlaylistSample(const std::string& path, int track, double beat, std::string& error)
{
    AppState& st = State();
    const int ch = addClipChannel(path, error);
    if (ch < 0) return false;
    Pattern* p = nullptr;
    for (Pattern& x : st.song.patterns)
        if (x.channel == ch) { p = &x; break; }
    if (!p) { error = "no pattern"; return false; }
    st.song.clips.push_back({st.song.newId(), std::clamp(track, 0, int(st.song.tracks.size()) - 1), p->id, std::max(0.0, beat), p->length, false});
    st.touch(); // (the selection stays: the new clip shows in the Audio Clips window)
    return true;
}

} // namespace daw
