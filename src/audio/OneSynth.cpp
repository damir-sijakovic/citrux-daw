// One: the wrapper around oxo_synth2's engine (built as C++20, see the Makefile).
#include "audio/OneSynth.h"

#include "InitPatch.hpp"
#include "ParamFormat.hpp"
#include "Sy1Codec.hpp"
#include "Synth.hpp"
#include "TextEncoding.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iconv.h>
#include <sstream>

namespace daw {

namespace s2 = oxo::s2;

namespace {

// Our row for each of the engine's parameters: name, kind, choices (a choice's index = the value
// minus the engine's minimum), the tab.
struct Def {
    const char* name;
    ParamInfo::Kind kind;
    std::vector<const char*> choices;
};

std::vector<std::string>& labelStore() { static std::vector<std::string> s; return s; }

// note values for the arpeggiator's step and the delay's time
std::vector<const char*> divisions(bool delay)
{
    std::vector<const char*> v;
    auto& store = labelStore();
    store.reserve(64);
    const int n = delay ? 20 : 19;
    for (int i = 0; i < n; ++i) {
        store.push_back(delay ? s2::FormatParam(s2::kDelayTime, i) : s2::FormatParam(s2::kArpBeat, i));
        v.push_back(store.back().c_str());
    }
    return v;
}

const std::vector<Def>& defs()
{
    using K = ParamInfo::Kind;
    static const std::vector<Def> d = [] {
        std::vector<Def> v(OneParams::kCount, Def{"", K::Linear, {}});
        auto set = [&](int i, const char* name, K kind = K::Linear, std::vector<const char*> ch = {}) { v[size_t(i)] = {name, kind, std::move(ch)}; };
        set(s2::kOsc1Shape, "Osc 1 wave", K::Choice, {"Sine", "Saw", "Pulse", "Triangle"});
        set(s2::kOsc2Shape, "Osc 2 wave", K::Choice, {"Saw", "Pulse", "Triangle", "Noise"});
        set(s2::kOsc2Pitch, "Osc 2 pitch");
        set(s2::kOsc2Fine, "Osc 2 fine");
        set(s2::kOsc2KbdTrack, "Osc 2 key track", K::Toggle);
        set(s2::kOscMix, "Osc mix");
        set(s2::kOsc2Sync, "Sync", K::Toggle);
        set(s2::kOsc2Ring, "Ring mod", K::Toggle);
        set(s2::kOscPulseWidth, "Pulse width");
        set(s2::kOscKeyShift, "Key shift");
        set(s2::kModEnvOn, "Mod env", K::Toggle);
        set(s2::kModEnvAmount, "Mod env amount");
        set(s2::kModEnvAttack, "Mod env attack");
        set(s2::kModEnvDecay, "Mod env decay");
        set(s2::kFilterType, "Filter type", K::Choice, {"LP 12", "LP 24", "HP 12", "BP 12", "LP DL"});
        set(s2::kFilterAttack, "Filter attack");
        set(s2::kFilterDecay, "Filter decay");
        set(s2::kFilterSustain, "Filter sustain");
        set(s2::kFilterRelease, "Filter release");
        set(s2::kFilterFreq, "Cutoff");
        set(s2::kFilterRes, "Resonance");
        set(s2::kFilterAmount, "Filter env amount");
        set(s2::kFilterKbdTrack, "Filter key track");
        set(s2::kFilterSat, "Saturation");
        set(s2::kFilterVelSwitch, "Velocity to env", K::Toggle);
        set(s2::kAmpAttack, "Amp attack");
        set(s2::kAmpDecay, "Amp decay");
        set(s2::kAmpSustain, "Amp sustain");
        set(s2::kAmpRelease, "Amp release");
        set(s2::kAmpGain, "Amp gain");
        set(s2::kAmpVelSens, "Amp velocity");
        set(s2::kArpType, "Arp order", K::Choice, {"Up & down", "Up", "Down", "Random"});
        set(s2::kArpOctRange, "Arp range", K::Choice, {"1 oct", "2 oct", "3 oct", "4 oct"});
        set(s2::kArpBeat, "Arp step", K::Choice, divisions(false));
        set(s2::kArpGate, "Arp gate");
        set(s2::kDelayTime, "Delay time", K::Choice, divisions(true));
        set(s2::kDelayFeedback, "Delay feedback");
        set(s2::kDelayDryWet, "Delay mix");
        set(s2::kPlayMode, "Play mode", K::Choice, {"Poly", "Mono", "Legato"});
        set(s2::kPortaTime, "Portamento");
        set(s2::kBendRange, "Bend range");
        set(s2::kLfo1Dest, "LFO 1 to", K::Choice, {"Osc 2", "Osc 1+2", "Filter", "Amp", "Pulse width", "FM", "Pan"});
        set(s2::kLfo1Type, "LFO 1 wave", K::Choice, {"Saw", "Triangle", "Square", "Random S&H", "Random smooth", "Sine"});
        set(s2::kLfo1Speed, "LFO 1 speed");
        set(s2::kLfo1Depth, "LFO 1 depth");
        set(s2::kOsc1FM, "Osc 1 FM");
        set(s2::kLfo2Dest, "LFO 2 to", K::Choice, {"Osc 2", "Osc 1+2", "Filter", "Amp", "Pulse width", "FM", "Pan"});
        set(s2::kLfo2Type, "LFO 2 wave", K::Choice, {"Saw", "Triangle", "Square", "Random S&H", "Random smooth", "Sine"});
        set(s2::kLfo2Speed, "LFO 2 speed");
        set(s2::kLfo2Depth, "LFO 2 depth");
        set(s2::kWheelSpeedSens, "Ctrl 1 amount");
        set(s2::kWheelAmountSens, "Ctrl 2 amount");
        set(s2::kChorusTime, "Chorus time");
        set(s2::kChorusDepth, "Chorus depth");
        set(s2::kChorusRate, "Chorus rate");
        set(s2::kChorusFeedback, "Chorus feedback");
        set(s2::kChorusLevel, "Chorus level");
        set(s2::kLfo1On, "LFO 1", K::Toggle);
        set(s2::kLfo2On, "LFO 2", K::Toggle);
        set(s2::kArpOn, "Arpeggiator", K::Toggle);
        set(s2::kEqTone, "EQ tone");
        set(s2::kEqFreq, "EQ freq");
        set(s2::kEqLevel, "EQ level");
        set(s2::kEqQ, "EQ Q");
        set(s2::kChorusType, "Chorus type", K::Choice, {"x1", "x2", "x2 (b)", "x4"});
        set(s2::kDelayOn, "Delay", K::Toggle);
        set(s2::kChorusOn, "Chorus", K::Toggle);
        set(s2::kLfo1TempoSync, "LFO 1 tempo sync", K::Toggle);
        set(s2::kLfo1KeySync, "LFO 1 key sync", K::Toggle);
        set(s2::kLfo2TempoSync, "LFO 2 tempo sync", K::Toggle);
        set(s2::kLfo2KeySync, "LFO 2 key sync", K::Toggle);
        set(s2::kModEnvDest, "Mod env to", K::Choice, {"Osc 2 pitch", "FM", "Pulse width"});
        set(s2::kOscFineTune, "Fine tune");
        set(s2::kUnisonOn, "Unison", K::Toggle);
        set(s2::kPortaAuto, "Porta auto", K::Toggle);
        set(s2::kUnisonDetune, "Unison detune");
        set(s2::kOsc1Detune, "Osc 1 detune");
        set(s2::kEffectOn, "Effect", K::Toggle);
        set(s2::kEffectType, "Effect type", K::Choice,
            {"Distortion 1", "Distortion 2", "Digital dist", "Decimator", "Ring mod", "Compressor", "Phaser 1", "Phaser 2", "Phaser 3", "Phaser 4"});
        set(s2::kEffectCtrl1, "Effect ctrl 1");
        set(s2::kEffectCtrl2, "Effect ctrl 2");
        set(s2::kEffectLevel, "Effect level");
        set(s2::kDelayType, "Delay type", K::Choice, {"Stereo", "Cross", "Ping-pong"});
        set(s2::kDelaySpread, "Delay spread");
        set(s2::kUnisonPan, "Unison pan spread");
        set(s2::kUnisonPitch, "Unison pitch");
        set(s2::kCtrlSrc1, "Ctrl 1 source", K::Hidden);
        set(s2::kCtrlAssign1, "Ctrl 1 target", K::Hidden);
        set(s2::kCtrlSrc2, "Ctrl 2 source", K::Hidden);
        set(s2::kCtrlAssign2, "Ctrl 2 target", K::Hidden);
        set(s2::kPan, "Pan");
        set(s2::kOscPhase, "Osc phase");
        set(s2::kUnisonPhase, "Unison phase");
        set(s2::kUnisonVoices, "Unison voices");
        set(s2::kPolyphony, "Polyphony");
        set(s2::kSubGain, "Sub level");
        set(s2::kSubShape, "Sub wave", K::Choice, {"Sine", "Triangle", "Saw", "Square"});
        set(s2::kSubOctave, "Sub octave", K::Choice, {"0 oct", "-1 oct"});
        set(s2::kDelayTone, "Delay tone");
        set(OneParams::kVolume, "Volume");
        return v;
    }();
    return d;
}

int offsetOf(int i) // our value + this = the engine's
{
    if (i >= OneParams::kPatch) return 0;
    return defs()[size_t(i)].kind == ParamInfo::Kind::Choice ? s2::kParams[size_t(i)].min : 0;
}

} // namespace

const std::vector<ParamInfo>& OneParams::Params()
{
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v;
        for (int i = 0; i < kCount; ++i) {
            const Def& d = defs()[size_t(i)];
            const s2::ParamInfo& e = s2::Info(i == kVolume ? s2::kVolumeParamId : i);
            const int off = offsetOf(i);
            ParamInfo p{d.name, d.kind, float(e.min - off), float(e.max - off), float((i == kVolume ? e.def : s2::kInitPatchValues[size_t(i)]) - off), ""};
            p.choices = d.choices;
            v.push_back(p);
        }
        return v;
    }();
    return ps;
}

const std::vector<OneParams::Row>& OneParams::Layout()
{
    static const std::vector<Row> rows = [] {
        std::vector<Row> v;
        auto add = [&](int tab, const char* heading, std::initializer_list<int> ps) {
            if (heading) v.push_back({tab, heading, -1});
            for (int p : ps) v.push_back({tab, nullptr, p});
        };
        add(0, "Osc 1", {s2::kOsc1Shape, s2::kOsc1Detune, s2::kOsc1FM, s2::kSubGain, s2::kSubShape, s2::kSubOctave});
        add(0, "Osc 2", {s2::kOsc2Shape, s2::kOsc2Pitch, s2::kOsc2Fine, s2::kOsc2KbdTrack, s2::kOsc2Sync, s2::kOsc2Ring});
        add(0, "Both", {s2::kOscMix, s2::kOscPulseWidth, s2::kOscKeyShift, s2::kOscFineTune, s2::kOscPhase});
        add(1, nullptr, {s2::kFilterType, s2::kFilterFreq, s2::kFilterRes, s2::kFilterAmount, s2::kFilterKbdTrack, s2::kFilterSat, s2::kFilterVelSwitch});
        add(1, "Envelope", {s2::kFilterAttack, s2::kFilterDecay, s2::kFilterSustain, s2::kFilterRelease});
        add(2, nullptr, {s2::kAmpAttack, s2::kAmpDecay, s2::kAmpSustain, s2::kAmpRelease, s2::kAmpGain, s2::kAmpVelSens, s2::kPan, kVolume});
        add(3, "Mod envelope", {s2::kModEnvOn, s2::kModEnvDest, s2::kModEnvAmount, s2::kModEnvAttack, s2::kModEnvDecay});
        add(3, "LFO 1", {s2::kLfo1On, s2::kLfo1Dest, s2::kLfo1Type, s2::kLfo1Speed, s2::kLfo1Depth, s2::kLfo1TempoSync, s2::kLfo1KeySync});
        add(3, "LFO 2", {s2::kLfo2On, s2::kLfo2Dest, s2::kLfo2Type, s2::kLfo2Speed, s2::kLfo2Depth, s2::kLfo2TempoSync, s2::kLfo2KeySync});
        add(4, nullptr, {s2::kPlayMode, s2::kPolyphony, s2::kPortaTime, s2::kPortaAuto, s2::kBendRange});
        add(4, "Unison", {s2::kUnisonOn, s2::kUnisonVoices, s2::kUnisonDetune, s2::kUnisonPan, s2::kUnisonPitch, s2::kUnisonPhase});
        add(4, "Arpeggiator", {s2::kArpOn, s2::kArpType, s2::kArpOctRange, s2::kArpBeat, s2::kArpGate});
        add(4, "Mod wheel", {s2::kWheelSpeedSens, s2::kWheelAmountSens});
        add(5, "Effect", {s2::kEffectOn, s2::kEffectType, s2::kEffectCtrl1, s2::kEffectCtrl2, s2::kEffectLevel});
        add(5, "EQ", {s2::kEqTone, s2::kEqFreq, s2::kEqLevel, s2::kEqQ});
        add(5, "Delay", {s2::kDelayOn, s2::kDelayType, s2::kDelayTime, s2::kDelaySpread, s2::kDelayFeedback, s2::kDelayTone, s2::kDelayDryWet});
        add(5, "Chorus", {s2::kChorusOn, s2::kChorusType, s2::kChorusTime, s2::kChorusDepth, s2::kChorusRate, s2::kChorusFeedback, s2::kChorusLevel});
        return v;
    }();
    return rows;
}

bool OneParams::Automatable(int i)
{
    if (i == kVolume) return true;
    return i >= 0 && i < kPatch && s2::kParams[size_t(i)].automatable && defs()[size_t(i)].kind != ParamInfo::Kind::Hidden;
}

void OneParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    p_[i].store(std::clamp(std::round(v), p.min, p.max), std::memory_order_relaxed);
}

void OneParams::Reset()
{
    for (int i = 0; i < kPatch; ++i) SetNative(i, s2::kInitPatchValues[size_t(i)]);
    SetNative(kVolume, s2::kVolumeParam.def);
    patchName = "INIT";
    patchFile.clear();
    PatchLoaded();
}

int OneParams::Native(int i) const { return int(std::lround(Get(i))) + offsetOf(i); }
void OneParams::SetNative(int i, int v) { Set(i, float(v - offsetOf(i))); }

std::string OneParams::Text(int i, float v) const
{
    const int n = int(std::lround(v)) + offsetOf(i);
    if (i == kVolume) return s2::FormatParam(s2::kVolumeParamId, n);
    const ParamInfo& p = Params()[size_t(i)];
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) return FormatParam(p, v);
    const int sync = s2::TempoSyncSwitch(i);
    return s2::FormatParam(i, n, sync >= 0 && Native(sync) != 0, Native(s2::kEffectType));
}

std::string OneParams::Name(int i) const
{
    if (i >= s2::kEffectCtrl1 && i <= s2::kEffectLevel) { // after what they do in this effect
        std::string s = std::string("Effect: ") + s2::DisplayName(i, Native(s2::kEffectType));
        return s;
    }
    return Params()[size_t(std::clamp(i, 0, kCount - 1))].name;
}

bool OneParams::LoadSy1(const std::string& path, std::string& err)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = "cannot open " + path; return false; }
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string text = ss.str();
    if (text.find(',') == std::string::npos) { err = path + " is not a .sy1 patch"; return false; }
    const s2::Sy1Patch p = s2::ParseSy1(text);
    for (int i = 0; i < kPatch; ++i) SetNative(i, p.values[size_t(i)]);
    patchName = p.name.empty() ? "untitled" : Sy1NameToUtf8(p.name);
    while (!patchName.empty() && (patchName.back() == ' ' || patchName.back() == '\t')) patchName.pop_back();
    patchFile = path;
    PatchLoaded();
    return true;
}

bool OneParams::SaveSy1(const std::string& path, std::string& err) const
{
    s2::Sy1Patch p;
    p.name = patchName;
    p.version = 112;
    for (int i = 0; i < kPatch; ++i) p.values[size_t(i)] = Native(i);
    std::ofstream f(path, std::ios::binary);
    if (!f) { err = "cannot write " + path; return false; }
    f << s2::WriteSy1(p);
    return bool(f);
}

// --- banks ---------------------------------------------------------------------------------

std::string Sy1NameToUtf8(const std::string& raw)
{
    if (s2::IsUtf8(raw)) return raw;
    // Japanese banks: Shift-JIS (CP932); strict, so other text falls through to Windows-1252
    if (iconv_t cd = iconv_open("UTF-8", "CP932"); cd != iconv_t(-1)) {
        std::string in = raw, out(raw.size() * 3 + 4, '\0');
        char* ip = in.data();
        char* op = out.data();
        size_t il = in.size(), ol = out.size();
        const size_t r = iconv(cd, &ip, &il, &op, &ol);
        iconv_close(cd);
        if (r != size_t(-1) && il == 0) {
            out.resize(out.size() - ol);
            return out;
        }
    }
    return s2::Cp1252ToUtf8(raw);
}

std::string Sy1PatchName(const std::string& path)
{
    std::ifstream f(path, std::ios::binary);
    std::string line;
    std::getline(f, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
    return line.empty() ? std::filesystem::path(path).stem().string() : Sy1NameToUtf8(line);
}

std::vector<Sy1Bank> FindSy1Banks(const std::vector<std::string>& roots)
{
    namespace fs = std::filesystem;
    std::vector<Sy1Bank> out;
    for (const std::string& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) continue;
        std::vector<Sy1Bank> found;
        auto scan = [&](const fs::path& dir) {
            Sy1Bank b;
            for (const auto& f : fs::directory_iterator(dir, ec)) {
                std::string ext = f.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                if (ext == ".sy1" && f.is_regular_file(ec)) b.files.push_back(f.path().string());
            }
            if (b.files.empty()) return;
            std::sort(b.files.begin(), b.files.end());
            const fs::path rel = fs::relative(dir, root, ec);
            b.name = rel.empty() || rel == "." ? fs::path(root).filename().string() : rel.string();
            found.push_back(std::move(b));
        };
        scan(root);
        for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec); it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_directory(ec)) scan(it->path());
        std::sort(found.begin(), found.end(), [](const Sy1Bank& a, const Sy1Bank& b) { return a.name < b.name; });
        out.insert(out.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
    }
    return out;
}

// --- the synth -------------------------------------------------------------------------------

struct OneSynth::Impl {
    s2::Synth synth;
    int rate = 0;
    int applied[OneParams::kCount];
    uint32_t patchRev = ~0u;
    int tail = 0; // after the last voice: frames the delay / chorus still ring
    // keys down, and a note-on the engine has not started yet (it starts voices in its next render;
    // the arpeggiator plays held keys between its steps): the channel keeps rendering meanwhile
    bool held[128] = {};
    bool fresh = false;
    float left[512], right[512];
    Impl() { std::fill(std::begin(applied), std::end(applied), INT32_MIN); }
};

OneSynth::~OneSynth() { delete impl_.load(); }

void OneSynth::Start(int rate)
{
    if (impl_.load()) return;
    auto* m = new Impl;
    m->rate = rate > 0 ? rate : 48000;
    m->synth.SetSampleRate(m->rate);
    impl_.store(m);
}

void OneSynth::NoteOn(int key, float velocity)
{
    if (Impl* m = impl_.load(std::memory_order_acquire)) {
        m->synth.NoteOn(key, std::clamp(int(std::lround(velocity * 127)), 1, 127));
        m->held[key & 127] = true;
        m->fresh = true;
    }
}

void OneSynth::NoteOff(int key)
{
    if (Impl* m = impl_.load(std::memory_order_acquire)) {
        m->synth.NoteOff(key);
        m->held[key & 127] = false;
    }
}

void OneSynth::ReleaseAll()
{
    if (Impl* m = impl_.load(std::memory_order_acquire)) {
        m->synth.AllNotesOff(false);
        std::fill(std::begin(m->held), std::end(m->held), false);
    }
}

void OneSynth::Kill()
{
    if (Impl* m = impl_.load(std::memory_order_acquire)) {
        m->synth.Panic();
        m->tail = 0;
        m->fresh = false;
        std::fill(std::begin(m->held), std::end(m->held), false);
    }
}

void OneSynth::Control(int cc, int value)
{
    if (Impl* m = impl_.load(std::memory_order_acquire)) {
        m->synth.ControlChange(cc, value);
        if (cc == 120 || cc == 123) std::fill(std::begin(m->held), std::end(m->held), false);
    }
}

int OneSynth::Active() const
{
    const Impl* m = impl_.load(std::memory_order_acquire);
    if (!m) return 0;
    const uint64_t s = m->synth.VoiceStates();
    int n = 0;
    for (int i = 0; i < 32; ++i) n += ((s >> (2 * i)) & 3) != 0;
    if (n) return n;
    return m->fresh || m->tail > 0 || std::find(std::begin(m->held), std::end(m->held), true) != std::end(m->held) ? 1 : 0;
}

void OneSynth::Render(float* out, int frames, int rate, double bpm, double beat, bool playing)
{
    Impl* m = impl_.load(std::memory_order_acquire);
    if (!m || !params_) return;
    s2::Synth& s = m->synth;
    if (rate != m->rate) { m->rate = rate; s.SetSampleRate(rate); }
    // the settings that changed since the last block (a whole new patch: switched smoothly)
    const OneParams& p = *params_;
    if (const uint32_t rev = p.PatchRevision(); rev != m->patchRev) {
        if (m->patchRev != ~0u) { s.BeginPatchChange(); s.ClearDelay(); }
        m->patchRev = rev;
    }
    for (int i = 0; i < OneParams::kCount; ++i) {
        const int v = p.Native(i);
        if (v == m->applied[i]) continue;
        m->applied[i] = v;
        if (i == OneParams::kVolume) s.SetVolume(v);
        else s.SetParam(i, v);
    }
    if (bend_ != sentBend_) {
        sentBend_ = bend_;
        s.PitchBend(std::clamp(int(std::lround(8192 + std::clamp(bend_, -1.f, 1.f) * 8191)), 0, 16383));
    }
    s.SetTransport(bpm, beat, playing);
    m->fresh = false;
    for (int pos = 0; pos < frames;) {
        const int n = std::min(frames - pos, 512);
        s.BeginBlock(n);
        s.Render(m->left, m->right, n);
        for (int i = 0; i < n; ++i) {
            out[2 * (pos + i)] += m->left[i];
            out[2 * (pos + i) + 1] += m->right[i];
        }
        pos += n;
    }
    // the effects ring on after the last voice: the delay (its feedback) up to 8 s, the chorus a moment
    if (s.VoiceStates() != 0) m->tail = p.Native(s2::kDelayOn) ? rate * 8 : p.Native(s2::kChorusOn) ? rate / 4 : 0;
    else m->tail = std::max(0, m->tail - frames);
}

} // namespace daw
