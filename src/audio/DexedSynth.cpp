#include "audio/DexedSynth.h"
#include "engine/EngineMkI.h"
#include "engine/EngineOpl.h"
#include "msfa/controllers.h"
#include "msfa/dx7note.h"
#include "msfa/env.h"
#include "msfa/exp2.h"
#include "msfa/fm_core.h"
#include "msfa/freqlut.h"
#include "msfa/lfo.h"
#include "msfa/pitchenv.h"
#include "msfa/porta.h"
#include "msfa/sin.h"
#include "msfa/tuning.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <mutex>

// Dexed's tuning.cc (with its scale files and JUCE) is not built: only the standard tuning, here.
std::shared_ptr<TuningState> createStandardTuning()
{
    struct Standard : TuningState {
        int32_t midinote_to_logfreq(int midinote) override
        {
            const int base = 50857777; // (1 << 24) * (log2(440) - 69 / 12), as msfa
            return base + (1 << 24) / 12 * std::clamp(midinote, 0, 127);
        }
    };
    return std::make_shared<Standard>();
}

void dexed_trace(const char*, const char*, ...) {} // Dexed's debug log (off)

namespace daw {

/* ------------------------------------------------------------ parameters */

const std::vector<ParamInfo>& DexedParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Engine", K::Choice, 0, 2, 1, "", {"Modern", "Mark I", "OPL"}},
        {"Volume", K::Linear, -24, 12, 0, "dB"},
        {"Bend range", K::Linear, 0, 12, 2, "st"},
        {"Wheel range", K::Linear, 0, 99, 50, ""},
        {"Wheel to pitch", K::Toggle, 0, 1, 1},
        {"Wheel to amp", K::Toggle, 0, 1, 0},
        {"Wheel to EG bias", K::Toggle, 0, 1, 0},
        {"Poly", K::Toggle, 0, 1, 1},
        {"Legato", K::Toggle, 0, 1, 0},
        {"Porta time", K::Linear, 0, 2000, 0, "ms"}, // 0: off
    };
    return ps;
}

void DexedParams::Reset()
{
    const auto& ps = Params();
    for (int i = 0; i < kCount; ++i) p_[i].store(ps[size_t(i)].def, std::memory_order_relaxed);
    voice = InitVoice();
    name = "INIT VOICE";
}

void DexedParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind != ParamInfo::Kind::Linear || i == kBendRange || i == kWheelRange) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

std::array<uint8_t, 156> DexedParams::InitVoice()
{
    std::array<uint8_t, 156> v{};
    for (int b = 0; b < 6; ++b) { // operator 6 first
        uint8_t* o = v.data() + 21 * b;
        for (int k = 0; k < 4; ++k) o[k] = 99;         // rates
        o[4] = o[5] = o[6] = 99;                        // levels 1-3
        o[7] = 0;                                       // level 4
        o[8] = 39;                                      // break point C3
        o[16] = b == 5 ? 99 : 0;                        // output level: operator 1 only
        o[18] = 1;                                      // coarse 1
        o[20] = 7;                                      // detune 0
    }
    for (int k = 0; k < 4; ++k) { v[size_t(126 + k)] = 99; v[size_t(130 + k)] = 50; } // pitch envelope: flat
    v[136] = 1;   // oscillator key sync
    v[137] = 35;  // LFO speed
    v[141] = 1;   // LFO key sync
    v[143] = 3;   // pitch mod sensitivity
    v[144] = 24;  // transpose: C3
    const char* name = "INIT VOICE";
    for (int k = 0; k < 10; ++k) v[size_t(145 + k)] = uint8_t(name[k]);
    v[155] = 0x3f; // all six operators on
    return v;
}

/* ------------------------------------------------------------ voices */

void DexedSynth::Init(int rate)
{
    static std::once_flag tables, rated;
    std::call_once(tables, [] { Exp2::init(); Tanh::init(); Sin::init(); });
    std::call_once(rated, [rate] {
        Freqlut::init(rate);
        Lfo::init(rate);
        PitchEnv::init(rate);
        Env::init_sr(rate);
        Porta::init_sr(rate);
    });
}

DexedSynth::DexedSynth()
    : ctrls_(std::make_unique<Controllers>()), lfo_(std::make_unique<Lfo>()), tuning_(createStandardTuning())
{
    engines_[0] = std::make_unique<FmCore>();
    engines_[1] = std::make_unique<EngineMkI>();
    engines_[2] = std::make_unique<EngineOpl>();
    for (Voice& v : voices_) v.note = std::make_unique<Dx7Note>(tuning_, nullptr);
    Controllers& c = *ctrls_;
    c.pitch_cc = 0x2000;
    c.pitch_step = 0;
    c.masterTune = 0;
    c.modwheel_cc = c.foot_cc = c.breath_cc = c.aftertouch_cc = 0;
    c.portamento_enable_cc = false;
    c.portamento_cc = 0;
    c.portamento_gliss_cc = false;
    c.mpeEnabled = false; // one channel per instrument: plain MIDI
    c.core = engines_[1].get();
    patch_ = DexedParams::InitVoice();
    applyControllers();
    lfo_->reset(patch_.data() + 137);
}

DexedSynth::~DexedSynth() = default;

void DexedSynth::applyControllers()
{
    Controllers& c = *ctrls_;
    if (params_) {
        c.core = engines_[std::clamp(int(params_->Get(DexedParams::kEngine)), 0, 2)].get();
        c.pitch_range_up = c.pitch_range_dn = int(params_->Get(DexedParams::kBendRange));
        c.wheel.range = int(params_->Get(DexedParams::kWheelRange));
        c.wheel.pitch = params_->Get(DexedParams::kWheelPitch) >= .5f;
        c.wheel.amp = params_->Get(DexedParams::kWheelAmp) >= .5f;
        c.wheel.eg = params_->Get(DexedParams::kWheelEg) >= .5f;
    } else c.pitch_range_up = c.pitch_range_dn = 2;
    c.pitch_cc = bend_;
    c.modwheel_cc = wheel_;
    c.refresh();
}

void DexedSynth::SetVoice(const std::array<uint8_t, 156>& v)
{
    patch_ = v;
    lfo_->reset(patch_.data() + 137);
    for (Voice& x : voices_)
        if (x.live) x.note->update(patch_.data(), x.key, 100, 1);
}

int DexedSynth::portaRate(int semis, double seconds)
{
    // msfa's porta (porta.cpp): 2100 * 2^(-0.062 * rate) semitones a second
    const double sps = std::max(1, semis) / std::max(.001, seconds);
    return std::clamp(int(std::lround(std::log2(2100.0 / sps) / .062)), 0, 127);
}

void DexedSynth::NoteOn(int key, int velocity, int from, float glideSec)
{
    if (velocity <= 0) { NoteOff(key); return; }
    key = std::clamp(key, 0, 127);
    const bool poly = !params_ || params_->Get(DexedParams::kPoly) >= .5f;
    const bool legato = params_ && params_->Get(DexedParams::kLegato) >= .5f;
    const double porta = params_ ? params_->Get(DexedParams::kPortaTime) / 1000.0 : 0;
    // the glide: from a note effect's `from`, else (Porta time) from the last note played
    Voice* last = nullptr;
    for (Voice& x : voices_)
        if (x.live && (!last || x.seq > last->seq)) last = &x;
    Voice* src = nullptr;
    double glide = 0;
    if (from >= 0 && glideSec > 0) {
        for (Voice& x : voices_)
            if (x.live && x.key == from && (!src || x.keydown > src->keydown || x.seq > src->seq)) src = &x;
        glide = glideSec;
    } else if (porta > 0 && last && (!legato || last->keydown)) { // (Legato: only while a key is held)
        src = last;
        glide = porta;
    }
    // mono legato: a key while another is held moves that note (no new attack), gliding if Porta time
    if (!poly && legato && last && last->keydown) {
        applyControllers();
        const int semis = std::abs(key - last->key);
        last->note->update(patch_.data(), key, std::clamp(velocity, 1, 127), 1); // (its pitch glides from where it is)
        last->portaCc = glide > 0 ? portaRate(semis, glide) : 0; // (no Porta time: a jump)
        last->key = key;
        last->seq = ++seq_;
        return;
    }
    // Dexed's choice: a silent voice, then one whose key is up, then the same key; oldest first
    bool anyDown = false;
    Voice* best = nullptr;
    int bestScore = -1;
    for (Voice& v : voices_) {
        anyDown |= v.keydown;
        if (&v == src && glide > 0) continue; // (the source must keep its pitch to glide from)
        const int score = (!v.note->isPlaying() || !v.live ? 4 : 0) + (!v.keydown ? 2 : 0) + (v.key == key ? 1 : 0);
        if (!best || score > bestScore || (score == bestScore && v.seq < best->seq)) { best = &v; bestScore = score; }
    }
    if (!anyDown) lfo_->keydown(); // the LFO restarts when the first key goes down
    Voice& v = *best;
    const bool steal = v.live && v.note->isPlaying();
    applyControllers();
    v.note->init(patch_.data(), key, std::clamp(velocity, 1, 127), 1, ctrls_.get());
    if (patch_[136] && !steal) v.note->oscSync(); // oscillator key sync (not when stealing: no click)
    v.portaCc = -1;
    if (src && src != &v && glide > 0 && src->key != key) { // it starts at the source's pitch and slides
        v.note->initPortamento(*src->note);
        v.portaCc = portaRate(std::abs(key - src->key), glide);
    }
    if (!poly) // mono: the other notes end
        for (Voice& x : voices_)
            if (&x != &v && x.live && (x.keydown || x.sustained)) { x.keydown = x.sustained = false; x.note->keyup(); }
    v.key = key;
    v.keydown = true;
    v.sustained = false;
    v.live = true;
    v.seq = ++seq_;
}

void DexedSynth::NoteOff(int key)
{
    for (Voice& v : voices_)
        if (v.live && v.keydown && v.key == key) {
            v.keydown = false;
            if (sustain_) v.sustained = true;
            else v.note->keyup();
            return;
        }
}

void DexedSynth::Sustain(bool on)
{
    sustain_ = on;
    if (!on)
        for (Voice& v : voices_)
            if (v.sustained) { v.sustained = false; v.note->keyup(); }
}

void DexedSynth::ModWheel(int value) { wheel_ = std::clamp(value, 0, 127); }
void DexedSynth::PitchBend(int value14) { bend_ = std::clamp(value14, 0, 16383); }
void DexedSynth::SetMasterTune(float semitones) { ctrls_->masterTune = int(semitones * float(1 << 24) / 12.f); } // (log-frequency units: 1 << 24 an octave)

void DexedSynth::ReleaseAll()
{
    sustain_ = false;
    for (Voice& v : voices_)
        if (v.live && (v.keydown || v.sustained)) { v.keydown = v.sustained = false; v.note->keyup(); }
}

void DexedSynth::Kill()
{
    sustain_ = false;
    for (Voice& v : voices_) v.live = v.keydown = v.sustained = false;
    pendingPos_ = 64;
}

int DexedSynth::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.live;
    return n;
}

void DexedSynth::block(float* mono)
{
    applyControllers();
    AlignedBuf<int32_t, N> buf;
    std::fill(mono, mono + N, 0.f);
    const int32_t lfoValue = lfo_->getsample(), lfoDelay = lfo_->getdelay();
    for (Voice& v : voices_) {
        if (!v.live) continue;
        if (!v.keydown && !v.sustained && !v.note->isPlaying()) { v.live = false; continue; }
        std::fill(buf.get(), buf.get() + N, 0);
        ctrls_->portamento_enable_cc = v.portaCc >= 0; // its own glide rate (Porta time / a note effect's glide)
        ctrls_->portamento_cc = std::max(0, v.portaCc);
        v.note->compute(buf.get(), lfoValue, lfoDelay, ctrls_.get());
        for (int j = 0; j < N; ++j) { // msfa's output scaling, as Dexed
            const int32_t val = buf.get()[j] >> 4;
            const int clip = val < -(1 << 24) ? -0x8000 : val >= (1 << 24) ? 0x7fff : val >> 9;
            mono[j] += std::clamp(float(clip) / float(0x8000), -1.f, 1.f);
        }
    }
}

void DexedSynth::Render(float* out, int frames)
{
    const float vol = params_ ? std::pow(10.f, params_->Get(DexedParams::kVolume) / 20) : 1.f;
    for (int i = 0; i < frames;) {
        if (pendingPos_ >= N) {
            if (Active() == 0) return; // silent: nothing to add
            block(pending_);
            pendingPos_ = 0;
        }
        const int n = std::min(frames - i, N - pendingPos_);
        for (int k = 0; k < n; ++k) {
            const float s = pending_[pendingPos_ + k] * vol;
            out[2 * (i + k)] += s;
            out[2 * (i + k) + 1] += s;
        }
        pendingPos_ += n;
        i += n;
    }
}

} // namespace daw
