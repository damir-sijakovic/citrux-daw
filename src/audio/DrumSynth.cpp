#include "audio/DrumSynth.h"
#include "Json.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

extern "C" {
#include "geonkick.h"
}

namespace daw {

namespace {

constexpr int kFirstKey = 36; // pad 1 = C2, pad 16 = D#3
constexpr float kCutoffOff = 20000;
const char* const kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

std::vector<const char*> keyNames()
{
    static std::vector<std::string> names;
    static std::vector<const char*> out;
    if (out.empty()) {
        for (int k = 0; k < 128; ++k) names.push_back(std::string(kNoteNames[k % 12]) + std::to_string(k / 12 - 1) + " (" + std::to_string(k) + ")");
        for (const auto& n : names) out.push_back(n.c_str());
    }
    return out;
}

float dbToGain(float db) { return std::pow(10.f, db / 20.f); }

bool readFile(const std::string& path, std::string& text, std::string& error)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "can't open " + path; return false; }
    std::stringstream ss;
    ss << in.rdbuf();
    text = ss.str();
    return true;
}

// a Geonkick sample: base64 of raw little-endian floats
std::vector<float> fromBase64(const std::string& in)
{
    auto dec = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<unsigned char> bytes;
    unsigned acc = 0;
    int bits = 0;
    for (char c : in) {
        const int v = dec(c);
        if (v < 0) continue;
        acc = (acc << 6) | unsigned(v);
        bits += 6;
        if (bits >= 8) { bits -= 8; bytes.push_back((unsigned char)((acc >> bits) & 0xFF)); }
    }
    std::vector<float> out(bytes.size() / sizeof(float));
    if (!out.empty()) std::memcpy(out.data(), bytes.data(), out.size() * sizeof(float));
    return out;
}

// what a preset's "kick" object says that the pad settings start from
void padFromPreset(const Json& obj, DrumPad& pad)
{
    const Json* k = obj.get("kick");
    pad.used = true;
    pad.name = "Sound";
    if (k) {
        if (const Json* n = k->get("name"); n && n->isStr() && !n->s.empty()) pad.name = n->s;
        float len = 50;
        if (const Json* a = k->get("ampl_env"))
            if (const Json* l = a->get("length"); l && l->isNum()) len = float(l->n);
        pad.Set(DrumPadParams::kLength, len);
        int mode = 0;
        if (const Json* m = k->get("noteOffEnabled"); m && m->isBool()) mode = m->b ? 1 : 0;
        if (const Json* m = k->get("playbackMode"); m && m->isNum()) mode = int(m->n);
        pad.Set(DrumPadParams::kPlayback, float(mode));
        if (const Json* c = k->get("chokeGroup"); c && c->isNum()) pad.Set(DrumPadParams::kChoke, float(c->n));
        if (const Json* m = k->get("mute"); m && m->isBool()) pad.Set(DrumPadParams::kMute, m->b ? 1.f : 0.f);
    }
    pad.json = obj.Dump();
}

using Points = std::vector<gkick_envelope_point_info>;

Points envPoints(const Json* arr)
{
    Points pts;
    if (!arr || !arr->isArr()) return pts;
    for (const Json& p : arr->items)
        if (p.isArr() && p.items.size() >= 2) {
            gkick_envelope_point_info e{};
            e.x = gkick_real(p.items[0].num());
            e.y = gkick_real(p.items[1].num());
            e.control_point = p.items.size() > 2 && p.items[2].isBool() && p.items[2].b;
            pts.push_back(e);
        }
    return pts;
}

const Points kFlat = {{0, 1, false}, {1, 1, false}};

gkick_envelope_apply_type applyType(const Json* o, gkick_envelope_apply_type absent)
{
    if (!o) return absent; // the whole envelope missing: Geonkick's default
    const Json* a = o->get("apply_type");
    return a && a->isNum() ? gkick_envelope_apply_type(int(a->n)) : GEONKICK_ENVELOPE_APPLY_LINEAR;
}

struct Dist {
    bool enabled = false;
    int type = GEONKICK_DISTORTION_SOFT_CLIPPING_TANH;
    float in = 1, out = 1, drive = 1;
    Points driveEnv = kFlat, volumeEnv = kFlat;
};

Dist distortion(const Json* o)
{
    Dist d;
    if (!o || !o->isObj()) return d;
    if (const Json* v = o->get("enabled"); v && v->isBool()) d.enabled = v->b;
    if (const Json* v = o->get("type"); v && v->isNum()) d.type = int(v->n);
    if (const Json* v = o->get("in_limiter"); v && v->isNum()) d.in = float(v->n);
    if (const Json* v = o->get("out_limiter"); v && v->isNum()) d.out = float(v->n);
    if (const Json* v = o->get("volume"); v && v->isNum()) d.out = float(v->n);
    if (const Json* v = o->get("drive"); v && v->isNum()) d.drive = float(v->n);
    if (auto p = envPoints(o->get("drive_env")); !p.empty()) d.driveEnv = p;
    if (auto p = envPoints(o->get("volume_env")); !p.empty()) d.volumeEnv = p;
    return d;
}

void setOscEnv(geonkick* k, size_t osc, geonkick_envelope_type t, const Points& p)
{
    const Points& use = p.empty() ? kFlat : p;
    geonkick_osc_envelope_set_points(k, osc, size_t(t), use.data(), use.size());
}

void setKickEnv(geonkick* k, geonkick_envelope_type t, const Points& p)
{
    const Points& use = p.empty() ? kFlat : p;
    geonkick_kick_envelope_set_points(k, t, use.data(), use.size());
}

// One oscillator (osc: 0..8 = layer * 3 + oscillator), Geonkick's defaults where the preset says nothing
void applyOsc(geonkick* k, size_t osc, const Json* o, float tuneRatio)
{
    auto f = [&](const char* key, double def) { const Json* v = o ? o->get(key) : nullptr; return v && v->isNum() ? v->n : def; };
    auto b = [&](const Json* parent, const char* key, bool def) { const Json* v = parent ? parent->get(key) : nullptr; return v && v->isBool() ? v->b : def; };
    const bool enabled = b(o, "enabled", false);
    if (enabled) geonkick_enable_oscillator(k, osc);
    else geonkick_disable_oscillator(k, osc);
    geonkick_set_osc_function(k, osc, geonkick_osc_func_type(int(f("function", 0))));
    if (const Json* s = o ? o->get("sample") : nullptr; s && s->isStr() && !s->s.empty()) {
        const std::vector<float> data = fromBase64(s->s);
        if (!data.empty()) geonkick_set_osc_sample(k, osc, data.data(), data.size());
    }
    geonkick_set_osc_phase(k, osc, gkick_real(f("phase", 0)));
    geonkick_set_osc_seed(k, osc, unsigned(f("seed", 0)));

    const Json* ampl = o ? o->get("ampl_env") : nullptr;
    geonkick_set_osc_amplitude(k, osc, gkick_real(ampl && ampl->get("amplitude") ? ampl->get("amplitude")->num(.8) : .8));
    setOscEnv(k, osc, GEONKICK_AMPLITUDE_ENVELOPE, envPoints(ampl ? ampl->get("points") : nullptr));

    const Json* freq = o ? o->get("freq_env") : nullptr;
    const double hz = freq && freq->get("amplitude") ? freq->get("amplitude")->num(200) : 200;
    geonkick_set_osc_frequency(k, osc, gkick_real(hz * tuneRatio));
    geonkick_osc_envelope_set_apply_type(k, osc, GEONKICK_FREQUENCY_ENVELOPE, applyType(freq, GEONKICK_ENVELOPE_APPLY_LOGARITHMIC));
    setOscEnv(k, osc, GEONKICK_FREQUENCY_ENVELOPE, envPoints(freq ? freq->get("points") : nullptr));

    const Json* ps = o ? o->get("pitchshift_env") : nullptr;
    geonkick_set_osc_pitch_shift(k, osc, gkick_real(ps && ps->get("amplitude") ? ps->get("amplitude")->num() : 0));
    setOscEnv(k, osc, GEONKICK_PITCH_SHIFT_ENVELOPE, envPoints(ps ? ps->get("points") : nullptr));

    const Json* nd = o ? o->get("noise_density_env") : nullptr;
    geonkick_set_osc_noise_density(k, osc, gkick_real(nd && nd->get("amplitude") ? nd->get("amplitude")->num(1) : 1));
    setOscEnv(k, osc, GEONKICK_NOISE_DENSITY_ENVELOPE, envPoints(nd ? nd->get("points") : nullptr));

    const Json* flt = o ? o->get("filter") : nullptr;
    auto fn = [&](const char* key, double def) { const Json* v = flt ? flt->get(key) : nullptr; return v && v->isNum() ? v->n : def; };
    geonkick_enbale_osc_filter(k, osc, b(flt, "enabled", false));
    geonkick_set_osc_filter_type(k, osc, gkick_filter_type(int(fn("type", 0))));
    geonkick_set_osc_filter_cutoff_freq(k, osc, gkick_real(fn("cutoff", 200)));
    geonkick_set_osc_filter_factor(k, osc, gkick_real(fn("factor", 1)));
    geonkick_osc_envelope_set_apply_type(k, osc, GEONKICK_FILTER_CUTOFF_ENVELOPE, applyType(flt, GEONKICK_ENVELOPE_APPLY_LOGARITHMIC));
    setOscEnv(k, osc, GEONKICK_FILTER_CUTOFF_ENVELOPE, envPoints(flt ? flt->get("cutoff_env") : nullptr));
    setOscEnv(k, osc, GEONKICK_FILTER_Q_ENVELOPE, envPoints(flt ? flt->get("qfactor_env") : nullptr));

    const Dist d = distortion(o ? o->get("distortion") : nullptr);
    setOscEnv(k, osc, GEONKICK_DISTORTION_DRIVE_ENVELOPE, d.driveEnv);
    geonkick_osc_distortion_enable(k, osc, d.enabled);
    geonkick_osc_distortion_set_type(k, osc, gkick_distortion_type(d.type));
    geonkick_osc_distortion_set_in_limiter(k, osc, d.in);
    geonkick_osc_distortion_set_out_limiter(k, osc, d.out);
    geonkick_osc_distortion_set_drive(k, osc, d.drive);

    geonkick_osc_set_fm(k, osc, b(o, "is_fm", false));
    geonkick_osc_set_fm_k(k, osc, gkick_real(f("fm_k", 1.0))); // older presets have none: 1, as Geonkick
}

} // namespace

const std::vector<ParamInfo>& DrumPadParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Key", K::Choice, 0, 127, 36, "", keyNames()},
        {"Level", K::Linear, -36, 12, 0, "dB"},
        {"Tune", K::Linear, -24, 24, 0, "st"},
        {"Length", K::Log, 10, 4000, 300, "ms"},
        {"Cutoff", K::Log, 40, kCutoffOff, kCutoffOff, "Hz"},
        {"Drive", K::Linear, 0, 100, 0, "%"},
        {"Choke", K::Choice, 0, 4, 0, "", {"Off", "Group 1", "Group 2", "Group 3", "Group 4"}},
        {"Playback", K::Choice, 0, 2, 0, "", {"Full length", "Note off stops", "Cut by next hit"}},
        {"Mute", K::Toggle, 0, 1, 0},
    };
    return ps;
}

void DrumPad::Set(int i, float v)
{
    if (i < 0 || i >= DrumPadParams::kCount) return;
    const ParamInfo& p = DrumPadParams::Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    this->p[i] = v;
}

DrumKit::DrumKit() { Reset(); }

void DrumKit::Reset()
{
    name = "Empty kit";
    selected = 0;
    for (int i = 0; i < kPads; ++i) {
        DrumPad& d = pad[i];
        d = DrumPad{};
        const auto& ps = DrumPadParams::Params();
        for (int k = 0; k < DrumPadParams::kCount; ++k) d.p[k] = ps[size_t(k)].def;
        d.p[DrumPadParams::kKey] = float(kFirstKey + i);
    }
}

bool LoadDrumSoundFile(const std::string& path, DrumPad& pad, std::string& error)
{
    std::string text;
    if (!readFile(path, text, error)) return false;
    Json j;
    if (!Json::Parse(text, j, error)) { error = path + ": " + error; return false; }
    if (!j.get("kick")) { error = path + ": not a Geonkick sound (.gkick)"; return false; }
    const float key = pad.p[DrumPadParams::kKey];
    const auto& ps = DrumPadParams::Params();
    for (int k = 0; k < DrumPadParams::kCount; ++k) pad.p[k] = ps[size_t(k)].def;
    pad.p[DrumPadParams::kKey] = key;
    padFromPreset(j, pad);
    return true;
}

bool LoadDrumKitFile(const std::string& path, DrumKit& kit, std::string& error)
{
    std::string text;
    if (!readFile(path, text, error)) return false;
    Json j;
    if (!Json::Parse(text, j, error)) { error = path + ": " + error; return false; }
    const Json* list = j.get("instruments");
    if (!list) list = j.get("percussions"); // older kits
    if (!list || !list->isArr() || list->items.empty()) { error = path + ": no sounds in this kit (.gkit)"; return false; }
    kit.Reset();
    if (const Json* n = j.get("name"); n && n->isStr() && !n->s.empty() && n->s != "Default") kit.name = n->s;
    else kit.name = std::filesystem::path(path).stem().string();
    int i = 0;
    for (const Json& per : list->items) {
        if (i >= DrumKit::kPads) break;
        if (!per.get("kick")) continue;
        padFromPreset(per, kit.pad[i]);
        ++i;
    }
    if (i == 0) { error = path + ": no sounds in this kit (.gkit)"; return false; }
    return true;
}

/* ------------------------------------------------------------ the synth */

DrumSynth::~DrumSynth()
{
    if (k_) geonkick_free(&k_);
}

bool DrumSynth::Create(int rate)
{
    if (k_) return true;
    if (geonkick_create(&k_, rate) != GEONKICK_OK || !k_) { k_ = nullptr; return false; }
    for (size_t i = 0; i < GEONKICK_MAX_INSTRUMENTS; ++i) geonkick_enable_instrument(k_, i, false);
    for (float*& o : outs_) o = junk_;
    outs_[0] = l_;
    outs_[1] = r_;
    holdFrames_ = int64_t(rate) * 5; // the longest sound (4 s) and a little
    geonkick_enable_synthesis(k_, true);
    return true;
}

void DrumSynth::Apply(int index, const DrumPad& pad)
{
    if (!k_ || index < 0 || index >= GEONKICK_MAX_INSTRUMENTS) return;
    geonkick* k = k_;
    const size_t id = size_t(index);
    Json obj;
    std::string err;
    if (!pad.used || pad.json.empty() || !Json::Parse(pad.json, obj, err)) {
        geonkick_enable_instrument(k, id, false);
        return;
    }
    const Json* kick = obj.get("kick");
    auto kf = [&](const Json* o, const char* key, double def) { const Json* v = o ? o->get(key) : nullptr; return v && v->isNum() ? v->n : def; };

    size_t current = 0;
    geonkick_get_current_instrument(k, &current);
    geonkick_enable_synthesis(k, false);
    geonkick_enable_instrument(k, id, true);
    geonkick_set_current_instrument(k, id);
    geonkick_set_instrument_name(k, id, pad.name.c_str(), pad.name.size());
    geonkick_set_playing_key(k, id, (signed char)int(pad.Get(DrumPadParams::kKey)));
    geonkick_set_instrument_channel(k, id, 0); // everything into this channel's one output
    geonkick_set_midi_channel(k, id, GEONKICK_ANY_MIDI_CHANNEL);
    geonkick_instrument_set_playback_mode(k, id, geonkick_playback_mode(int(pad.Get(DrumPadParams::kPlayback))));
    geonkick_set_choke_group(k, id, gkick_choke_group(int(pad.Get(DrumPadParams::kChoke))));
    geonkick_instrument_mute(k, id, pad.Get(DrumPadParams::kMute) >= .5f);
    geonkick_instrument_solo(k, id, false);

    // layers: which of the three oscillator groups sound, and their levels
    bool layer[GKICK_OSC_GROUPS_NUMBER] = {};
    const Json* layers = kick ? kick->get("layers") : nullptr;
    if (layers && layers->isArr()) {
        for (const Json& l : layers->items)
            if (l.isNum() && int(l.n) >= 0 && int(l.n) < GKICK_OSC_GROUPS_NUMBER) layer[int(l.n)] = true;
    } else layer[0] = true;
    const Json* la = kick ? kick->get("layers_amplitude") : nullptr;
    for (size_t g = 0; g < GKICK_OSC_GROUPS_NUMBER; ++g) {
        geonkick_enable_group(k, g, layer[g]);
        geonkick_group_set_amplitude(k, g, gkick_real(la && la->isArr() && g < la->items.size() ? la->items[g].num(1) : 1));
    }
    // the output level: the preset's, with the pad's Level
    geonkick_set_limiter_value(k, gkick_real(kf(kick, "limiter", 1.0) * dbToGain(pad.Get(DrumPadParams::kLevel))));
    // Geonkick's "tuned output" plays a sound on every key, pitched by the key: in a drum machine
    // each pad answers its own key only (Tune sets its pitch)
    geonkick_tune_audio_output(k, id, false);

    // the whole sound: length, amplitude envelope, filter, distortion
    const Json* ampl = kick ? kick->get("ampl_env") : nullptr;
    geonkick_set_length(k, gkick_real(pad.Get(DrumPadParams::kLength) / 1000.0));
    geonkick_kick_set_amplitude(k, gkick_real(kf(ampl, "amplitude", .8)));
    setKickEnv(k, GEONKICK_AMPLITUDE_ENVELOPE, envPoints(ampl ? ampl->get("points") : nullptr));

    const Json* flt = kick ? kick->get("filter") : nullptr;
    bool fltOn = false;
    if (const Json* e = flt ? flt->get("enabled") : nullptr; e && e->isBool()) fltOn = e->b;
    double cutoff = kf(flt, "cutoff", 200);
    int fltType = int(kf(flt, "type", GEONKICK_FILTER_LOW_PASS));
    Points cutoffEnv = envPoints(flt ? flt->get("cutoff_env") : nullptr);
    gkick_envelope_apply_type cutoffApply = applyType(flt, GEONKICK_ENVELOPE_APPLY_LOGARITHMIC);
    const float padCutoff = pad.Get(DrumPadParams::kCutoff);
    if (padCutoff < kCutoffOff * .999f) { // the pad's Cutoff: a plain low pass over the sound, in place of the preset's filter
        fltOn = true;
        fltType = GEONKICK_FILTER_LOW_PASS;
        cutoff = padCutoff;
        cutoffEnv = kFlat;
    }
    geonkick_kick_filter_enable(k, fltOn);
    geonkick_set_kick_filter_type(k, gkick_filter_type(fltType));
    geonkick_kick_set_filter_frequency(k, gkick_real(cutoff));
    geonkick_kick_set_filter_factor(k, gkick_real(kf(flt, "factor", 1)));
    geonkick_kick_env_set_apply_type(k, GEONKICK_FILTER_CUTOFF_ENVELOPE, cutoffApply);
    setKickEnv(k, GEONKICK_FILTER_CUTOFF_ENVELOPE, cutoffEnv);
    setKickEnv(k, GEONKICK_FILTER_Q_ENVELOPE, envPoints(flt ? flt->get("qfactor_env") : nullptr));

    Dist d = distortion(kick ? kick->get("distortion") : nullptr);
    const float drive = pad.Get(DrumPadParams::kDrive) / 100.f;
    if (drive > 0) { // the pad's Drive: more of the preset's distortion, or a tanh saturation
        if (d.enabled) d.drive *= 1 + 4 * drive;
        else {
            d.enabled = true;
            d.type = GEONKICK_DISTORTION_SOFT_CLIPPING_TANH;
            d.in = d.out = 1;
            d.drive = 1 + 9 * drive;
            d.driveEnv = d.volumeEnv = kFlat;
        }
    }
    setKickEnv(k, GEONKICK_DISTORTION_DRIVE_ENVELOPE, d.driveEnv);
    setKickEnv(k, GEONKICK_DISTORTION_VOLUME_ENVELOPE, d.volumeEnv);

    // the nine oscillators (three per layer)
    const float tune = std::pow(2.f, pad.Get(DrumPadParams::kTune) / 12.f);
    for (size_t osc = 0; osc < size_t(GKICK_OSC_GROUPS_NUMBER * GKICK_OSC_GROUP_SIZE); ++osc)
        applyOsc(k, osc, obj.get("osc" + std::to_string(osc)), tune);

    geonkick_distortion_enable(k, d.enabled);
    geonkick_distortion_set_type(k, gkick_distortion_type(d.type));
    geonkick_distortion_set_in_limiter(k, d.in);
    geonkick_distortion_set_out_limiter(k, d.out);
    geonkick_distortion_set_drive(k, d.drive);

    const Json* hum = kick ? kick->get("humanizer") : nullptr;
    bool humOn = false;
    if (const Json* e = hum ? hum->get("enabled") : nullptr; e && e->isBool()) humOn = e->b;
    geonkick_humanizer_enable(k, humOn);
    geonkick_humanizer_set_velocity(k, float(kf(hum, "velocity", 10)));
    geonkick_humanizer_set_timing(k, float(kf(hum, "timing", 5)));

    geonkick_set_current_instrument(k, current);
    geonkick_enable_synthesis(k, true); // the worker renders the changed sounds
}

void DrumSynth::NoteOn(int key, float velocity)
{
    if (!k_) return;
    silent_ = false;
    sinceNote_ = 0;
    geonkick_key_pressed(k_, true, key, std::clamp(int(std::lround(velocity * 127)), 1, 127));
}

void DrumSynth::NoteOff(int key)
{
    if (k_) geonkick_key_pressed(k_, false, key, 0);
}

void DrumSynth::Render(float* out, int frames)
{
    if (!k_) return;
    for (int done = 0; done < frames;) {
        const int n = std::min(kChunk, frames - done);
        std::fill(l_, l_ + n, 0.f);
        std::fill(r_, r_ + n, 0.f);
        std::fill(junk_, junk_ + n, 0.f);
        geonkick_audio_process(k_, outs_, 0, size_t(n)); // adds every pad that plays into l_ / r_
        if (!silent_)
            for (int i = 0; i < n; ++i) {
                out[2 * (done + i)] += l_[i];
                out[2 * (done + i) + 1] += r_[i];
            }
        done += n;
    }
    sinceNote_ += frames;
}

} // namespace daw
