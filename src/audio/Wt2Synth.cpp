#include "audio/Wt2Synth.h"
#include <algorithm>
#include <cmath>
#include <deque>

namespace daw {

namespace {
constexpr float kPi = 3.14159265358979f;
const std::vector<const char*> kWarps = {"Off", "Sync", "Bend up", "Bend down", "Bend both", "Mirror", "PWM", "FM (other osc)", "Quantize", "Fold"};
const std::vector<const char*> kFilters = {"Off", "Low pass 12", "Low pass 24", "Band pass", "High pass", "Notch", "Comb", "Comb inverted", "Formant"};
const std::vector<const char*> kLfoWaves = {"Sine", "Triangle", "Saw up", "Saw down", "Square", "Sample & hold", "Smooth random"};
const std::vector<const char*> kDivs = {"4 bars", "2 bars", "1 bar", "1/2", "1/4", "1/8", "1/16", "1/32", "1/4 T", "1/8 T", "1/16 T", "1/4 D", "1/8 D", "1/16 D"};
constexpr float kDivBeats[] = {16, 8, 4, 2, 1, .5f, .25f, .125f, 2.f / 3, 1.f / 3, 1.f / 6, 1.5f, .75f, .375f};
const std::vector<const char*> kSrcNames = {"Off", "Env 2", "Env 3", "LFO 1", "LFO 2", "Velocity", "Mod wheel", "Key", "Random", "Amp env", "Stepper"};
const std::vector<const char*> kDstNames = {"Pitch", "A position", "A warp", "A pitch", "A level", "A detune", "B position", "B warp", "B pitch",
                                         "B level", "B detune", "Sub level", "Noise level", "Filter 1 cutoff", "Filter 1 resonance", "Filter 1 drive",
                                         "Filter 2 cutoff", "Filter 2 resonance", "Amp", "Pan", "LFO 1 rate", "LFO 2 rate",
                                         "C position", "C warp", "C pitch", "C level", "C detune", "Mod osc pitch", "Stepper rate"};
static_assert(sizeof kDivBeats / sizeof kDivBeats[0] == 14, "divisions");

const char* keep(std::string s) // names built at start-up live as long as the program
{
    static std::deque<std::string> names;
    names.push_back(std::move(s));
    return names.back().c_str();
}
} // namespace

/* ------------------------------------------------------------ parameters */

const std::vector<ParamInfo>& Wt2Params::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v;
        auto osc = [&v](const std::string& n) {
            v.push_back({keep(n + " position"), K::Linear, 0, 100, n == "A" ? 67.f : 0.f, "%"});
            v.push_back({keep(n + " warp"), K::Choice, 0, float(kWarps.size() - 1), 0, "", kWarps});
            v.push_back({keep(n + " warp amount"), K::Linear, 0, 100, 0, "%"});
            v.push_back({keep(n + " level"), K::Linear, 0, 100, n == "A" ? 100.f : 0.f, "%"});
            v.push_back({keep(n + " octave"), K::Choice, 0, 6, 3, "", {"-3", "-2", "-1", "0", "+1", "+2", "+3"}});
            v.push_back({keep(n + " semitone"), K::Linear, -12, 12, 0, "st"});
            v.push_back({keep(n + " fine"), K::Linear, -100, 100, 0, "ct"});
            v.push_back({keep(n + " pan"), K::Linear, -100, 100, 0, "%"});
            v.push_back({keep(n + " unison"), K::Choice, 0, 7, 0, "", {"1", "2", "3", "4", "5", "6", "7", "8"}});
            v.push_back({keep(n + " unison detune"), K::Linear, 0, 100, 20, "ct"});
            v.push_back({keep(n + " unison spread"), K::Linear, 0, 100, 60, "%"});
            v.push_back({keep(n + " phase"), K::Linear, 0, 100, 0, "%"});
            v.push_back({keep(n + " phase random"), K::Linear, 0, 100, 0, "%"});
        };
        osc("A");
        osc("B");
        v.push_back({"Sub level", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Sub wave", K::Choice, 0, 2, 0, "", {"Sine", "Triangle", "Square"}});
        v.push_back({"Sub octave", K::Choice, 0, 1, 0, "", {"-1", "-2"}});
        v.push_back({"Noise level", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Noise color", K::Linear, 0, 100, 70, "%"});
        v.push_back({"Filter 1 type", K::Choice, 0, float(kFilters.size() - 1), FLp12, "", kFilters});
        v.push_back({"Filter 1 cutoff", K::Log, 40, 18000, 12000, "Hz"});
        v.push_back({"Filter 1 resonance", K::Linear, 0, 100, 10, "%"});
        v.push_back({"Filter 1 drive", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Filter 1 key track", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Filter 2 type", K::Choice, 0, float(kFilters.size() - 1), FOff, "", kFilters});
        v.push_back({"Filter 2 cutoff", K::Log, 40, 18000, 2000, "Hz"});
        v.push_back({"Filter 2 resonance", K::Linear, 0, 100, 10, "%"});
        v.push_back({"Filter 2 drive", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Filter routing", K::Choice, 0, 1, 0, "", {"Serial", "Parallel"}});
        for (const char* e : {"Amp", "Env 2", "Env 3"}) {
            const std::string n = e;
            const bool amp = n == "Amp";
            v.push_back({keep(n + " attack"), K::Log, 1, 10000, 5, "ms"});
            v.push_back({keep(n + " decay"), K::Log, 5, 10000, 400, "ms"});
            v.push_back({keep(n + " sustain"), K::Linear, 0, 100, amp ? 80.f : 0.f, "%"});
            v.push_back({keep(n + " release"), K::Log, 5, 10000, 300, "ms"});
        }
        for (const char* l : {"LFO 1", "LFO 2"}) {
            const std::string n = l;
            const int sync = int(v.size()) + 1;
            v.push_back({keep(n + " wave"), K::Choice, 0, float(kLfoWaves.size() - 1), 0, "", kLfoWaves});
            v.push_back({keep(n + " sync"), K::Toggle, 0, 1, 0});
            v.push_back({keep(n + " rate"), K::Log, .02f, 40, 3, "Hz", {}, sync});
            v.push_back({keep(n + " division"), K::Choice, 0, float(kDivs.size() - 1), 4, "", kDivs});
            v.push_back({keep(n + " retrigger"), K::Toggle, 0, 1, 1});
        }
        for (int k = 0; k < kSlots; ++k) {
            const std::string n = "Mod " + std::to_string(k + 1);
            v.push_back({keep(n + " source"), K::Choice, 0, float(kSrcNames.size() - 1), k == 0 ? float(SrcEnv2) : 0.f, "", kSrcNames});
            v.push_back({keep(n + " destination"), K::Choice, 0, float(kDstNames.size() - 1), k == 0 ? float(DstF1Cutoff) : 0.f, "", kDstNames});
            v.push_back({keep(n + " amount"), K::Linear, -100, 100, 0, "%"});
        }
        v.push_back({"Volume", K::Linear, -24, 6, -6, "dB"});
        v.push_back({"Velocity", K::Linear, 0, 100, 100, "%"});
        v.push_back({"Bend range", K::Linear, 1, 24, 2, "st"});
        v.push_back({"Poly", K::Toggle, 0, 1, 1});
        v.push_back({"Legato", K::Toggle, 0, 1, 1, "", {}, kPoly});
        v.push_back({"Porta time", K::Log, 1, 2000, 40, "ms", {}, kPoly});
        osc("C");
        for (const char* o : {"A", "B", "C"}) {
            const std::string n = o;
            v.push_back({keep(n + " ring mod"), K::Linear, 0, 100, 0, "%"});
            v.push_back({keep(n + " phase mod"), K::Linear, 0, 100, 0, "%"});
        }
        v.push_back({"Mod osc wave", K::Choice, 0, 3, 0, "", {"Sine", "Triangle", "Saw", "Square"}});
        v.push_back({"Mod osc pitch", K::Linear, -24, 24, 0, "st"});
        v.push_back({"Mod osc fine", K::Linear, -100, 100, 0, "ct"});
        v.push_back({"Stepper steps", K::Choice, 0, 14, 14, "", {"2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16"}});
        v.push_back({"Stepper sync", K::Toggle, 0, 1, 1});
        v.push_back({"Stepper rate", K::Log, .1f, 50, 8, "Hz", {}, kStepSync});
        v.push_back({"Stepper division", K::Choice, 0, float(kDivs.size() - 1), 6, "", kDivs});
        v.push_back({"Stepper glide", K::Linear, 0, 100, 0, "%"});
        v.push_back({"Stepper retrigger", K::Toggle, 0, 1, 1});
        static const float steps[kSteps] = {100, 0, 60, 0, 100, 0, 30, -40, 100, 0, 60, 0, 100, 20, 50, 80};
        for (int k = 0; k < kSteps; ++k) v.push_back({keep("Step " + std::to_string(k + 1)), K::Linear, -100, 100, steps[k], "%", {}, -1, true}); // drawn in the Stepper tab
        return v;
    }();
    static_assert(kSources == 11 && kDests == 29, "the lists above");
    return ps;
}

const std::vector<Wt2Params::Row>& Wt2Params::Layout()
{
    static const std::vector<Row> rows = [] {
        std::vector<Row> r;
        for (int o = 0; o < kOscs; ++o) {
            const int b = OscBase(o);
            r.push_back({o, "Wave", -1});
            for (int i : {kPos, kWarp, kWarpAmt}) r.push_back({o, nullptr, b + i});
            r.push_back({o, "Tune", -1});
            for (int i : {kOctave, kSemi, kFine}) r.push_back({o, nullptr, b + i});
            r.push_back({o, "Output", -1});
            for (int i : {kLevel, kPan}) r.push_back({o, nullptr, b + i});
            r.push_back({o, "Unison", -1});
            for (int i : {kUnison, kUniDetune, kUniSpread}) r.push_back({o, nullptr, b + i});
            r.push_back({o, "Start phase", -1});
            for (int i : {kPhase, kRandPhase}) r.push_back({o, nullptr, b + i});
            r.push_back({o, "Mod osc", -1});
            for (int i : {kRingA, kPhaseModA}) r.push_back({o, nullptr, i + 2 * o});
        }
        r.push_back({3, "Mod osc", -1});
        for (int i : {kModWave, kModPitch, kModFine}) r.push_back({3, nullptr, i});
        r.push_back({3, "Sub oscillator", -1});
        for (int i : {kSubLevel, kSubWave, kSubOct}) r.push_back({3, nullptr, i});
        r.push_back({3, "Noise", -1});
        for (int i : {kNoiseLevel, kNoiseColor}) r.push_back({3, nullptr, i});
        r.push_back({4, "Filter 1", -1});
        for (int i = kF1Type; i <= kF1Key; ++i) r.push_back({4, nullptr, i});
        r.push_back({4, "Filter 2", -1});
        for (int i = kF2Type; i <= kF2Drive; ++i) r.push_back({4, nullptr, i});
        r.push_back({4, "Routing", -1});
        r.push_back({4, nullptr, kFRouting});
        const char* heads[] = {"Amp envelope", "Envelope 2", "Envelope 3"};
        for (int e = 0; e < 3; ++e) {
            r.push_back({5, heads[e], -1});
            for (int i = 0; i < 4; ++i) r.push_back({5, nullptr, kAAtt + 4 * e + i});
        }
        for (int l = 0; l < 2; ++l) {
            r.push_back({5, l ? "LFO 2" : "LFO 1", -1});
            for (int i = 0; i < 5; ++i) r.push_back({5, nullptr, kL1Wave + 5 * l + i});
        }
        r.push_back({6, "Stepper", -1});
        for (int i = kStepCount; i <= kStepRetrig; ++i) r.push_back({6, nullptr, i});
        static const char* slotHeads[kSlots] = {"Slot 1", "Slot 2", "Slot 3", "Slot 4", "Slot 5", "Slot 6", "Slot 7", "Slot 8"};
        for (int k = 0; k < kSlots; ++k) {
            r.push_back({7, slotHeads[k], -1});
            for (int f = 0; f < 3; ++f) r.push_back({7, nullptr, Slot(k, f)});
        }
        r.push_back({8, "Output", -1});
        for (int i : {kVolume, kVelocity, kBendRange}) r.push_back({8, nullptr, i});
        r.push_back({8, "Porta", -1});
        for (int i : {kPoly, kLegato, kPorta}) r.push_back({8, nullptr, i});
        return r;
    }();
    return rows;
}

void Wt2Params::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
    for (std::string& t : table) t = WavetableDefaultId();
}

void Wt2Params::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

/* ------------------------------------------------------------ voices */

void Wt2Synth::FilterState::clear()
{
    for (auto& c : svf) c[0] = c[1] = 0;
    for (auto& c : lad) std::fill(std::begin(c), std::end(c), 0.f);
    for (auto& b : fmt)
        for (auto& c : b) c[0] = c[1] = 0;
    if (comb) std::fill(comb, comb + 2 * kCombLen, 0.f);
    combPos = 0;
}

void Wt2Synth::Start()
{
    if (!comb_.empty()) return;
    comb_.assign(size_t(kVoices) * 2 * 2 * kCombLen, 0.f);
    for (int i = 0; i < kVoices; ++i)
        for (int f = 0; f < 2; ++f) voices_[i].f[f].comb = comb_.data() + (size_t(i) * 2 + size_t(f)) * 2 * kCombLen;
}

float Wt2Synth::random()
{
    rand_ = rand_ * 1664525u + 1013904223u;
    return float((rand_ >> 8) & 0xffff) / 32767.5f - 1.f;
}

void Wt2Synth::startVoice(Voice& v)
{
    using P = Wt2Params;
    for (int o = 0; o < kOscs; ++o) {
        const int b = P::OscBase(o);
        const float ph = params_->Get(b + P::kPhase) / 100.f, rnd = params_->Get(b + P::kRandPhase) / 100.f;
        for (int u = 0; u < kMaxUnison; ++u) { // the unison copies start at random phases (no flanging)
            float p = u ? (random() + 1) * .5f : ph + rnd * (random() + 1) * .5f;
            v.phase[o][u] = p - std::floor(p);
        }
        v.mphase[o] = 0;
        v.pos[o] = -1;
    }
    for (int l = 0; l < 2; ++l) {
        const bool retrig = params_->Get(l ? P::kL2Retrig : P::kL1Retrig) >= .5f;
        v.lfo[l] = retrig ? 0.f : float(freeLfo_[l]);
        v.lfoSh[l][0] = random();
        v.lfoSh[l][1] = random();
    }
    v.step = params_->Get(P::kStepRetrig) >= .5f ? 0.0 : freeStep_;
    v.modPh = 0;
    v.ampMod = -1;
    v.amp = v.e2 = v.e3 = Env{};
    v.subPh = 0;
    v.noiseLp = 0;
    for (FilterState& f : v.f) f.clear();
}

void Wt2Synth::gate(Voice& v, bool on)
{
    for (Env* e : {&v.amp, &v.e2, &v.e3}) {
        if (on) e->stage = 1;
        else if (e->stage) e->stage = 4;
    }
    v.held = on;
    if (on) v.rnd = random();
}

void Wt2Synth::monoNoteOn(int key, float velocity, int from, float glideSec)
{
    Voice& v = voices_[0];
    for (int i = 1; i < kVoices; ++i)
        if (voices_[i].amp.stage && voices_[i].amp.stage != 4) gate(voices_[i], false); // poly leftovers fade
    const bool legato = params_->Get(Wt2Params::kLegato) >= .5f;
    const bool sounding = v.amp.stage != 0;
    const bool overlapping = nHeld_ > 0 && v.amp.stage && v.amp.stage != 4;
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = std::min(n, 15);
    held_[nHeld_++] = key;

    if (!sounding) startVoice(v);
    float sec = 0;
    if (from >= 0) { v.pitch = float(from); sec = std::max(glideSec, .001f); }
    else if (sounding && (!legato || overlapping)) sec = params_->Get(Wt2Params::kPorta) / 1000.f;
    else v.pitch = float(key);
    v.key = key;
    v.target = float(key);
    v.glide = sec > 0 ? std::fabs(v.target - v.pitch) / sec : 0;
    if (sec <= 0) v.pitch = v.target;
    if (!(legato && overlapping)) { v.vel = std::clamp(velocity, 0.f, 1.f); gate(v, true); }
    v.held = true;
    v.age = ++counter_;
}

void Wt2Synth::monoNoteOff(int key)
{
    int n = 0;
    for (int i = 0; i < nHeld_; ++i)
        if (held_[i] != key) held_[n++] = held_[i];
    nHeld_ = n;
    Voice& v = voices_[0];
    if (key != v.key || !v.amp.stage || v.amp.stage == 4) return;
    if (nHeld_ > 0) { // back to the last held key: a glide
        v.key = held_[nHeld_ - 1];
        v.target = float(v.key);
        v.glide = std::fabs(v.target - v.pitch) / std::max(params_->Get(Wt2Params::kPorta) / 1000.f, .001f);
        if (params_->Get(Wt2Params::kLegato) < .5f) gate(v, true);
    } else gate(v, false);
}

void Wt2Synth::NoteOn(int key, float velocity, int from, float glideSec)
{
    if (!params_) return;
    if (params_->Get(Wt2Params::kPoly) < .5f) { monoNoteOn(key, velocity, from, glideSec); return; }
    nHeld_ = 0;
    if (from >= 0) // legato glide: the voice playing `from` slides to `key`, no new attack
        for (Voice& x : voices_)
            if (x.amp.stage && x.amp.stage != 4 && x.held && x.key == from) {
                x.key = key;
                x.target = float(key);
                x.glide = std::fabs(x.target - x.pitch) / std::max(glideSec, .001f);
                x.vel = std::clamp(velocity, 0.f, 1.f);
                x.age = ++counter_;
                return;
            }
    Voice* v = nullptr;
    for (Voice& x : voices_)
        if (x.amp.stage && x.key == key) { v = &x; break; }
    if (!v)
        for (Voice& x : voices_)
            if (!x.amp.stage) { v = &x; break; }
    if (!v) {
        for (Voice& x : voices_)
            if (x.amp.stage == 4 && (!v || x.age < v->age)) v = &x;
        if (!v) v = &*std::min_element(std::begin(voices_), std::end(voices_), [](const Voice& a, const Voice& b) { return a.age < b.age; });
    }
    if (!v->amp.stage) startVoice(*v);
    v->key = key;
    v->target = float(key);
    v->pitch = from >= 0 ? float(from) : float(key);
    v->glide = from >= 0 ? std::fabs(v->target - v->pitch) / std::max(glideSec, .001f) : 0;
    v->vel = std::clamp(velocity, 0.f, 1.f);
    gate(*v, true);
    v->age = ++counter_;
}

void Wt2Synth::NoteOff(int key)
{
    if (params_ && params_->Get(Wt2Params::kPoly) < .5f) { monoNoteOff(key); return; }
    for (Voice& v : voices_)
        if (v.amp.stage && v.amp.stage != 4 && v.held && v.key == key) gate(v, false);
}

void Wt2Synth::ReleaseAll()
{
    nHeld_ = 0;
    for (Voice& v : voices_)
        if (v.amp.stage && v.amp.stage != 4) gate(v, false);
}

void Wt2Synth::Kill()
{
    nHeld_ = 0;
    for (Voice& v : voices_) { v.amp = v.e2 = v.e3 = Env{}; v.held = false; }
}

int Wt2Synth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.amp.stage != 0;
    return n;
}

namespace {

struct EnvC { float att, dec, sus, rel; };

inline void stepEnv(float& v, int& stage, const EnvC& c)
{
    switch (stage) {
    case 1: v += c.att; if (v >= 1) { v = 1; stage = 2; } break;
    case 2: v += (c.sus - v) * c.dec; if (std::fabs(v - c.sus) < 1e-4f) { v = c.sus; stage = 3; } break;
    case 3: v = c.sus; break;
    case 4: v -= v * c.rel; if (v < 1e-4f) { v = 0; stage = 0; } break;
    default: break;
    }
}

// a filter's coefficients for one chunk
struct FiltC {
    int type = 0;
    float k = 2, a1 = 0, a2 = 0, a3 = 0;     // SVF
    float G = 0, beta = 1, fb = 0;           // ladder
    float delay = 100, cfb = 0;              // comb
    float fk[3] = {}, fa1[3] = {}, fa2[3] = {}, fa3[3] = {}, fg[3] = {}; // formant
    float drive = 1, dnorm = 1;
};

void svfCoefs(float fc, float k, float sr, float& a1, float& a2, float& a3)
{
    const float g = std::tan(kPi * std::min(fc, sr * .45f) / sr);
    a1 = 1.f / (1.f + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
}

FiltC makeFilter(int type, float fc, float res, float drive, float sr)
{
    FiltC c;
    c.type = type;
    fc = std::clamp(fc, 20.f, sr * .45f);
    switch (type) {
    case Wt2Params::FLp24: {
        const float g = std::tan(kPi * fc / sr);
        c.G = g / (1 + g);
        c.beta = 1 / (1 + g);
        c.fb = res * 3.9f;
        break;
    }
    case Wt2Params::FCombPlus:
    case Wt2Params::FCombMinus:
        c.delay = std::clamp(sr / fc, 2.f, float(Wt2Synth::kCombLen - 2));
        c.cfb = res * .97f * (type == Wt2Params::FCombMinus ? -1.f : 1.f);
        break;
    case Wt2Params::FFormant: { // the cutoff walks through the vowels A E I O U, resonance narrows them
        static const float f[5][3] = {{800, 1150, 2900}, {350, 2000, 2800}, {270, 2140, 2950}, {450, 800, 2830}, {325, 700, 2700}};
        static const float gains[3] = {1.f, .63f, .35f};
        const float t = std::clamp(std::log(fc / 40.f) / std::log(18000.f / 40.f), 0.f, 1.f) * 4;
        const int i = std::min(int(t), 3);
        const float u = t - float(i);
        for (int b = 0; b < 3; ++b) {
            const float hz = f[i][b] + (f[i + 1][b] - f[i][b]) * u;
            c.fk[b] = .5f - .45f * res;
            svfCoefs(hz, c.fk[b], sr, c.fa1[b], c.fa2[b], c.fa3[b]);
            c.fg[b] = gains[b] * 2.2f;
        }
        break;
    }
    default:
        c.k = 2.f - 1.95f * res;
        svfCoefs(fc, c.k, sr, c.a1, c.a2, c.a3);
        break;
    }
    c.drive = 1 + drive * 15;
    c.dnorm = 1 / (1 + drive * 1.5f);
    return c;
}

inline float svfTick(float* ic, float a1, float a2, float a3, float x, float& bp)
{
    const float v3 = x - ic[1], v1 = a1 * ic[0] + a2 * v3, v2 = ic[1] + a2 * ic[0] + a3 * v3;
    ic[0] = 2 * v1 - ic[0];
    ic[1] = 2 * v2 - ic[1];
    bp = v1;
    return v2; // low pass
}

inline float fold(float x) // triangle wavefolder: -1..1, folds back past the edges
{
    float t = (x + 1) * .25f;
    t -= std::floor(t);
    return 1 - std::fabs(4 * t - 2);
}

} // namespace

void Wt2Synth::Render(float* out, int frames, int rate, double bpm)
{
    if (!params_ || rate <= 0) return;
    using P = Wt2Params;
    const P& p = *params_;
    const float sr = float(rate);

    // per block: the settings
    struct Osc {
        const Wavetable* t;
        int warp, unison;
        float pos, warpAmt, level, semis, detune, spread, pan;
        float ring, pmod;
    } osc[kOscs];
    for (int o = 0; o < kOscs; ++o) {
        const int b = P::OscBase(o);
        Osc& x = osc[o];
        x.t = table_[o] && table_[o]->frames > 0 ? table_[o].get() : nullptr;
        x.warp = int(p.Get(b + P::kWarp));
        x.unison = int(p.Get(b + P::kUnison)) + 1;
        x.pos = p.Get(b + P::kPos) / 100.f;
        x.warpAmt = p.Get(b + P::kWarpAmt) / 100.f;
        x.level = p.Get(b + P::kLevel) / 100.f;
        x.semis = float(int(p.Get(b + P::kOctave)) - 3) * 12 + p.Get(b + P::kSemi) + p.Get(b + P::kFine) / 100.f;
        x.detune = p.Get(b + P::kUniDetune);
        x.spread = p.Get(b + P::kUniSpread) / 100.f;
        x.pan = p.Get(b + P::kPan) / 100.f;
        x.ring = p.Get(P::kRingA + 2 * o) / 100.f;
        x.pmod = p.Get(P::kPhaseModA + 2 * o) / 100.f;
    }
    const bool modOsc = osc[0].ring + osc[0].pmod + osc[1].ring + osc[1].pmod + osc[2].ring + osc[2].pmod > 0;
    const int modWave = int(p.Get(P::kModWave));
    const float modSemis = p.Get(P::kModPitch) + p.Get(P::kModFine) / 100.f;
    // the stepper: steps per second, its values
    const int stepCount = int(p.Get(P::kStepCount)) + 2;
    const float stepRate = p.Get(P::kStepSync) >= .5f ? float(std::max(bpm, 1.0) / 60.0) / kDivBeats[std::clamp(int(p.Get(P::kStepDiv)), 0, 13)] : p.Get(P::kStepRate);
    const float stepGlide = p.Get(P::kStepGlide) / 100.f;
    float stepVal[P::kSteps];
    for (int k = 0; k < P::kSteps; ++k) stepVal[k] = p.Get(P::kStep1 + k) / 100.f;
    freeStep_ = std::fmod(freeStep_ + double(stepRate) * frames / sr, double(stepCount));
    struct Slot { int src, dst; float amt; } slots[P::kSlots];
    int nSlots = 0;
    bool modded[P::kDests] = {};
    for (int k = 0; k < P::kSlots; ++k) {
        const Slot s{int(p.Get(P::Slot(k, 0))), int(p.Get(P::Slot(k, 1))), p.Get(P::Slot(k, 2)) / 100.f};
        if (s.src != P::SrcOff && s.amt != 0 && s.dst >= 0 && s.dst < P::kDests) { slots[nSlots++] = s; modded[s.dst] = true; }
    }
    const float subBase = p.Get(P::kSubLevel) / 100.f, noiseBase = p.Get(P::kNoiseLevel) / 100.f;
    const int subWave = int(p.Get(P::kSubWave));
    const float subRatio = p.Get(P::kSubOct) >= .5f ? .25f : .5f;
    const float nc = p.Get(P::kNoiseColor) / 100.f, noiseCoef = .01f + .99f * nc * nc;
    const float noiseGain = std::min(6.f, std::sqrt((2 - noiseCoef) / noiseCoef)) * .5f;
    const int f1Type = int(p.Get(P::kF1Type)), f2Type = int(p.Get(P::kF2Type));
    const bool parallel = p.Get(P::kFRouting) >= .5f;
    const bool combOk = !comb_.empty();
    auto envc = [&](int i) {
        auto coef = [&](float ms) { return 1.f - std::exp(-1.f / std::max(1.f, ms / 1000.f * sr)); };
        return EnvC{1.f / std::max(1.f, p.Get(i) / 1000.f * sr), coef(p.Get(i + 1) / 4.6f), p.Get(i + 2) / 100.f, coef(p.Get(i + 3) / 6.9f)};
    };
    const EnvC ec[3] = {envc(P::kAAtt), envc(P::kE2Att), envc(P::kE3Att)};
    float lfoRate[2];
    int lfoWave[2];
    for (int l = 0; l < 2; ++l) {
        const int b = l ? P::kL2Wave : P::kL1Wave;
        lfoWave[l] = int(p.Get(b));
        lfoRate[l] = p.Get(b + 1) >= .5f ? float(std::max(bpm, 1.0) / 60.0) / kDivBeats[std::clamp(int(p.Get(b + 3)), 0, 13)] : p.Get(b + 2);
        freeLfo_[l] += double(lfoRate[l]) * frames / sr;
        freeLfo_[l] -= std::floor(freeLfo_[l]);
    }
    const float vol = std::pow(10.f, p.Get(P::kVolume) / 20);
    const float velSens = p.Get(P::kVelocity) / 100.f;
    const float bendSemis = bend_ * p.Get(P::kBendRange);
    // equal loudness for any unison count; the sources share the headroom
    const float headroom = 1.f / std::max(1.f, osc[0].level * (osc[0].t != nullptr) + osc[1].level * (osc[1].t != nullptr) + osc[2].level * (osc[2].t != nullptr) + subBase + noiseBase);
    static const int kDstPos[kOscs] = {P::DstAPos, P::DstBPos, P::DstCPos}, kDstWarp[kOscs] = {P::DstAWarp, P::DstBWarp, P::DstCWarp},
                     kDstPitch[kOscs] = {P::DstAPitch, P::DstBPitch, P::DstCPitch}, kDstLevel[kOscs] = {P::DstALevel, P::DstBLevel, P::DstCLevel},
                     kDstDetune[kOscs] = {P::DstADetune, P::DstBDetune, P::DstCDetune};

    constexpr int kChunk = 64;
    float bufL[kChunk], bufR[kChunk], fm[kChunk], mb[kChunk];
    for (Voice& v : voices_) {
        if (!v.amp.stage) continue;
        for (int done = 0; done < frames && v.amp.stage;) {
            const int n = std::min(kChunk, frames - done);
            if (v.pitch != v.target) {
                const float d = v.glide * n / sr;
                v.pitch = std::fabs(v.target - v.pitch) <= d ? v.target : v.pitch + (v.target > v.pitch ? d : -d);
            }
            // the sources, then the matrix
            float lfo[2];
            for (int l = 0; l < 2; ++l) {
                const float ph = v.lfo[l];
                switch (lfoWave[l]) {
                case 1: lfo[l] = ph < .5f ? 4 * ph - 1 : 3 - 4 * ph; break;
                case 2: lfo[l] = 2 * ph - 1; break;
                case 3: lfo[l] = 1 - 2 * ph; break;
                case 4: lfo[l] = ph < .5f ? 1.f : -1.f; break;
                case 5: lfo[l] = v.lfoSh[l][1]; break;
                case 6: { const float s = ph * ph * (3 - 2 * ph); lfo[l] = v.lfoSh[l][0] + (v.lfoSh[l][1] - v.lfoSh[l][0]) * s; break; }
                default: lfo[l] = std::sin(2 * kPi * ph); break;
                }
            }
            float stepper; // the current step, gliding into the next over the step's last part
            {
                const double sp = std::fmod(v.step, double(stepCount));
                const int k = std::clamp(int(sp), 0, stepCount - 1);
                const float fr = float(sp - double(k));
                stepper = stepVal[k];
                if (stepGlide > 0 && fr > 1 - stepGlide) {
                    const float t = (fr - (1 - stepGlide)) / stepGlide, sm = t * t * (3 - 2 * t);
                    stepper += (stepVal[(k + 1) % stepCount] - stepper) * sm;
                }
            }
            const float src[P::kSources] = {0, v.e2.v, v.e3.v, lfo[0], lfo[1], v.vel, modWheel_, (float(v.key) - 60) / 60.f, v.rnd, v.amp.v, stepper};
            float d[P::kDests] = {};
            for (int k = 0; k < nSlots; ++k) d[slots[k].dst] += src[slots[k].src] * slots[k].amt;
            for (int l = 0; l < 2; ++l) { // the LFOs move on (their rate may be modulated)
                v.lfo[l] += lfoRate[l] * std::exp2(3 * d[l ? P::DstLfo2Rate : P::DstLfo1Rate]) * float(n) / sr;
                if (v.lfo[l] >= 1) {
                    v.lfo[l] -= std::floor(v.lfo[l]);
                    v.lfoSh[l][0] = v.lfoSh[l][1];
                    v.lfoSh[l][1] = random();
                }
            }
            v.step = std::fmod(v.step + double(stepRate * std::exp2(3 * d[P::DstStepRate])) * n / sr, double(stepCount));
            const float notePitch = v.pitch - 69 + bendSemis + d[P::DstPitch] * 12;
            if (modOsc) { // the modulation oscillator, for the ring and phase modulation
                const float mf = 440.f * std::exp2((notePitch + modSemis + d[P::DstModPitch] * 24) / 12.f), minc = std::min(mf / sr, .49f);
                float ph = v.modPh;
                for (int i = 0; i < n; ++i) {
                    switch (modWave) {
                    case 1: mb[i] = ph < .5f ? 4 * ph - 1 : 3 - 4 * ph; break;
                    case 2: mb[i] = 2 * ph - 1; break;
                    case 3: mb[i] = ph < .5f ? 1.f : -1.f; break;
                    default: mb[i] = std::sin(2 * kPi * ph); break;
                    }
                    ph += minc;
                    if (ph >= 1) ph -= 1;
                }
                v.modPh = ph;
            }

            std::fill(bufL, bufL + n, 0.f);
            std::fill(bufR, bufR + n, 0.f);
            for (int o = 0; o < kOscs; ++o) {
                const Osc& x = osc[o];
                if (!x.t) continue;
                const float level = std::clamp(x.level + d[kDstLevel[o]], 0.f, 1.f);
                const float target = std::clamp(x.pos + d[kDstPos[o]], 0.f, 1.f);
                const float from = v.pos[o] < 0 ? target : v.pos[o];
                v.pos[o] = target;
                if (level <= 0) continue;
                const Wavetable& t = *x.t;
                const float amt = std::clamp(x.warpAmt + d[kDstWarp[o]], 0.f, 1.f);
                const float detune = std::clamp(x.detune + d[kDstDetune[o]] * 100, 0.f, 100.f);
                const float f0 = 440.f * std::exp2((notePitch + x.semis + d[kDstPitch[o]] * 12) / 12.f);
                const float ring = modOsc ? x.ring : 0.f, pmod = modOsc ? x.pmod : 0.f;
                const int warp = amt > 0 ? x.warp : P::WarpOff;
                const float kb = 1 + 7 * amt;                      // the bends' squeeze
                const float pw = .5f - .49f * amt;                 // PWM: the first half's width
                const float syncR = 1 + 7 * amt;
                const float steps = 2 + (1 - amt) * 30;            // Quantize
                float speed = 1;                                   // how much faster the warped phase runs (the copy to play)
                switch (warp) {
                case P::WarpSync: speed = syncR; break;
                case P::WarpBendPlus: case P::WarpBendMinus: case P::WarpBendBoth: speed = kb; break;
                case P::WarpMirror: speed = 2; break;
                case P::WarpPwm: speed = .5f / pw; break;
                case P::WarpFm: speed = 1 + 3 * amt; break;
                case P::WarpFold: speed = 1 + 3 * amt; break;
                default: break;
                }
                speed *= 1 + 2 * pmod;
                if (warp == P::WarpFm) { // the modulator: the other oscillator (A's is B, B's and C's are A), plain, at its own pitch
                    const Osc& m = osc[o == 0 ? 1 : 0];
                    const float mf = 440.f * std::exp2((notePitch + m.semis) / 12.f);
                    const float minc = std::min(mf / sr, .49f);
                    float mph = v.mphase[o];
                    if (m.t) {
                        const Wavetable& mt = *m.t;
                        const int ml = Wavetable::LevelFor(sr * .45f / std::max(mf, 1.f));
                        const int mlen = mt.len[size_t(ml)];
                        const float* c = mt.Cycle(std::min(int(std::clamp(m.pos, 0.f, 1.f) * float(mt.frames - 1) + .5f), mt.frames - 1), ml);
                        for (int i = 0; i < n; ++i) {
                            const float idx = mph * float(mlen);
                            const int ii = int(idx);
                            fm[i] = c[ii] + (c[ii + 1] - c[ii]) * (idx - float(ii));
                            mph += minc;
                            if (mph >= 1) mph -= 1;
                        }
                    } else
                        for (int i = 0; i < n; ++i) {
                            fm[i] = std::sin(2 * kPi * mph);
                            mph += minc;
                            if (mph >= 1) mph -= 1;
                        }
                    v.mphase[o] = mph;
                }
                const float top = f0 * std::exp2(detune * .5f / 1200.f) * speed;
                const int lev = Wavetable::LevelFor(sr * .45f / std::max(top, 1.f));
                const int len = t.len[size_t(lev)];
                const float last = float(t.frames - 1);
                const int nu = x.unison;
                const float ug = 1.f / std::sqrt(float(nu));
                for (int u = 0; u < nu; ++u) {
                    const float s = nu > 1 ? float(u) / float(nu - 1) * 2 - 1 : 0; // -1..1
                    const float inc = std::min(f0 * std::exp2(s * detune * .5f / 1200.f) / sr, .49f);
                    const float pan = std::clamp(s * x.spread + x.pan, -1.f, 1.f);
                    const float g = ug * level * headroom * 1.41421356f;
                    const float gl = g * std::sqrt(.5f * (1 - pan)), gr = g * std::sqrt(.5f * (1 + pan));
                    float ph = v.phase[o][u];
                    for (int i = 0; i < n; ++i) {
                        const float fp = (from + (target - from) * float(i + 1) / float(n)) * last;
                        const int fi = std::min(int(fp), t.frames - 1), fj = std::min(fi + 1, t.frames - 1);
                        const float ff = fp - float(fi);
                        const float* a = t.Cycle(fi, lev);
                        const float* b = t.Cycle(fj, lev);
                        auto rd = [&](float q) {
                            const float idx = q * float(len);
                            const int ii = std::min(int(idx), len - 1);
                            const float fr = idx - float(ii);
                            const float sa = a[ii] + (a[ii + 1] - a[ii]) * fr;
                            const float sb = b[ii] + (b[ii + 1] - b[ii]) * fr;
                            return sa + (sb - sa) * ff;
                        };
                        float q0 = ph; // the phase, moved by the mod osc (phase modulation)
                        if (pmod > 0) { q0 += pmod * mb[i]; q0 -= std::floor(q0); }
                        float y;
                        switch (warp) {
                        case P::WarpSync: { float q = q0 * syncR; y = rd(q - std::floor(q)); break; }
                        case P::WarpBendPlus: y = rd(q0 / (kb - (kb - 1) * q0)); break;
                        case P::WarpBendMinus: y = rd(kb * q0 / (1 + (kb - 1) * q0)); break;
                        case P::WarpBendBoth: {
                            const float c = 2 * q0 - 1, ac = std::fabs(c), w = ac / (kb - (kb - 1) * ac);
                            y = rd(std::clamp(.5f + .5f * (c < 0 ? -w : w), 0.f, .99999f));
                            break;
                        }
                        case P::WarpMirror: { const float a0 = rd(q0), a1 = rd(q0 < .5f ? 2 * q0 : 2 - 2 * q0 - 1e-6f); y = a0 + (a1 - a0) * amt; break; }
                        case P::WarpPwm: y = rd(q0 < pw ? q0 * .5f / pw : std::min(.5f + (q0 - pw) * .5f / (1 - pw), .99999f)); break;
                        case P::WarpFm: { float q = q0 + amt * 1.5f * fm[i]; y = rd(q - std::floor(q)); break; }
                        case P::WarpQuantize: y = std::round(rd(q0) * steps) / steps; break;
                        case P::WarpFold: y = fold(rd(q0) * (1 + amt * 5)); break;
                        default: y = rd(q0); break;
                        }
                        if (ring > 0) y *= 1 - ring + ring * mb[i]; // ring modulation by the mod osc
                        bufL[i] += y * gl;
                        bufR[i] += y * gr;
                        ph += inc;
                        if (ph >= 1) ph -= 1;
                    }
                    v.phase[o][u] = ph;
                }
            }
            // sub and noise: in the middle
            const float subL = std::clamp(subBase + d[P::DstSub], 0.f, 1.f) * headroom;
            const float noiseL = std::clamp(noiseBase + d[P::DstNoise], 0.f, 1.f) * headroom;
            if (subL > 0) {
                const float sf = 440.f * std::exp2(notePitch / 12.f) * subRatio, inc = std::min(sf / sr, .49f);
                float ph = v.subPh;
                for (int i = 0; i < n; ++i) {
                    float y;
                    if (subWave == 1) y = ph < .5f ? 4 * ph - 1 : 3 - 4 * ph;
                    else if (subWave == 2) { // a square with polyBLEP edges
                        y = ph < .5f ? 1.f : -1.f;
                        auto blep = [inc](float t) {
                            if (t < inc) { t /= inc; return t + t - t * t - 1; }
                            if (t > 1 - inc) { t = (t - 1) / inc; return t * t + t + t + 1; }
                            return 0.f;
                        };
                        float h = ph + .5f;
                        h -= std::floor(h);
                        y += blep(ph) - blep(h);
                        y *= .7f;
                    } else y = std::sin(2 * kPi * ph);
                    bufL[i] += y * subL;
                    bufR[i] += y * subL;
                    ph += inc;
                    if (ph >= 1) ph -= 1;
                }
                v.subPh = ph;
            } else v.subPh = 0;
            if (noiseL > 0)
                for (int i = 0; i < n; ++i) {
                    v.noiseLp += (random() - v.noiseLp) * noiseCoef;
                    const float y = v.noiseLp * noiseGain * noiseL;
                    bufL[i] += y;
                    bufR[i] += y;
                }

            // the filters' coefficients for this chunk
            const float keyOct = (v.pitch - 60) / 12.f * p.Get(P::kF1Key) / 100.f;
            const FiltC fc1 = makeFilter(f1Type, p.Get(P::kF1Cutoff) * std::exp2(keyOct + d[P::DstF1Cutoff] * 5),
                                         std::clamp(p.Get(P::kF1Res) / 100.f + d[P::DstF1Res], 0.f, 1.f),
                                         std::clamp(p.Get(P::kF1Drive) / 100.f + d[P::DstF1Drive], 0.f, 1.f), sr);
            const FiltC fc2 = makeFilter(f2Type, p.Get(P::kF2Cutoff) * std::exp2(d[P::DstF2Cutoff] * 5),
                                         std::clamp(p.Get(P::kF2Res) / 100.f + d[P::DstF2Res], 0.f, 1.f), p.Get(P::kF2Drive) / 100.f, sr);
            auto filt = [&](const FiltC& c, FilterState& st, int ch, float x) -> float {
                if (c.drive > 1.001f) x = std::tanh(x * c.drive) * c.dnorm;
                switch (c.type) {
                case P::FLp12: case P::FBand: case P::FHigh: case P::FNotch: {
                    float bp;
                    const float lp = svfTick(st.svf[ch], c.a1, c.a2, c.a3, x, bp);
                    return c.type == P::FLp12 ? lp : c.type == P::FBand ? bp * c.k : c.type == P::FHigh ? x - c.k * bp - lp : x - c.k * bp;
                }
                case P::FLp24: {
                    float* s = st.lad[ch];
                    const float G = c.G, b = c.beta;
                    const float S = G * G * G * b * s[0] + G * G * b * s[1] + G * b * s[2] + b * s[3];
                    const float G4 = G * G * G * G;
                    const float y4 = (G4 * x + S) / (1 + c.fb * G4);
                    float u = std::tanh(x - c.fb * y4);
                    for (int k = 0; k < 4; ++k) {
                        const float vv = (u - s[k]) * G, y = vv + s[k];
                        s[k] = y + vv;
                        u = y;
                    }
                    return u * (1 + c.fb * .3f);
                }
                case P::FCombPlus: case P::FCombMinus: {
                    if (!st.comb) return x;
                    float* buf = st.comb + size_t(ch) * kCombLen;
                    float rp = float(st.combPos) - c.delay;
                    if (rp < 0) rp += kCombLen;
                    const int r0 = int(rp), r1 = (r0 + 1) % kCombLen;
                    const float dl = buf[r0] + (buf[r1] - buf[r0]) * (rp - float(r0));
                    const float y = x + c.cfb * dl;
                    buf[st.combPos] = y;
                    if (ch == 1) st.combPos = (st.combPos + 1) % kCombLen;
                    return .5f * (x + y) * (1 - .45f * std::fabs(c.cfb));
                }
                case P::FFormant: {
                    float y = 0;
                    for (int k = 0; k < 3; ++k) {
                        float bp;
                        svfTick(st.fmt[k][ch], c.fa1[k], c.fa2[k], c.fa3[k], x, bp);
                        y += bp * c.fk[k] * c.fg[k];
                    }
                    return y;
                }
                default: return x;
                }
            };
            const bool comb1 = (f1Type == P::FCombPlus || f1Type == P::FCombMinus), comb2 = (f2Type == P::FCombPlus || f2Type == P::FCombMinus);
            const bool on1 = f1Type != P::FOff && (combOk || !comb1), on2 = f2Type != P::FOff && (combOk || !comb2);
            const float ampMod = modded[P::DstAmp] ? std::clamp(1 + d[P::DstAmp], 0.f, 2.f) : 1.f;
            const float pan = std::clamp(d[P::DstPan], -1.f, 1.f);
            const float panL = pan > 0 ? 1 - pan : 1, panR = pan < 0 ? 1 + pan : 1;
            const float am0 = v.ampMod < 0 ? ampMod : v.ampMod, pl0 = v.ampMod < 0 ? panL : v.panL, pr0 = v.ampMod < 0 ? panR : v.panR;
            v.ampMod = ampMod;
            v.panL = panL;
            v.panR = panR;
            const float velGain = 1 - velSens + velSens * v.vel;
            for (int i = 0; i < n; ++i) {
                stepEnv(v.amp.v, v.amp.stage, ec[0]);
                stepEnv(v.e2.v, v.e2.stage, ec[1]);
                stepEnv(v.e3.v, v.e3.stage, ec[2]);
                float y[2] = {bufL[i], bufR[i]};
                for (int c = 0; c < 2; ++c) {
                    if (parallel && on1 && on2) y[c] = .7f * (filt(fc1, v.f[0], c, y[c]) + filt(fc2, v.f[1], c, y[c]));
                    else {
                        if (on1) y[c] = filt(fc1, v.f[0], c, y[c]);
                        if (on2) y[c] = filt(fc2, v.f[1], c, y[c]);
                    }
                }
                const float r = float(i + 1) / float(n); // amp and pan ramp from the last chunk's values
                const float gain = v.amp.v * velGain * vol * (am0 + (ampMod - am0) * r);
                out[2 * (done + i)] += y[0] * gain * (pl0 + (panL - pl0) * r);
                out[2 * (done + i) + 1] += y[1] * gain * (pr0 + (panR - pr0) * r);
                if (!v.amp.stage) { v.e2 = v.e3 = Env{}; break; }
            }
            done += n;
        }
    }
}

} // namespace daw
