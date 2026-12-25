#include "audio/Engine.h"
#include "audio/ModFx.h"
#include <alsa/asoundlib.h>
#include <xmmintrin.h>
#include <algorithm>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#define TSF_IMPLEMENTATION
#include "tsf.h"

namespace daw {

namespace {
constexpr int kBlock = 128;          // frames rendered per inner block
constexpr int kMaxVoicesPerCh = 64;  // preallocated, so note-ons never allocate
constexpr float kFaderExp = 3.1063f; // 2 * 0.8^k == 1  ->  0 dB at 80 %

// GM-ish starting rack
constexpr int kDefaultProgram[kChannels] = {0, 33, 48, 25, 81, 89, 61, 73, 4, 0, 11, 19, 56, 40, 29, 95,
                                            1, 5, 16, 24, 27, 32, 38, 42, 50, 52, 57, 65, 71, 80, 88, 98};
bool validCh(int ch) { return ch >= 0 && ch < kChannels; }
bool validFx(int ch) { return ch >= 0 && ch < kFxChains; }
} // namespace


float FaderToGain(float pos) { return pos <= 0 ? 0.f : 2.f * std::pow(std::clamp(pos, 0.f, 1.f), kFaderExp); }
float GainToFader(float gain) { return gain <= 0 ? 0.f : std::clamp(std::pow(gain / 2.f, 1.f / kFaderExp), 0.f, 1.f); }
float GainToDb(float gain) { return gain <= 1e-6f ? -120.f : 20.f * std::log10(gain); }

Engine& Audio()
{
    static Engine e;
    return e;
}

Engine::Engine()
{
    for (int c = 0; c < kChannels; ++c) {
        wantBank_[c] = c == kDrumChannel ? 128 : 0;
        wantProgram_[c] = kDefaultProgram[c];
        chBank_[c] = wantBank_[c].load();
        chProgram_[c] = wantProgram_[c].load();
        noteCount_[c] = 0;
        for (auto& k : keys_[c]) k = 0;
    }
    for (int c = 0; c < kChannels; ++c) {
        samplers_[c].SetParams(&sampler[c]);
        hexSynths_[c].SetParams(&hex[c]);
        monoSynths_[c].SetParams(&mono[c]);
        stringSynths_[c].SetParams(&strings[c]);
        guitarSynths_[c].SetParams(&guitar[c]);
        padSynths_[c].SetParams(&pad[c]);
        oneSynths_[c].SetParams(&one[c]);
        wt2Synths_[c].SetParams(&wt2[c]);
        squeeSynths_[c].SetParams(&squee[c]);
        acidSynths_[c].SetParams(&acid[c]);
        oldSynths_[c].SetParams(&old[c]);
        ngenSynths_[c].SetParams(&ngen[c]);
        chipSynths_[c].SetParams(&chip[c]);
        granSynths_[c].SetParams(&gran[c]);
        addSynths_[c].SetParams(&additive[c]);
        spcSynths_[c].SetParams(&spectral[c]);
        dsampSynths_[c].SetParams(&dsamp[c]);
        tap_[c].assign(kBlock * 2, 0.f); // audio taps: allocated here, not on the audio thread
        in_[c].assign(kBlock * 2, 0.f);  // inputs from routed Audio Clips
        slicerSynths_[c].SetParams(&slicer[c]);
        wtSynths_[c].SetParams(&wt[c]);
        sfBase_[c] = sfLogical_[c] = -1;
    }
    master.gain = 0.8f;
    queue_.reserve(1024);
    active_.reserve(2048);
    work_.reserve(1024);
}

Engine::~Engine()
{
    StopDevice();
    for (auto& chain : fx_) chain.clear();
    for (tsf*& t : synth_) { if (t) tsf_close(t); t = nullptr; }
}

/* ------------------------------------------------------------ soundfont */

void Engine::setupInstance(tsf* t, int ch)
{
    tsf_set_output(t, TSF_STEREO_INTERLEAVED, sampleRate_, 0.f);
    tsf_set_max_voices(t, kMaxVoicesPerCh);
    // allocates the channel table up to ch, so audio-thread calls never allocate
    tsf_channel_set_pitchrange(t, ch, 24.f); // +-24: room for glides; the user's bend (+-2) is scaled into it
}

const std::vector<ParamInfo>& SfParams::Params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = {
        {"Envelope", K::Toggle, 0, 1, 0},
        {"Attack", K::Log, 1, 5000, 5, "ms", {}, -1},
        {"Decay", K::Log, 5, 10000, 300, "ms"},
        {"Sustain", K::Linear, 0, 100, 80, "%"},
        {"Release", K::Log, 5, 10000, 300, "ms"},
    };
    return ps;
}

void SfParams::Reset()
{
    for (int i = 0; i < kCount; ++i) p_[i].store(Params()[size_t(i)].def, std::memory_order_relaxed);
}

void SfParams::Set(int i, float v)
{
    if (i < 0 || i >= kCount) return;
    const ParamInfo& p = Params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind == ParamInfo::Kind::Toggle) v = std::round(v);
    p_[i].store(v, std::memory_order_relaxed);
}

Engine::SoundFontFile::~SoundFontFile()
{
    if (base) tsf_close(base);
}

std::shared_ptr<const Engine::SoundFontFile> Engine::OpenSoundFont(const std::string& path, std::string& error)
{
    if (auto it = sfCache_.find(path); it != sfCache_.end())
        if (auto f = it->second.lock()) return f;
    auto f = std::make_shared<SoundFontFile>();
    f->path = path;
    f->base = tsf_load_filename(path.c_str());
    if (!f->base) { error = "cannot load SoundFont: " + path; return nullptr; }
    const int n = tsf_get_presetcount(f->base);
    for (int i = 0; i < n; ++i) f->presets.push_back({f->base->presets[i].bank, f->base->presets[i].preset, tsf_get_presetname(f->base, i)});
    std::sort(f->presets.begin(), f->presets.end(), [](const Preset& a, const Preset& b) {
        return a.bank != b.bank ? a.bank < b.bank : a.program < b.program;
    });
    sfCache_[path] = f;
    return f;
}

bool Engine::SetChannelSoundFont(int ch, const std::string& path, std::string& error)
{
    if (!validCh(ch)) { error = "bad channel"; return false; }
    auto file = OpenSoundFont(path, error);
    if (!file) return false;
    if (uiSf_[ch] == file) return true;
    tsf* t = tsf_copy(file->base);
    if (!t) { error = "out of memory"; return false; }
    setupInstance(t, ch);
    tsf* old;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        old = synth_[ch];
        synth_[ch] = t;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
        sfBase_[ch] = sfLogical_[ch] = -1;
        applyProgram(ch, wantBank_[ch], wantProgram_[ch]);
    }
    if (old) tsf_close(old);
    uiSf_[ch] = std::move(file);
    return true;
}

void Engine::ClearChannelSoundFont(int ch)
{
    if (!validCh(ch)) return;
    tsf* old;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        old = synth_[ch];
        synth_[ch] = nullptr;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
        sfBase_[ch] = sfLogical_[ch] = -1;
    }
    if (old) tsf_close(old);
    uiSf_[ch].reset();
    sf[ch].Reset();
}

const std::vector<Preset>& Engine::Presets(int ch) const
{
    static const std::vector<Preset> none;
    return HasSoundFont(ch) ? uiSf_[ch]->presets : none;
}

const Preset* Engine::FindPreset(int ch, int bank, int program) const
{
    for (const Preset& p : Presets(ch))
        if (p.bank == bank && p.program == program) return &p;
    return nullptr;
}

// A custom ADSR (if the channel has one) onto the voices the last note-on started: TinySoundFont
// set them up from the preset's region envelope; they are set up again from this one.
void Engine::sfEnvelope(tsf* t, int ch)
{
    const SfParams& p = sf[ch];
    if (p.Get(SfParams::kEnvelope) < .5f) return;
    const unsigned started = t->voicePlayIndex - 1;
    for (int i = 0; i < t->voiceNum; ++i) {
        tsf_voice& v = t->voices[i];
        if (v.playingPreset == -1 || v.playIndex != started || !v.region) continue;
        tsf_envelope e = v.region->ampenv; // seconds, sustain as a gain
        e.delay = 0;
        e.hold = 0;
        e.keynumToHold = e.keynumToDecay = 0;
        e.attack = p.Get(SfParams::kAttack) / 1000.f;
        e.decay = p.Get(SfParams::kDecay) / 1000.f;
        e.sustain = p.Get(SfParams::kSustain) / 100.f;
        e.release = p.Get(SfParams::kRelease) / 1000.f;
        tsf_voice_envelope_setup(&v.ampenv, &e, v.playingKey, v.ampenv.midiVelocity, TSF_TRUE, t->outSampleRate);
    }
}

// Audio thread (or UI thread while holding synthMutex_).
void Engine::applyProgram(int ch, int bank, int program)
{
    tsf* t = synth_[ch];
    if (!t) return;
    bool ok = tsf_channel_set_bank_preset(t, ch, bank, program);
    if (!ok && bank >= 128) ok = tsf_channel_set_bank_preset(t, ch, 128, 0);
    if (!ok) ok = tsf_channel_set_bank_preset(t, ch, 0, program);
    if (!ok) ok = tsf_channel_set_presetindex(t, ch, 0);
    chBank_[ch] = tsf_channel_get_preset_bank(t, ch);
    chProgram_[ch] = tsf_channel_get_preset_number(t, ch);
}

/* ------------------------------------------------------------ sampler */

bool Engine::LoadSample(int ch, const std::string& path, std::string& error)
{
    if (!validCh(ch)) { error = "bad channel"; return false; }
    std::shared_ptr<const SampleData> s = LoadWav(path, error);
    if (!s) return false;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(s);
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch] = std::move(s); // the previous sample is freed here, on the UI thread
    samplerMode_[ch] = true;
    return true;
}

void Engine::ClearSample(int ch)
{
    if (!IsSampler(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetEmptySampler(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = true;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetDexed(int ch)
{
    if (!validCh(ch)) return;
    if (!dexedSynths_[ch]) { // first use: create and fill it before the audio thread can see it
        DexedSynth::Init(sampleRate_);
        auto s = std::make_unique<DexedSynth>();
        s->SetParams(&dexed[ch]);
        s->SetVoice(dexed[ch].voice);
        std::lock_guard<std::mutex> lock(synthMutex_);
        dexedSynths_[ch] = std::move(s);
    } else SendDexedVoice(ch);
    std::lock_guard<std::mutex> lock(synthMutex_);
    if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
    samplers_[ch].SetSample(nullptr);
    samplerMode_[ch] = false;
    hexSynths_[ch].Kill();
    hexMode_[ch] = false;
    monoSynths_[ch].Kill();
    monoMode_[ch] = false;
    stringSynths_[ch].Kill();
    stringMode_[ch] = false;
    guitarSynths_[ch].Kill();
    guitarMode_[ch] = false;
    padSynths_[ch].Kill();
    padMode_[ch] = false;
    oneSynths_[ch].Kill();
    oneMode_[ch] = false;
    wt2Synths_[ch].Kill();
    wt2Mode_[ch] = false;
    squeeSynths_[ch].Kill();
    squeeMode_[ch] = false;
    acidSynths_[ch].Kill();
    acidMode_[ch] = false;
    oldSynths_[ch].Kill();
    oldMode_[ch] = false;
    ngenSynths_[ch].Kill();
    ngenMode_[ch] = false;
    chipSynths_[ch].Kill();
    chipMode_[ch] = false;
    dsampSynths_[ch].Kill();
    dsampMode_[ch] = false;
    if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
    vocalMode_[ch] = false;
    granSynths_[ch].Kill();
    granMode_[ch] = false;
    addSynths_[ch].Kill();
    addMode_[ch] = false;
    spcSynths_[ch].Kill();
    spcMode_[ch] = false;
    emptyMode_[ch] = false;
    if (drumSynths_[ch]) drumSynths_[ch]->Kill();
    drumMode_[ch] = false;
    slicerSynths_[ch].Kill();
    slicerMode_[ch] = false;
    wtSynths_[ch].Kill();
    wtMode_[ch] = false;
    dexedSynths_[ch]->Kill();
    dexedMode_[ch] = true;
    std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    uiSample_[ch].reset();
}

void Engine::SendDexedVoice(int ch)
{
    if (!validCh(ch) || !dexedSynths_[ch]) return;
    std::lock_guard<std::mutex> lock(synthMutex_);
    dexedSynths_[ch]->SetVoice(dexed[ch].voice);
}

void Engine::SetWavetableSynth(int ch)
{
    if (!validCh(ch)) return;
    std::lock_guard<std::mutex> lock(synthMutex_);
    if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
    samplers_[ch].SetSample(nullptr);
    samplerMode_[ch] = false;
    hexSynths_[ch].Kill();
    hexMode_[ch] = false;
    monoSynths_[ch].Kill();
    monoMode_[ch] = false;
    stringSynths_[ch].Kill();
    stringMode_[ch] = false;
    guitarSynths_[ch].Kill();
    guitarMode_[ch] = false;
    padSynths_[ch].Kill();
    padMode_[ch] = false;
    oneSynths_[ch].Kill();
    oneMode_[ch] = false;
    wt2Synths_[ch].Kill();
    wt2Mode_[ch] = false;
    squeeSynths_[ch].Kill();
    squeeMode_[ch] = false;
    acidSynths_[ch].Kill();
    acidMode_[ch] = false;
    oldSynths_[ch].Kill();
    oldMode_[ch] = false;
    ngenSynths_[ch].Kill();
    ngenMode_[ch] = false;
    chipSynths_[ch].Kill();
    chipMode_[ch] = false;
    dsampSynths_[ch].Kill();
    dsampMode_[ch] = false;
    if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
    vocalMode_[ch] = false;
    granSynths_[ch].Kill();
    granMode_[ch] = false;
    addSynths_[ch].Kill();
    addMode_[ch] = false;
    spcSynths_[ch].Kill();
    spcMode_[ch] = false;
    emptyMode_[ch] = false;
    if (drumSynths_[ch]) drumSynths_[ch]->Kill();
    drumMode_[ch] = false;
    slicerSynths_[ch].Kill();
    slicerMode_[ch] = false;
    if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
    dexedMode_[ch] = false;
    wtSynths_[ch].Kill();
    wtMode_[ch] = true;
    std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    uiSample_[ch].reset();
}

void Engine::SetWt2(int ch)
{
    if (!validCh(ch)) return;
    wt2Synths_[ch].Start(); // the comb filters' delay lines, the first time (before the lock)
    std::lock_guard<std::mutex> lock(synthMutex_);
    if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
    samplers_[ch].SetSample(nullptr);
    samplerMode_[ch] = false;
    hexSynths_[ch].Kill();
    hexMode_[ch] = false;
    monoSynths_[ch].Kill();
    monoMode_[ch] = false;
    stringSynths_[ch].Kill();
    stringMode_[ch] = false;
    guitarSynths_[ch].Kill();
    guitarMode_[ch] = false;
    padSynths_[ch].Kill();
    padMode_[ch] = false;
    oneSynths_[ch].Kill();
    oneMode_[ch] = false;
    wt2Synths_[ch].Kill();
    wt2Mode_[ch] = true;
    squeeSynths_[ch].Kill();
    squeeMode_[ch] = false;
    acidSynths_[ch].Kill();
    acidMode_[ch] = false;
    oldSynths_[ch].Kill();
    oldMode_[ch] = false;
    ngenSynths_[ch].Kill();
    ngenMode_[ch] = false;
    chipSynths_[ch].Kill();
    chipMode_[ch] = false;
    dsampSynths_[ch].Kill();
    dsampMode_[ch] = false;
    if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
    vocalMode_[ch] = false;
    granSynths_[ch].Kill();
    granMode_[ch] = false;
    addSynths_[ch].Kill();
    addMode_[ch] = false;
    spcSynths_[ch].Kill();
    spcMode_[ch] = false;
    emptyMode_[ch] = false;
    if (drumSynths_[ch]) drumSynths_[ch]->Kill();
    drumMode_[ch] = false;
    slicerSynths_[ch].Kill();
    slicerMode_[ch] = false;
    if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
    dexedMode_[ch] = false;
    wtSynths_[ch].Kill();
    wtMode_[ch] = false;
    std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    uiSample_[ch].reset();
}

void Engine::SetSquee(int ch)
{
    if (!validCh(ch)) return;
    SqueeSynth::Prepare(); // the waves, the first time (before the lock)
    std::lock_guard<std::mutex> lock(synthMutex_);
    if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
    samplers_[ch].SetSample(nullptr);
    samplerMode_[ch] = false;
    hexSynths_[ch].Kill();
    hexMode_[ch] = false;
    monoSynths_[ch].Kill();
    monoMode_[ch] = false;
    stringSynths_[ch].Kill();
    stringMode_[ch] = false;
    guitarSynths_[ch].Kill();
    guitarMode_[ch] = false;
    padSynths_[ch].Kill();
    padMode_[ch] = false;
    oneSynths_[ch].Kill();
    oneMode_[ch] = false;
    wt2Synths_[ch].Kill();
    wt2Mode_[ch] = false;
    squeeSynths_[ch].Kill();
    squeeMode_[ch] = true;
    acidSynths_[ch].Kill();
    acidMode_[ch] = false;
    oldSynths_[ch].Kill();
    oldMode_[ch] = false;
    ngenSynths_[ch].Kill();
    ngenMode_[ch] = false;
    chipSynths_[ch].Kill();
    chipMode_[ch] = false;
    dsampSynths_[ch].Kill();
    dsampMode_[ch] = false;
    if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
    vocalMode_[ch] = false;
    granSynths_[ch].Kill();
    granMode_[ch] = false;
    addSynths_[ch].Kill();
    addMode_[ch] = false;
    spcSynths_[ch].Kill();
    spcMode_[ch] = false;
    emptyMode_[ch] = false;
    if (drumSynths_[ch]) drumSynths_[ch]->Kill();
    drumMode_[ch] = false;
    slicerSynths_[ch].Kill();
    slicerMode_[ch] = false;
    if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
    dexedMode_[ch] = false;
    wtSynths_[ch].Kill();
    wtMode_[ch] = false;
    std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    uiSample_[ch].reset();
}

void Engine::SetWt2Table(int ch, int osc, std::shared_ptr<const Wavetable> t)
{
    if (!validCh(ch) || osc < 0 || osc >= Wt2Params::kOscs) return;
    wt2[ch].table[osc] = t ? t->id : WavetableDefaultId();
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        t = wt2Synths_[ch].SetTable(osc, std::move(t));
    }
    // t (the previous table) is released here, on the UI thread
}

void Engine::SetWavetable(int ch, int osc, std::shared_ptr<const Wavetable> t)
{
    if (!validCh(ch) || osc < 0 || osc > 1) return;
    wt[ch].table[osc] = t ? t->id : WavetableDefaultId();
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        t = wtSynths_[ch].SetTable(osc, std::move(t));
    }
    // t (the previous table) is released here, on the UI thread
}

void Engine::SetSlicer(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetSlices(int ch, std::shared_ptr<const SliceSet> set)
{
    if (!validCh(ch)) return;
    std::shared_ptr<const SliceSet> old;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        old = slicerSynths_[ch].SetSlices(set);
    }
    uiSlices_[ch] = std::move(set); // the old set (and maybe its sample) is freed here, on the UI thread
}

void Engine::SetMonoSynth(int ch)
{
    if (!validCh(ch)) return;
    monoSynths_[ch].Prepare(sampleRate_); // allocates, before the lock (the audio thread does not use it while off)
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        monoMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetStringSynth(int ch)
{
    if (!validCh(ch)) return;
    stringSynths_[ch].Prepare(sampleRate_); // allocates its delay lines, before the lock (off: the audio thread does not use it)
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        stringMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetGuitar(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        guitarMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetPad(int ch)
{
    if (!validCh(ch)) return;
    padSynths_[ch].Start(sampleRate_); // its builder thread and first loops (before the lock)
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        padMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetOne(int ch)
{
    if (!validCh(ch)) return;
    oneSynths_[ch].Start(sampleRate_); // its engine, the first time (before the lock)
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        oneMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetAcidSynth(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetOldtimer(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetNoiseGen(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        emptyMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetChip(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        emptyMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = true;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}
void Engine::SetGranular(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        emptyMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetAdditive(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        emptyMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = true;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetSpectral(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        emptyMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetGranularSample(int ch, std::shared_ptr<const SampleData> smp)
{
    if (!validCh(ch)) return;
    std::shared_ptr<const SampleData> old;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        old = granSynths_[ch].SetSample(smp);
    }
    uiGran_[ch] = std::move(smp); // the old one is freed here, on the UI thread
}

void Engine::SetVocal(int ch)
{
    if (!validCh(ch)) return;
    makeVocal(ch);
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        emptyMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = true;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::makeVocal(int ch)
{
    if (vocalSynths_[ch]) return;
    auto v = std::make_unique<VocalSynth>(); // first use: made before the audio thread can see it
    v->SetParams(&vocal[ch]);
    std::lock_guard<std::mutex> lock(synthMutex_);
    vocalSynths_[ch] = std::move(v);
}

bool Engine::SetVocalVoice(int ch, const std::string& path, std::string& error)
{
    if (!validCh(ch)) return false;
    makeVocal(ch);
    return vocalSynths_[ch]->SetVoice(path, error); // (its own lock; the voices stop)
}

std::string Engine::VocalVoice(int ch) const { return validCh(ch) && vocalSynths_[ch] ? vocalSynths_[ch]->VoicePath() : std::string(); }


void Engine::SetDrumSampler(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        emptyMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = true;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetDrumPads(int ch, std::shared_ptr<const DrumPadSet> pads)
{
    if (!validCh(ch)) return;
    std::shared_ptr<const DrumPadSet> old;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        old = dsampSynths_[ch].SetKit(pads);
    }
    uiPads_[ch] = std::move(pads); // the old pads (and maybe samples) are freed here, on the UI thread
}

void Engine::SetEmptyChannel(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetDrumSynth(int ch)
{
    if (!validCh(ch)) return;
    if (!drumSynths_[ch]) { // first use: make it before the audio thread can see it
        auto d = std::make_unique<DrumSynth>();
        d->Prepare(sampleRate_);
        d->SetKit(&drum[ch]);
        std::lock_guard<std::mutex> lock(synthMutex_);
        drumSynths_[ch] = std::move(d);
    }
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        drumSynths_[ch]->Kill();
        drumMode_[ch] = true;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

void Engine::SetHexSynth(int ch)
{
    if (!validCh(ch)) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        if (synth_[ch]) tsf_channel_sounds_off_all(synth_[ch], ch);
        samplers_[ch].SetSample(nullptr);
        samplerMode_[ch] = false;
        hexSynths_[ch].Kill();
        hexMode_[ch] = true;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
        std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
    }
    uiSample_[ch].reset();
}

/* ------------------------------------------------------------ effects */

Effect* Engine::AddFx(int ch, const std::string& type, int at)
{
    if (!validFx(ch)) return nullptr; // (a chain has no length limit)
    std::unique_ptr<Effect> fx = MakeEffect(type);
    if (!fx) return nullptr;
    fx->Prepare(sampleRate_); // allocates its buffers here, on the UI thread
    if (auto* sc = dynamic_cast<Sidechain*>(fx.get())) { // next free ID (a loaded song sets its own afterwards)
        int id = nextSidechainId_;
        for (const SidechainInfo& s : Sidechains()) id = std::max(id, s.id + 1);
        if (id > kMaxSidechainId) return nullptr;
        sc->Set(Sidechain::kId, float(id));
        nextSidechainId_ = id + 1;
    }
    if (fx->IsNoteFx() && ch >= kMasterFx) return nullptr; // the master and the buses have no notes
    Effect* raw = fx.get();
    auto& chain = fx_[ch];
    const int nNote = NoteFxCount(ch), nMod = ModFxCount(ch);
    // its section: modulators, then note effects, then audio effects
    const int lo = fx->IsModFx() ? 0 : fx->IsNoteFx() ? nMod : nNote, hi = fx->IsModFx() ? nMod : fx->IsNoteFx() ? nNote : int(chain.size());
    const size_t pos = size_t(at < 0 ? hi : std::clamp(at, lo, hi));
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        chain.insert(chain.begin() + long(pos), std::move(fx));
        const int before = int(chain.size()) - 1; // (a song being loaded: targets past the end are effects still to come)
        remapModTargets(ch, [&](int x) { return x >= int(pos) && x < before ? x + 1 : x; }); // the effects after it moved down one
    }
    ++fxRev_;
    return raw;
}

void Engine::RemoveFx(int ch, int i)
{
    if (!Fx(ch, i)) return;
    std::unique_ptr<Effect> gone;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        gone = std::move(fx_[ch][size_t(i)]);
        fx_[ch].erase(fx_[ch].begin() + i);
        remapModTargets(ch, [&](int x) { return x == i ? -1 : x > i ? x - 1 : x; }); // -1: its target went
    }
    ++fxRev_; // `gone` is freed here, outside the lock
}

// synthMutex_ held: the chain changed: the modulators aiming at an effect follow it (to: old place -> new, -1 gone)
template <class Map> void Engine::remapModTargets(int ch, Map to)
{
    for (const auto& fx : fx_[ch]) {
        if (!fx->IsModFx() || int(fx->Get(ModFx::kTKind)) - 1 != SeqLane::Fx) continue;
        const int n = to(int(fx->Get(ModFx::kTIndex)));
        if (n < 0) fx->Set(ModFx::kTKind, 0);
        else fx->Set(ModFx::kTIndex, float(n));
    }
}

int Engine::ModFxCount(int ch) const
{
    int n = 0;
    for (int i = 0; i < FxCount(ch); ++i) n += Fx(ch, i)->IsModFx();
    return n;
}

int Engine::NoteFxCount(int ch) const
{
    int n = 0;
    for (int i = 0; i < FxCount(ch); ++i) n += Fx(ch, i)->IsNoteFx();
    return n;
}

bool Engine::MoveFx(int ch, int i, int delta)
{
    const int j = i + delta;
    if (!Fx(ch, i) || !Fx(ch, j) || Fx(ch, i)->IsNoteFx() != Fx(ch, j)->IsNoteFx() || Fx(ch, i)->IsModFx() != Fx(ch, j)->IsModFx()) return false;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        std::swap(fx_[ch][size_t(i)], fx_[ch][size_t(j)]);
        remapModTargets(ch, [&](int x) { return x == i ? j : x == j ? i : x; });
    }
    ++fxRev_;
    return true;
}

void Engine::ClearFx(int ch)
{
    if (!FxCount(ch)) return;
    std::vector<std::unique_ptr<Effect>> gone;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        gone.swap(fx_[ch]);
    }
    ++fxRev_;
}

bool Engine::AddBus()
{
    const int n = buses_.load();
    if (n >= kMaxBuses) return false;
    Strip& s = bus[n];
    s.gain = 1.f;
    s.pan = 0.f;
    s.mute = false;
    s.solo = false;
    s.pre = false;
    s.route = -1;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        busBuf_[n].assign(kBlock * 2, 0.f); // allocated here, not on the audio thread
        buses_ = n + 1;
    }
    ++fxRev_;
    return true;
}

void Engine::RemoveLastBus()
{
    const int n = buses_.load();
    if (n <= 0) return;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        buses_ = n - 1;
    }
    ClearFx(kBusFx + n - 1);
    for (Strip& s : strip)
        s.send[n - 1] = 0.f;
    ++fxRev_;
}

void Engine::SetBuses(int n)
{
    n = std::clamp(n, 0, kMaxBuses);
    while (buses_.load() > n) RemoveLastBus();
    while (buses_.load() < n) AddBus();
}

std::vector<Engine::SidechainInfo> Engine::Sidechains() const
{
    std::vector<SidechainInfo> out;
    for (int c = 0; c < kFxChains; ++c)
        for (int i = 0; i < FxCount(c); ++i)
            if (const auto* sc = dynamic_cast<const Sidechain*>(Fx(c, i))) out.push_back({sc->Id(), c, i});
    std::sort(out.begin(), out.end(), [](const SidechainInfo& a, const SidechainInfo& b) { return a.id < b.id; });
    return out;
}

std::string Engine::ChannelName(int ch) const
{
    if (IsDexed(ch)) return "FM " + dexed[ch].name;
    if (IsWavetable(ch)) {
        std::string n = wt[ch].table[0];
        if (n.rfind("builtin:", 0) == 0) n = n.substr(8);
        else n = std::filesystem::path(n).stem().string();
        return "Wavetable " + n;
    }
    if (IsWt2(ch)) {
        std::string n = wt2[ch].table[0];
        if (n.rfind("builtin:", 0) == 0) n = n.substr(8);
        else if (n.rfind("drawn:", 0) == 0) n = "Drawn";
        else n = std::filesystem::path(n.rfind("audio:", 0) == 0 ? n.substr(6) : n).stem().string();
        return "Wavetable 2 " + n;
    }
    if (IsSquee(ch)) return "Squee " + squee[ch].patchName;
    if (IsMono(ch)) return "Mono";
    if (IsString(ch)) return "String";
    if (IsGuitar(ch)) return "Guitar";
    if (IsPad(ch)) return "Pad";
    if (IsOne(ch)) return "One";
    if (IsAcid(ch)) return "Acid";
    if (IsOldtimer(ch)) return "Oldtimer";
    if (IsEmptyChannel(ch)) return "Empty";
    if (IsDrumSampler(ch)) return "Drum Sampler";
    if (IsAdditive(ch)) return "Additive";
    if (IsSpectral(ch)) return "Spectral";
    if (IsGranular(ch)) return uiGran_[ch] ? "Granular " + uiGran_[ch]->name : std::string("Granular (empty)");
    if (IsVocal(ch)) {
        const auto& snd = VocalParams::Params()[VocalParams::kSound].choices;
        const std::string voice = vocalSynths_[ch] ? vocalSynths_[ch]->VoiceName() : std::string();
        return "Vocal " + (voice.empty() ? std::string("(no voice)") : voice) + " " + snd[size_t(std::clamp(int(vocal[ch].Get(VocalParams::kSound)), 0, int(snd.size()) - 1))];
    }
    if (IsChip(ch)) {
        const auto& ps = ChipParams::Params();
        return std::string("Chip ") + ps[ChipParams::kChip].choices[size_t(std::clamp(int(chip[ch].Get(ChipParams::kChip)), 0, 3))] + " " +
               ps[ChipParams::kChannel].choices[size_t(std::clamp(int(chip[ch].Get(ChipParams::kChannel)), 0, 4))];
    }
    if (IsNoiseGen(ch)) {
        const auto& t = NoiseGenParams::Params()[NoiseGenParams::kType].choices;
        return std::string("Noise ") + t[size_t(std::clamp(int(ngen[ch].Get(NoiseGenParams::kType)), 0, int(t.size()) - 1))];
    }
    if (IsDrumSynth(ch)) return "Drum Synth";
    if (IsSlicer(ch)) return uiSlices_[ch] && uiSlices_[ch]->sample ? "Slicer " + uiSlices_[ch]->sample->name : std::string("Slicer (empty)");
    if (IsHexSynth(ch)) {
        const auto& w = HexParams::Params()[HexParams::kWave].choices;
        return std::string("HexWave ") + w[size_t(std::clamp(int(hex[ch].Get(HexParams::kWave)), 0, int(w.size()) - 1))];
    }
    if (IsSampler(ch)) return uiSample_[ch] ? uiSample_[ch]->name : std::string("Sampler (empty)");
    if (!HasSoundFont(ch)) return "---";
    const Preset* p = FindPreset(ch, ChannelBank(ch), ChannelProgram(ch));
    return p ? p->name : std::string("---");
}

// synthMutex_ held
void Engine::chNoteOn(int ch, int key, int vel)
{
    if (noteFxOn_[ch]) noteIn_[ch].push({true, key, vel});
    else instNoteOn(ch, key, vel);
}

void Engine::chNoteOff(int ch, int key)
{
    if (noteFxOn_[ch]) noteIn_[ch].push({false, key, 0});
    else instNoteOff(ch, key);
}

void Engine::instNoteOn(int ch, int key, int vel, int from, float glideMs)
{
    for (const auto& fx : fx_[ch]) if (!fx->IsNoteFx()) fx->HearNote(key, true);
    if (hexMode_[ch].load(std::memory_order_relaxed)) { hexSynths_[ch].NoteOn(key, vel / 127.f, from, glideMs / 1000.f); return; }
    if (monoMode_[ch].load(std::memory_order_relaxed)) { monoSynths_[ch].NoteOn(key, vel / 127.f, from, glideMs / 1000.f); return; }
    if (stringMode_[ch].load(std::memory_order_relaxed)) { stringSynths_[ch].NoteOn(key, vel / 127.f); return; } // a pluck: no glide
    if (guitarMode_[ch].load(std::memory_order_relaxed)) { guitarSynths_[ch].NoteOn(key, vel / 127.f); return; } // its own slides (Mono)
    if (padMode_[ch].load(std::memory_order_relaxed)) { padSynths_[ch].NoteOn(key, vel / 127.f); return; }
    if (oneMode_[ch].load(std::memory_order_relaxed)) { oneSynths_[ch].NoteOn(key, vel / 127.f); return; } // its own mono / legato / arpeggiator
    if (acidMode_[ch].load(std::memory_order_relaxed)) { acidSynths_[ch].NoteOn(key, vel / 127.f, from, glideMs / 1000.f); return; }
    if (oldMode_[ch].load(std::memory_order_relaxed)) { oldSynths_[ch].NoteOn(key, vel / 127.f, from, glideMs / 1000.f); return; }
    if (ngenMode_[ch].load(std::memory_order_relaxed)) { ngenSynths_[ch].NoteOn(key, vel / 127.f); return; } // no glide
    if (chipMode_[ch].load(std::memory_order_relaxed)) { chipSynths_[ch].NoteOn(key, vel / 127.f); return; }
    if (dsampMode_[ch].load(std::memory_order_relaxed)) { dsampSynths_[ch].NoteOn(key, vel / 127.f, sampleRate_); return; } // a pad is a key
    if (vocalMode_[ch].load(std::memory_order_relaxed)) { if (vocalSynths_[ch]) vocalSynths_[ch]->NoteOn(key, vel / 127.f); return; }
    if (granMode_[ch].load(std::memory_order_relaxed)) { granSynths_[ch].NoteOn(key, vel / 127.f); return; }
    if (addMode_[ch].load(std::memory_order_relaxed)) { addSynths_[ch].NoteOn(key, vel / 127.f); return; }
    if (spcMode_[ch].load(std::memory_order_relaxed)) { spcSynths_[ch].NoteOn(key, vel / 127.f); return; }
    if (emptyMode_[ch].load(std::memory_order_relaxed)) return; // no instrument
    if (drumMode_[ch].load(std::memory_order_relaxed)) { if (drumSynths_[ch]) drumSynths_[ch]->NoteOn(key, vel / 127.f); return; } // no glide (a pad is a key)
    if (slicerMode_[ch].load(std::memory_order_relaxed)) { slicerSynths_[ch].NoteOn(key, vel / 127.f); return; } // no glide (a slice is a key)
    if (wtMode_[ch].load(std::memory_order_relaxed)) { wtSynths_[ch].NoteOn(key, vel / 127.f, from, glideMs / 1000.f); return; }
    if (wt2Mode_[ch].load(std::memory_order_relaxed)) { wt2Synths_[ch].NoteOn(key, vel / 127.f, from, glideMs / 1000.f); return; }
    if (squeeMode_[ch].load(std::memory_order_relaxed)) { squeeSynths_[ch].NoteOn(key, vel / 127.f); return; } // (its own glide)
    if (dexedMode_[ch].load(std::memory_order_relaxed)) { dexedSynths_[ch]->NoteOn(key, vel, from, glideMs / 1000.f); return; } // glides: msfa's portamento
    if (samplers_[ch].Loaded()) { samplers_[ch].NoteOn(key, vel / 127.f, sampleRate_, from, glideMs / 1000.f); return; }
    if (samplerMode_[ch].load(std::memory_order_relaxed)) return; // empty sampler: silent
    tsf* t = synth_[ch];
    if (!t) return;
    if (from < 0) { // a plain note; remembered as the one a following glide bends (and stops)
        sfBase_[ch] = sfLogical_[ch] = key;
        if (sfOff_[ch] != 0 || sfTarget_[ch] != 0) { sfOff_[ch] = sfTarget_[ch] = 0; sfWheel(ch); }
        tsf_channel_note_on(t, ch, key, vel / 127.f);
        sfEnvelope(t, ch);
        return;
    }
    // SoundFont glide: keep one note sounding and bend the channel towards the new key
    if (sfBase_[ch] >= 0 && sfLogical_[ch] == from && std::abs(key - sfBase_[ch]) <= 24) { // legato: no new attack
        sfTarget_[ch] = float(key - sfBase_[ch]);
        sfRate_[ch] = std::fabs(sfTarget_[ch] - sfOff_[ch]) / std::max(glideMs / 1000.f, .001f);
        sfLogical_[ch] = key;
        return;
    }
    if (sfBase_[ch] >= 0) tsf_channel_note_off(t, ch, sfBase_[ch]);
    const int start = std::abs(from - key) <= 24 ? from - key : 0; // a new note starting at the old pitch
    sfBase_[ch] = sfLogical_[ch] = key;
    sfOff_[ch] = float(start);
    sfTarget_[ch] = 0;
    sfRate_[ch] = std::fabs(float(start)) / std::max(glideMs / 1000.f, .001f);
    sfWheel(ch);
    tsf_channel_note_on(t, ch, key, vel / 127.f);
    sfEnvelope(t, ch);
}

void Engine::instNoteOff(int ch, int key)
{
    for (const auto& fx : fx_[ch]) if (!fx->IsNoteFx()) fx->HearNote(key, false);
    if (hexMode_[ch].load(std::memory_order_relaxed)) { hexSynths_[ch].NoteOff(key); return; }
    if (monoMode_[ch].load(std::memory_order_relaxed)) { monoSynths_[ch].NoteOff(key); return; }
    if (stringMode_[ch].load(std::memory_order_relaxed)) { stringSynths_[ch].NoteOff(key); return; }
    if (guitarMode_[ch].load(std::memory_order_relaxed)) { guitarSynths_[ch].NoteOff(key); return; }
    if (padMode_[ch].load(std::memory_order_relaxed)) { padSynths_[ch].NoteOff(key); return; }
    if (oneMode_[ch].load(std::memory_order_relaxed)) { oneSynths_[ch].NoteOff(key); return; }
    if (acidMode_[ch].load(std::memory_order_relaxed)) { acidSynths_[ch].NoteOff(key); return; }
    if (oldMode_[ch].load(std::memory_order_relaxed)) { oldSynths_[ch].NoteOff(key); return; }
    if (ngenMode_[ch].load(std::memory_order_relaxed)) { ngenSynths_[ch].NoteOff(key); return; }
    if (chipMode_[ch].load(std::memory_order_relaxed)) { chipSynths_[ch].NoteOff(key); return; }
    if (dsampMode_[ch].load(std::memory_order_relaxed)) return; // one-shot
    if (vocalMode_[ch].load(std::memory_order_relaxed)) { if (vocalSynths_[ch]) vocalSynths_[ch]->NoteOff(key); return; }
    if (granMode_[ch].load(std::memory_order_relaxed)) { granSynths_[ch].NoteOff(key); return; }
    if (addMode_[ch].load(std::memory_order_relaxed)) { addSynths_[ch].NoteOff(key); return; }
    if (spcMode_[ch].load(std::memory_order_relaxed)) { spcSynths_[ch].NoteOff(key); return; }
    if (emptyMode_[ch].load(std::memory_order_relaxed)) return;
    if (drumMode_[ch].load(std::memory_order_relaxed)) { if (drumSynths_[ch]) drumSynths_[ch]->NoteOff(key); return; }
    if (slicerMode_[ch].load(std::memory_order_relaxed)) { slicerSynths_[ch].NoteOff(key); return; }
    if (wtMode_[ch].load(std::memory_order_relaxed)) { wtSynths_[ch].NoteOff(key); return; }
    if (wt2Mode_[ch].load(std::memory_order_relaxed)) { wt2Synths_[ch].NoteOff(key); return; }
    if (squeeMode_[ch].load(std::memory_order_relaxed)) { squeeSynths_[ch].NoteOff(key); return; }
    if (dexedMode_[ch].load(std::memory_order_relaxed)) { dexedSynths_[ch]->NoteOff(key); return; }
    if (samplers_[ch].Loaded()) { samplers_[ch].NoteOff(key, sampleRate_); return; }
    tsf* t = synth_[ch];
    if (!t) return;
    if (sfBase_[ch] >= 0 && key == sfLogical_[ch]) { // the glided note: stop the tsf note that sounds
        tsf_channel_note_off(t, ch, sfBase_[ch]);
        sfBase_[ch] = sfLogical_[ch] = -1;
        return;
    }
    tsf_channel_note_off(t, ch, key);
}

void Engine::applyBend(int ch)
{
    const float mp = masterPitchOn_;
    const float b = userBend_[ch] + fxBend_[ch] + mp; // semitones
    sfWheel(ch);
    hexSynths_[ch].SetBend(b);
    monoSynths_[ch].SetBend(b);
    stringSynths_[ch].SetBend(b);
    guitarSynths_[ch].SetBend(b);
    padSynths_[ch].SetBend(b);
    oneSynths_[ch].SetBend(userBend_[ch] / 2 + (fxBend_[ch] + mp) / std::max(1.f, float(one[ch].Native(OneParams::kBendRange)))); // the wheel, of the patch's bend range
    acidSynths_[ch].SetBend(b);
    oldSynths_[ch].SetBend(userBend_[ch] / 2 + (fxBend_[ch] + mp) / std::max(.5f, old[ch].Get(OldParams::kBendRange))); // its own bend range
    ngenSynths_[ch].SetBend(b);
    chipSynths_[ch].SetBend(b);
    if (vocalSynths_[ch]) vocalSynths_[ch]->SetBend(b);
    granSynths_[ch].SetBend(b);
    addSynths_[ch].SetBend(b);
    spcSynths_[ch].SetBend(b);
    wtSynths_[ch].SetBend(b);
    wt2Synths_[ch].SetBend(userBend_[ch] / 2 + (fxBend_[ch] + mp) / std::max(1.f, wt2[ch].Get(Wt2Params::kBendRange))); // its own bend range
    squeeSynths_[ch].SetBend(userBend_[ch] / 2 + (fxBend_[ch] + mp) / std::max(1.f, squee[ch].Get(SqueeParams::kBendRange)));
    if (dexedSynths_[ch]) { // Dexed: its bend range (+-2 here); the master Pitch: its master tune
        dexedSynths_[ch]->PitchBend(std::clamp(int(8192 + (b - mp) / 2 * 8191), 0, 16383));
        dexedSynths_[ch]->SetMasterTune(mp);
    }
    samplers_[ch].SetTune(sampler[ch].clip.load(std::memory_order_relaxed) ? 0.f : mp); // (an Audio Clip keeps its length)
    dsampSynths_[ch].SetTune(mp);
    slicerSynths_[ch].SetTune(mp);
}

void Engine::sfWheel(int ch)
{
    if (!synth_[ch]) return;
    const float semis = std::clamp(userBend_[ch] + fxBend_[ch] + sfOff_[ch] + masterPitchOn_, -24.f, 24.f);
    tsf_channel_set_pitchwheel(synth_[ch], ch, std::clamp(int(8192 + semis / 24.f * 8191.f), 0, 16383));
}

void Engine::sfGlide(int ch, int frames)
{
    if (sfOff_[ch] == sfTarget_[ch]) return;
    const float step = sfRate_[ch] * frames / float(sampleRate_);
    if (std::fabs(sfTarget_[ch] - sfOff_[ch]) <= step) sfOff_[ch] = sfTarget_[ch];
    else sfOff_[ch] += sfTarget_[ch] > sfOff_[ch] ? step : -step;
    sfWheel(ch);
}

bool Engine::NoteRouteLoops(int dst, int src) const
{
    if (src == dst) return true;
    bool seen[kChannels] = {};
    int stack[kChannels], n = 0;
    stack[n++] = src; // walk up from src through what feeds it: reaching dst is a loop
    seen[src] = true;
    while (n) {
        const int c = stack[--n];
        for (int i = 0; i < FxCount(c); ++i) {
            const Effect* fx = Fx(c, i);
            const int s = fx && fx->IsNoteFx() ? fx->NoteSource() : -1;
            if (s < 0 || s >= kChannels) continue;
            if (s == dst) return true;
            if (!seen[s]) { seen[s] = true; stack[n++] = s; }
        }
    }
    return false;
}

void Engine::runNoteFx(int frames, const FxContext& ctx0)
{
    // Route effects: the channels they take notes from run first (in a loop, which the UI does not
    // offer, one of them hears the other's previous block)
    FxContext ctx = ctx0;
    ctx.noteTaps = noteTap_.data();
    bool routeSrc[kChannels] = {};
    int order[kChannels], nOrder = 0;
    uint8_t mark[kChannels] = {}; // 1 visiting, 2 placed
    auto visit = [&](auto& self, int c) -> void {
        mark[c] = 1;
        for (const auto& fx : fx_[c]) {
            const int s = fx->IsNoteFx() ? fx->NoteSource() : -1;
            if (s < 0 || s >= kChannels || s == c) continue;
            routeSrc[s] = true;
            if (!mark[s]) self(self, s);
        }
        mark[c] = 2;
        order[nOrder++] = c;
    };
    for (int c = 0; c < kChannels; ++c)
        if (!mark[c]) visit(visit, c);
    for (int oi = 0; oi < kChannels; ++oi) {
        const int c = order[oi];
        // which note effects are active (a change: everything on this channel stops cleanly)
        int sig = 0;
        for (const auto& fx : fx_[c])
            if (fx->IsNoteFx()) sig = sig * 31 + (fx->bypass.load(std::memory_order_relaxed) ? 1 : 2) + int(size_t(fx.get()) & 1023) * 7;
        if (sig != noteFxSig_[c]) {
            noteFxSig_[c] = sig;
            for (const auto& fx : fx_[c])
                if (fx->IsNoteFx()) fx->NotesReset();
            noteIn_[c].clear();
            if (synth_[c]) tsf_channel_sounds_off_all(synth_[c], c);
            samplers_[c].ReleaseAll(sampleRate_);
            hexSynths_[c].ReleaseAll();
            monoSynths_[c].ReleaseAll();
            stringSynths_[c].ReleaseAll();
            guitarSynths_[c].ReleaseAll();
            padSynths_[c].ReleaseAll();
            oneSynths_[c].ReleaseAll();
            acidSynths_[c].ReleaseAll();
            oldSynths_[c].ReleaseAll();
            ngenSynths_[c].ReleaseAll();
            chipSynths_[c].ReleaseAll();
            if (vocalSynths_[c]) vocalSynths_[c]->ReleaseAll();
            granSynths_[c].ReleaseAll();
            addSynths_[c].ReleaseAll();
            spcSynths_[c].ReleaseAll();
            slicerSynths_[c].ReleaseAll();
            wtSynths_[c].ReleaseAll();
            wt2Synths_[c].ReleaseAll();
            squeeSynths_[c].ReleaseAll();
            if (dexedSynths_[c]) dexedSynths_[c]->ReleaseAll();
            sfBase_[c] = sfLogical_[c] = -1;
            sfOff_[c] = sfTarget_[c] = 0;
            if (fxBend_[c] != 0) { fxBend_[c] = 0; applyBend(c); }
            sfWheel(c);
        }
        bool active = routeSrc[c]; // (a Route's source: its notes go this way too, for the taps)
        for (const auto& fx : fx_[c]) active |= fx->IsNoteFx() && !fx->bypass.load(std::memory_order_relaxed);
        noteFxOn_[c] = active;
        if (!active) { sfGlide(c, frames); continue; }
        const NoteBuf* in = &noteIn_[c];
        NoteBuf* bufs[2] = {&noteA_, &noteB_};
        NoteBuf* taps = routeSrc[c] ? &noteTap_[size_t(c) * kNoteTaps] : nullptr;
        if (taps) {
            for (int t = 0; t < kNoteTaps; ++t) taps[t].clear();
            taps[1].assign(noteIn_[c]);
        }
        int k = 0, ni = 0;
        for (const auto& fx : fx_[c]) {
            if (!fx->IsNoteFx()) continue;
            const int tap = 2 + ni++;
            if (fx->bypass.load(std::memory_order_relaxed)) {
                if (taps && tap < kNoteTaps) taps[tap].assign(*in);
                continue;
            }
            NoteBuf* out = bufs[k];
            out->clear();
            // a bend from an earlier effect goes past this one (which sees only notes)
            int bendAt = -1;
            for (int i = 0; i < in->size(); ++i)
                if ((*in)[i].bend) bendAt = i;
            if (bendAt >= 0) {
                noteC_.clear();
                for (int i = 0; i < in->size(); ++i)
                    if (!(*in)[i].bend) noteC_.push((*in)[i]);
                const NoteEv b = (*in)[bendAt];
                fx->Notes(noteC_, *out, frames, ctx);
                out->push(b);
            } else fx->Notes(*in, *out, frames, ctx);
            in = out;
            k ^= 1;
            if (taps && tap < kNoteTaps) taps[tap].assign(*in);
        }
        if (taps) {
            taps[0].assign(*in);
            for (int t = 2 + ni; t < kNoteTaps; ++t) taps[t].assign(*in); // (taps past the last effect: its end)
        }
        for (int i = 0; i < in->size(); ++i) {
            const NoteEv& e = (*in)[i];
            if (e.bend) {
                if (e.semis != fxBend_[c]) { fxBend_[c] = std::clamp(e.semis, -48.f, 48.f); applyBend(c); }
            } else if (e.on) instNoteOn(c, e.key, e.vel, e.from, e.glideMs);
            else instNoteOff(c, e.key);
        }
        noteIn_[c].clear();
        sfGlide(c, frames);
    }
}

/* ------------------------------------------------------------ events */

void Engine::push(const Event& e)
{
    std::lock_guard<std::mutex> lock(queueMutex_);
    queue_.push_back(e);
}

void Engine::NoteOn(int ch, int key, int vel, bool recordable)
{
    if (!validCh(ch)) return;
    if (vel <= 0) { NoteOff(ch, key, recordable); return; }
    push({Ev::NoteOn, uint8_t(ch), key & 127, std::min(vel, 127), 0});
    if (recordable) record(true, ch, key, vel);
}
void Engine::NoteOff(int ch, int key, bool recordable)
{
    if (!validCh(ch)) return;
    push({Ev::NoteOff, uint8_t(ch), key & 127, 0, 0});
    if (recordable) record(false, ch, key, 0);
}

/* ------------------------------------------------------------ the MIDI recorder (Keyboard window) */

void Engine::SetLooper(int ch, double lenBeats, bool startOnNote, bool autoPlay, bool loop, bool overdub)
{
    loopCh_.store(std::clamp(ch, 0, kChannels - 1), std::memory_order_relaxed);
    loopLen_.store(std::clamp(lenBeats, 1.0, 256.0), std::memory_order_relaxed);
    loopFirst_ = startOnNote;
    loopAuto_ = autoPlay;
    loopLoop_ = loop;
    loopOver_ = overdub;
}

std::vector<Engine::LoopNote> Engine::LooperNotes()
{
    std::lock_guard<std::mutex> lock(synthMutex_);
    return std::vector<LoopNote>(loop_, loop_ + loopN_);
}

std::vector<Engine::HistNote> Engine::PlayHistory(double seconds)
{
    std::vector<HistNote> out;
    std::lock_guard<std::mutex> lock(synthMutex_);
    const double sr = std::max(1, sampleRate_);
    const int64_t from = std::max<int64_t>(0, histN_ - kHistMax);
    int64_t i = histN_;
    while (i > from) { // back to the first one in the window
        const HistEv& e = hist_[size_t((i - 1) & (kHistMax - 1))];
        if (double(histClock_ - e.t) / sr > seconds) break;
        --i;
    }
    out.reserve(size_t(histN_ - i));
    for (; i < histN_; ++i) {
        const HistEv& e = hist_[size_t(i & (kHistMax - 1))];
        out.push_back({double(histClock_ - e.t) / sr, e.on, e.ch, e.key, e.vel});
    }
    return out;
}

// synthMutex_ held: the notes its playback holds, off
void Engine::loopRelease()
{
    if (loopPlayCh_ >= 0)
        for (int k = 0; k < 128; ++k)
            if (loopSounding_[k]) { chNoteOff(loopPlayCh_, k); loopSounding_[k] = false; keys_[loopPlayCh_][k] = 0; }
}

// synthMutex_ held: a live note while recording / overdubbing (or the first one, armed)
void Engine::loopCapture(bool on, int ch, int key, int vel)
{
    if (ch != loopCh_.load(std::memory_order_relaxed)) return;
    int st = loopState_.load(std::memory_order_relaxed);
    if (st == kLoopArmed && on) { st = kLoopRecording; loopState_ = st; loopPos_ = 0; } // the first note starts it
    if (st != kLoopRecording && st != kLoopOverdub) return;
    if (!on && !loopHeld_[key & 127]) return; // a key held from before
    loopHeld_[key & 127] = on;
    if (loopN_ >= kLoopMax) return;
    // keep them in time order (an overdub lands in the middle)
    int i = loopN_;
    while (i > 0 && loop_[i - 1].beat > loopPos_) { loop_[i] = loop_[i - 1]; --i; }
    loop_[i] = {loopPos_, on, uint8_t(key & 127), uint8_t(std::clamp(vel, 1, 127))};
    ++loopN_;
    loopCount_.store(loopN_, std::memory_order_relaxed);
}

// synthMutex_ held, once a block: the commands, the clock, the clicks, the playback
void Engine::looper(int frames)
{
    const double len = loopLen_.load(std::memory_order_relaxed);
    const int ch = loopCh_.load(std::memory_order_relaxed);
    int st = loopState_.load(std::memory_order_relaxed);
    auto stopPlay = [&] { loopRelease(); loopPlayCh_ = -1; };
    auto closeHeld = [&](double at) { // keys still down when a recording pass ends: their note-offs there
        for (int k = 0; k < 128; ++k)
            if (loopHeld_[k] && loopN_ < kLoopMax) {
                int i = loopN_;
                while (i > 0 && loop_[i - 1].beat > at) { loop_[i] = loop_[i - 1]; --i; }
                loop_[i] = {at, false, uint8_t(k), 0};
                ++loopN_;
                loopHeld_[k] = false;
            }
        loopCount_.store(loopN_, std::memory_order_relaxed);
    };
    switch (loopCmd_.exchange(0, std::memory_order_relaxed)) {
    case kLoopRec:
        if (st == kLoopIdle) { // a new recording
            loopN_ = 0;
            loopCount_ = 0;
            std::fill(std::begin(loopHeld_), std::end(loopHeld_), false);
            loopPos_ = 0;
            st = loopFirst_.load() ? kLoopArmed : kLoopRecording;
        } else if (st == kLoopPlaying) {
            if (loopOver_.load()) st = kLoopOverdub; // add to it
            else { stopPlay(); loopN_ = 0; loopCount_ = 0; loopPos_ = 0; st = loopFirst_.load() ? kLoopArmed : kLoopRecording; }
        } else if (st == kLoopOverdub) { closeHeld(loopPos_); st = kLoopPlaying; }
        else if (st == kLoopRecording) { closeHeld(loopPos_); st = kLoopIdle; } // stopped early
        else st = kLoopIdle; // armed: never mind
        break;
    case kLoopPlayStop:
        if (st == kLoopPlaying || st == kLoopOverdub) { closeHeld(loopPos_); stopPlay(); st = kLoopIdle; }
        else if (st == kLoopRecording) { closeHeld(loopPos_); st = kLoopIdle; }
        else if (st == kLoopArmed) st = kLoopIdle;
        else if (loopN_ > 0) { st = kLoopPlaying; loopPos_ = 0; loopPlayCh_ = ch; }
        break;
    case kLoopClear:
        stopPlay();
        loopN_ = 0;
        loopCount_ = 0;
        std::fill(std::begin(loopHeld_), std::end(loopHeld_), false);
        st = kLoopIdle;
        break;
    default: break;
    }
    if (st == kLoopIdle) { loopState_ = st; loopPosShown_ = 0; return; }
    const double dt = frames * bpm_.load(std::memory_order_relaxed) / 60.0 / sampleRate_;
    // the click on every beat while armed / recording / overdubbing (a free clock while armed)
    if (st == kLoopArmed || st == kLoopRecording || st == kLoopOverdub)
        for (double k = std::ceil(loopPos_); k < loopPos_ + dt && nClicks_ < 16; k += 1) {
            const int off = std::clamp(int((k - loopPos_) / dt * frames), 0, frames - 1);
            clicks_[nClicks_++] = {off, std::fmod(k, 4.0) == 0};
        }
    if (st == kLoopArmed) { // waiting for the first note: the clock runs for the clicks only
        loopPos_ += dt;
        if (loopPos_ >= 4) loopPos_ -= 4;
        loopState_ = st;
        return;
    }
    // playback: the notes in [pos, pos + dt), each loop pass from 0
    if (st == kLoopPlaying || st == kLoopOverdub) {
        if (loopPlayCh_ < 0) loopPlayCh_ = ch;
        auto play = [&](double a, double b) {
            for (int i = 0; i < loopN_; ++i) {
                const LoopNote& n = loop_[i];
                if (n.beat < a || n.beat >= b) continue;
                if (n.on) {
                    if (loopSounding_[n.key]) chNoteOff(loopPlayCh_, n.key);
                    chNoteOn(loopPlayCh_, n.key, n.vel);
                    loopSounding_[n.key] = true;
                    keys_[loopPlayCh_][n.key] = n.vel; // the on-screen keyboard shows it
                } else if (loopSounding_[n.key]) {
                    chNoteOff(loopPlayCh_, n.key);
                    loopSounding_[n.key] = false;
                    keys_[loopPlayCh_][n.key] = 0;
                }
            }
        };
        play(loopPos_, std::min(loopPos_ + dt, len));
    }
    loopPos_ += dt;
    if (loopPos_ >= len) { // the end of a pass
        if (st == kLoopRecording) {
            closeHeld(len);
            st = loopAuto_.load() && loopN_ > 0 ? kLoopPlaying : kLoopIdle;
            loopPlayCh_ = ch;
            loopPos_ = 0;
        } else {
            if (st == kLoopOverdub) closeHeld(len);
            loopRelease();
            if (loopLoop_.load()) loopPos_ -= len; // again
            else { st = kLoopIdle; loopPlayCh_ = -1; }
        }
    }
    loopState_ = st;
    loopPosShown_.store(loopPos_, std::memory_order_relaxed);
}

void Engine::record(bool on, int ch, int key, int vel)
{
    if (!recording_ || !playing_) return;
    std::lock_guard<std::mutex> lock(recMutex_);
    recorded_.push_back({on, uint8_t(ch), uint8_t(key & 127), uint8_t(std::clamp(vel, 0, 127)), position_.load()});
}

void Engine::TakeRecorded(std::vector<RecEvent>& out)
{
    std::lock_guard<std::mutex> lock(recMutex_);
    out.insert(out.end(), recorded_.begin(), recorded_.end());
    recorded_.clear();
}

/* ------------------------------------------------------------ sequencer */

void Engine::SetSequence(std::shared_ptr<const Sequence> seq)
{
    std::lock_guard<std::mutex> lock(seqMutex_);
    seqNext_ = std::move(seq);
}

void Engine::Play() { playing_ = true; }
void Engine::Pause() { playing_ = false; }
void Engine::Stop() { playing_ = false; Locate(0); }
void Engine::Locate(double beat) { seekTo_ = std::max(0.0, beat); position_ = std::max(0.0, beat); }

// audio thread, synthMutex_ held
void Engine::seqNoteOn(const SeqNote& n, double offAt)
{
    for (size_t i = 0; i < active_.size(); ++i) // retrigger: end the previous note on that key first
        if (active_[i].ch == n.ch && active_[i].key == n.key) {
            chNoteOff(n.ch, n.key);
            active_[i] = active_.back();
            active_.pop_back();
            break;
        }
    chNoteOn(n.ch, n.key, n.vel);
    keys_[n.ch][n.key] = n.vel;
    noteCount_[n.ch].fetch_add(1, std::memory_order_relaxed);
    if (active_.size() < active_.capacity()) active_.push_back({n.ch, n.key, offAt});
}

void Engine::seqAllOff()
{
    for (const Active& a : active_) {
        chNoteOff(a.ch, a.key);
        keys_[a.ch][a.key] = 0;
    }
    active_.clear();
}

void Engine::sequence(int frames)
{
    {
        std::unique_lock<std::mutex> lock(seqMutex_, std::try_to_lock);
        if (lock.owns_lock() && seqNext_) seq_ = std::move(seqNext_);
    }
    const double seek = seekTo_.exchange(-1);
    double pos = seek >= 0 ? seek : position_.load(std::memory_order_relaxed);
    if (seek >= 0) seqAllOff();
    if (!playing_.load(std::memory_order_relaxed)) {
        if (!active_.empty()) seqAllOff();
        return;
    }
    if (!seq_) return;
    const double loopEnd = std::max(0.25, seq_->loopEnd);
    const double loopStart = std::clamp(seq_->loopStart, 0.0, loopEnd - .25);
    if (pos >= loopEnd) pos = loopStart + std::fmod(pos - loopStart, loopEnd - loopStart); // before the loop: plays into it
    const double dt = frames * bpm_.load(std::memory_order_relaxed) / 60.0 / sampleRate_;
    if (metronome_.load(std::memory_order_relaxed)) { // whole beats in [pos, pos + dt): the frame each falls on
        auto beats = [&](double a, double b, double framesBefore) {
            for (double k = std::ceil(a); k < b && nClicks_ < 16; k += 1) {
                const int off = std::clamp(int(framesBefore + (k - a) / dt * frames), 0, frames - 1);
                clicks_[nClicks_++] = {off, std::fmod(k, 4.0) == 0};
            }
        };
        if (pos + dt < loopEnd) beats(pos, pos + dt, 0);
        else {
            beats(pos, loopEnd, 0);
            beats(loopStart, loopStart + pos + dt - loopEnd, (loopEnd - pos) / dt * frames); // the loop starts again
        }
    }

    // note-offs that fall in this block
    for (size_t i = 0; i < active_.size();) {
        if (active_[i].offAt < elapsed_ + dt) {
            chNoteOff(active_[i].ch, active_[i].key);
            keys_[active_[i].ch][active_[i].key] = 0;
            active_[i] = active_.back();
            active_.pop_back();
        } else ++i;
    }
    // note-ons in [pos, pos + dt), wrapping at the loop end
    const auto& notes = seq_->notes;
    auto fire = [&](double a, double b, double elapsedAtA) {
        auto it = std::lower_bound(notes.begin(), notes.end(), a, [](const SeqNote& n, double v) { return n.beat < v; });
        for (; it != notes.end() && it->beat < b; ++it) seqNoteOn(*it, elapsedAtA + (it->beat - a) + it->length);
    };
    if (pos + dt < loopEnd) {
        fire(pos, pos + dt, elapsed_);
        pos += dt;
    } else {
        fire(pos, loopEnd, elapsed_);
        const double rest = pos + dt - loopEnd;
        fire(loopStart, loopStart + rest, elapsed_ + (loopEnd - pos));
        pos = loopStart + rest;
    }
    elapsed_ += dt;
    position_.store(pos, std::memory_order_relaxed);
}
// Automation: every lane's value at this beat into its parameter (all of them are atomics the
// audio side reads, so setting them here is safe; effects are looked up under the engine lock)
void Engine::automate(double beat)
{
    for (const SeqLane& l : seq_->lanes) {
        const auto& p = l.points;
        if (p.empty()) continue;
        float v = p.back().second;
        if (beat <= p.front().first) v = p.front().second;
        else
            for (size_t i = 1; i < p.size(); ++i)
                if (beat < p[i].first) {
                    const double span = p[i].first - p[i - 1].first;
                    v = span <= 0 ? p[i].second : p[i - 1].second + float((beat - p[i - 1].first) / span) * (p[i].second - p[i - 1].second);
                    break;
                }
        v = std::clamp(v, 0.f, 1.f);
        setNorm(int(l.kind), l.ch, l.index, l.param, v, [&](const Effect* fx) { return fx->TypeId() == l.fxType; });
    }
}

template <class FxOk> void Engine::setNorm(int kind, int lch, int index, int param, float v, FxOk fxOk)
{
    struct { int ch, index, param; } l{lch, index, param};
    {
        auto stripOf = [&](int c) -> Strip* {
            if (c == -1) return &master;
            if (c >= kBusFx && c < kBusFx + kMaxBuses) return &bus[c - kBusFx];
            return c >= 0 && c < kChannels ? &strip[c] : nullptr;
        };
        auto set = [&](auto& params, const std::vector<ParamInfo>& ps) {
            if (l.param >= 0 && l.param < int(ps.size())) params.Set(l.param, ParamFromNorm(ps[size_t(l.param)], v));
        };
        const bool ch = l.ch >= 0 && l.ch < kChannels;
        switch (SeqLane::Kind(kind)) {
        case SeqLane::Volume: if (Strip* s = stripOf(l.ch)) s->gain = FaderToGain(v); break;
        case SeqLane::Pan: if (Strip* s = stripOf(l.ch)) s->pan = v * 2 - 1; break;
        case SeqLane::Send: if (ch && l.index >= 0 && l.index < kMaxBuses) strip[l.ch].send[l.index] = v; break;
        case SeqLane::Fx:
            if (l.ch >= 0 && l.ch < kFxChains && l.index >= 0 && l.index < int(fx_[l.ch].size())) {
                Effect* fx = fx_[l.ch][size_t(l.index)].get();
                if (fxOk(fx) && l.param >= 0 && l.param < int(fx->Params().size())) fx->Set(l.param, ParamFromNorm(fx->Params()[size_t(l.param)], v));
            }
            break;
        case SeqLane::Mono: if (ch) set(mono[l.ch], MonoParams::Params()); break;
        case SeqLane::Wavetable: if (ch) set(wt[l.ch], WtParams::Params()); break;
        case SeqLane::Wt2: if (ch) set(wt2[l.ch], Wt2Params::Params()); break;
        case SeqLane::Squee: if (ch) set(squee[l.ch], SqueeParams::Params()); break;
        case SeqLane::Hex: if (ch) set(hex[l.ch], HexParams::Params()); break;
        case SeqLane::Fm: if (ch) set(dexed[l.ch], DexedParams::Params()); break;
        case SeqLane::SfEnv: if (ch) set(sf[l.ch], SfParams::Params()); break;
        case SeqLane::Slicer: if (ch) set(slicer[l.ch], SlicerParams::Params()); break;
        case SeqLane::String: if (ch) set(strings[l.ch], StringParams::Params()); break;
        case SeqLane::Acid: if (ch) set(acid[l.ch], AcidParams::Params()); break;
        case SeqLane::Oldtimer: if (ch) set(old[l.ch], OldParams::Params()); break;
        case SeqLane::NoiseGen: if (ch) set(ngen[l.ch], NoiseGenParams::Params()); break;
        case SeqLane::Chip: if (ch) set(chip[l.ch], ChipParams::Params()); break;
        case SeqLane::Vocal: if (ch) set(vocal[l.ch], VocalParams::Params()); break;
        case SeqLane::Granular: if (ch) set(gran[l.ch], GranularParams::Params()); break;
        case SeqLane::Additive: if (ch) set(additive[l.ch], AdditiveParams::Params()); break;
        case SeqLane::Spectral: if (ch) set(spectral[l.ch], SpectralParams::Params()); break;
        case SeqLane::Guitar: if (ch) set(guitar[l.ch], GuitarParams::Params()); break;
        case SeqLane::Pad: if (ch) set(pad[l.ch], PadParams::Params()); break;
        case SeqLane::One: if (ch) set(one[l.ch], OneParams::Params()); break;
        case SeqLane::Drums: // param = pad * kCount + parameter
            if (ch && DrumPadParams::Automatable(l.param))
                drum[l.ch].Set(l.param / DrumPadParams::kCount, l.param % DrumPadParams::kCount,
                               ParamFromNorm(DrumPadParams::Params()[size_t(l.param % DrumPadParams::kCount)], v));
            break;
        }
    }
}

void Engine::SetNormNow(int kind, int ch, int index, int param, float v)
{
    std::lock_guard<std::mutex> lock(synthMutex_); // the chain does not change meanwhile
    setNorm(kind, ch, index, param, v, [](const Effect*) { return true; });
}

void Engine::StartCapture()
{
    if (capRing_.empty()) capRing_.assign(size_t(kCapRing) * 2, 0.f); // made once, before the audio thread looks
    capRead_ = capWritten_.load(std::memory_order_acquire);
    capPeak_ = 0;
    capOn_.store(true, std::memory_order_release);
}

void Engine::StopCapture() { capOn_.store(false, std::memory_order_release); }

size_t Engine::DrainCapture(std::vector<float>& to)
{
    const uint64_t w = capWritten_.load(std::memory_order_acquire);
    if (w - capRead_ > kCapRing) capRead_ = w - kCapRing; // (the UI stalled > 20 s: the oldest is gone)
    const size_t n = size_t(w - capRead_);
    to.reserve(to.size() + n * 2);
    for (uint64_t f = capRead_; f < w; ++f) {
        const size_t k = size_t((f & (kCapRing - 1)) * 2);
        to.push_back(capRing_[k]);
        to.push_back(capRing_[k + 1]);
    }
    capRead_ = w;
    return n;
}

// synthMutex_ held, once a block: every channel's modulators move their sliders
void Engine::modulate(int frames, const FxContext& ctx)
{
    for (int c = 0; c < kChannels; ++c)
        for (const auto& fx : fx_[c]) {
            if (!fx->IsModFx()) break; // they come first
            auto* m = static_cast<ModFx*>(fx.get());
            if (m->bypass.load(std::memory_order_relaxed) || !m->HasTarget()) continue;
            const float v = m->Value(frames, ctx, c);
            const int kind = int(m->Get(ModFx::kTKind)) - 1;
            const uint32_t hash = uint32_t(m->Get(ModFx::kTHash));
            setNorm(kind, c, int(m->Get(ModFx::kTIndex)), int(m->Get(ModFx::kTParam)), v,
                    [&](const Effect* t) { return !t->IsModFx() && FxTypeHash(t->TypeId()) == hash; });
        }
}

void Engine::Controller(int ch, int cc, int value) { if (validCh(ch)) push({Ev::CC, uint8_t(ch), cc & 127, value & 127, 0}); }
void Engine::PitchBend(int ch, int value14) { if (validCh(ch)) push({Ev::Bend, uint8_t(ch), std::clamp(value14, 0, 16383), 0, 0}); }
void Engine::AllNotesOff() { push({Ev::Panic, 0, 0, 0, 0}); }

bool Engine::PlayPreview(const std::string& path, std::string& error)
{
    std::shared_ptr<const SampleData> s = LoadWav(path, error); // decoded here, on the UI thread
    if (!s) return false;
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        preview_ = s;
        previewPos_ = 0;
        previewOn_ = true;
    }
    uiPreview_ = std::move(s); // the previous preview is freed here, on the UI thread
    return true;
}

void Engine::StopPreview()
{
    {
        std::lock_guard<std::mutex> lock(synthMutex_);
        preview_.reset();
        previewOn_ = false;
    }
    uiPreview_.reset();
}

bool Engine::ExportWav(const std::string& path, std::shared_ptr<const Sequence> seq, double endBeat, double tailSeconds,
                       std::string& error, double* seconds)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { error = "can not write " + path; return false; }
    const bool wasRunning = running_.load(), wasPlaying = playing_.load(), wasMetro = metronome_.load(), wasRec = recording_.load();
    const double wasPos = position_.load();
    StopDevice(); // the audio thread stops: this thread renders now
    offline_ = true;
    metronome_ = false;
    recording_ = false;
    Panic();      // every voice and effect tail from before is gone
    SetSequence(std::move(seq));
    Locate(0);
    playing_ = true;

    // the header first (sizes filled in at the end): 24-bit PCM, stereo
    const uint16_t channels = 2, bits = 24, format = 1, align = channels * bits / 8;
    const uint32_t rate = uint32_t(sampleRate_), byteRate = rate * align, fmtLen = 16, zero = 0;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&zero, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmtLen, 4, 1, f); std::fwrite(&format, 2, 1, f); std::fwrite(&channels, 2, 1, f);
    std::fwrite(&rate, 4, 1, f); std::fwrite(&byteRate, 4, 1, f); std::fwrite(&align, 2, 1, f); std::fwrite(&bits, 2, 1, f);
    std::fwrite("data", 1, 4, f); std::fwrite(&zero, 4, 1, f);

    constexpr int kBlockFrames = 128;
    std::vector<float> buf(kBlockFrames * 2);
    std::vector<uint8_t> pending;   // a tail block that may be trailing silence (written once sound follows)
    uint64_t written = 0;           // frames in the file
    const uint64_t maxTail = uint64_t(std::max(0.0, tailSeconds) * sampleRate_);
    uint64_t tail = 0;
    bool ending = false;
    double lastPos = 0;
    auto put = [&](const float* lr, int frames, std::vector<uint8_t>& to) {
        for (int i = 0; i < frames * 2; ++i) {
            const int32_t v = int32_t(std::lround(std::clamp(lr[i], -1.f, 1.f) * 8388607.f));
            to.push_back(uint8_t(v & 255));
            to.push_back(uint8_t((v >> 8) & 255));
            to.push_back(uint8_t((v >> 16) & 255));
        }
    };
    std::vector<uint8_t> bytes;
    for (uint64_t guard = 0; guard < uint64_t(sampleRate_) * 60 * 60; guard += kBlockFrames) { // at most an hour
        render(buf.data(), kBlockFrames);
        if (!ending) {
            const double pos = position_.load();
            bytes.clear();
            put(buf.data(), kBlockFrames, bytes);
            std::fwrite(bytes.data(), 1, bytes.size(), f);
            written += kBlockFrames;
            if (pos >= endBeat || pos + 1e-9 < lastPos) { ending = true; playing_ = false; } // the end (or it looped)
            lastPos = pos;
            continue;
        }
        // the tail: releases and echoes ring out; silence at the very end is left out
        float peak = 0;
        for (float v : buf) peak = std::max(peak, std::fabs(v));
        put(buf.data(), kBlockFrames, pending);
        if (peak > 3e-5f) { // sound: everything held back so far belongs in the file
            std::fwrite(pending.data(), 1, pending.size(), f);
            written += pending.size() / align;
            pending.clear();
        }
        tail += kBlockFrames;
        if (tail >= maxTail) break;
    }
    // the sizes
    const uint32_t dataBytes = uint32_t(written * align), riffBytes = 36 + dataBytes;
    std::fseek(f, 4, SEEK_SET); std::fwrite(&riffBytes, 4, 1, f);
    std::fseek(f, 40, SEEK_SET); std::fwrite(&dataBytes, 4, 1, f);
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (seconds) *seconds = double(written) / sampleRate_;

    // back as it was
    offline_ = false;
    playing_ = false;
    Panic();
    metronome_ = wasMetro;
    recording_ = wasRec;
    Locate(wasPos);
    playing_ = wasPlaying;
    if (wasRunning) StartDevice();
    if (!ok) error = "writing " + path + " failed";
    return ok;
}

void Engine::Panic()
{
    StopPreview();
    AllNotesOff();
    // Prepare() resets an effect's state (it may allocate: done here on the UI thread, with the
    // audio thread held off by the lock for that moment)
    std::lock_guard<std::mutex> lock(synthMutex_);
    for (auto& chain : fx_)
        for (auto& fx : chain)
            if (!fx->IsNoteFx()) fx->Prepare(sampleRate_);
}

void Engine::SetProgram(int ch, int bank, int program)
{
    if (!validCh(ch)) return;
    if (hexMode_[ch].load() || wtMode_[ch].load() || dexedMode_[ch].load() || monoMode_[ch].load() || slicerMode_[ch].load() || drumMode_[ch].load() || stringMode_[ch].load() || acidMode_[ch].load() || oldMode_[ch].load() || ngenMode_[ch].load() || emptyMode_[ch].load() || chipMode_[ch].load() || dsampMode_[ch].load() || vocalMode_[ch].load() || granMode_[ch].load() || addMode_[ch].load() || spcMode_[ch].load() || guitarMode_[ch].load() || padMode_[ch].load() || oneMode_[ch].load() || wt2Mode_[ch].load() || squeeMode_[ch].load()) { // a SoundFont preset replaces the synth
        std::lock_guard<std::mutex> lock(synthMutex_);
        hexSynths_[ch].Kill();
        hexMode_[ch] = false;
        monoSynths_[ch].Kill();
        monoMode_[ch] = false;
        stringSynths_[ch].Kill();
        stringMode_[ch] = false;
        guitarSynths_[ch].Kill();
        guitarMode_[ch] = false;
        padSynths_[ch].Kill();
        padMode_[ch] = false;
        oneSynths_[ch].Kill();
        oneMode_[ch] = false;
        wt2Synths_[ch].Kill();
        wt2Mode_[ch] = false;
        squeeSynths_[ch].Kill();
        squeeMode_[ch] = false;
        acidSynths_[ch].Kill();
        acidMode_[ch] = false;
        oldSynths_[ch].Kill();
        oldMode_[ch] = false;
        ngenSynths_[ch].Kill();
        ngenMode_[ch] = false;
        chipSynths_[ch].Kill();
        chipMode_[ch] = false;
        dsampSynths_[ch].Kill();
        dsampMode_[ch] = false;
        if (vocalSynths_[ch]) vocalSynths_[ch]->Kill();
        vocalMode_[ch] = false;
        granSynths_[ch].Kill();
        granMode_[ch] = false;
        addSynths_[ch].Kill();
        addMode_[ch] = false;
        spcSynths_[ch].Kill();
        spcMode_[ch] = false;
        emptyMode_[ch] = false;
        if (drumSynths_[ch]) drumSynths_[ch]->Kill();
        drumMode_[ch] = false;
        slicerSynths_[ch].Kill();
        slicerMode_[ch] = false;
        wtSynths_[ch].Kill();
        wtMode_[ch] = false;
        if (dexedSynths_[ch]) dexedSynths_[ch]->Kill();
        dexedMode_[ch] = false;
    }
    wantBank_[ch] = bank;
    wantProgram_[ch] = program;
    push({Ev::Program, uint8_t(ch), bank, program & 127, 0});
}

void Engine::apply(const Event& e)
{
    const int ch = e.ch;
    tsf* t = synth_[ch];
    switch (e.type) {
    case Ev::NoteOn:
        loopCapture(true, ch, e.a, e.b); // the MIDI recorder hears the live notes
        histAdd(true, ch, e.a, e.b);     // and the play history, always
        chNoteOn(ch, e.a, e.b);
        keys_[ch][e.a] = uint8_t(e.b);
        noteCount_[ch].fetch_add(1, std::memory_order_relaxed);
        break;
    case Ev::NoteOff:
        loopCapture(false, ch, e.a, 0);
        histAdd(false, ch, e.a, 0);
        chNoteOff(ch, e.a);
        keys_[ch][e.a] = 0;
        break;
    case Ev::CC:
        if (t && e.a != 0 && e.a != 32) tsf_channel_midi_control(t, ch, e.a, e.b); // bank select handled by the caller
        if (e.a == 120 || e.a == 123) { // also the note effects (an arpeggio would keep going)
            for (const auto& fx : fx_[ch])
                if (fx->IsNoteFx()) fx->NotesReset();
            noteIn_[ch].clear();
            if (t) tsf_channel_sounds_off_all(t, ch);
            sfBase_[ch] = sfLogical_[ch] = -1;
            if (fxBend_[ch] != 0) { fxBend_[ch] = 0; applyBend(ch); }
        }
        if (e.a == 120 && drumSynths_[ch]) drumSynths_[ch]->Kill();
        if (e.a == 120) { stringSynths_[ch].Kill(); guitarSynths_[ch].Kill(); padSynths_[ch].Kill(); }
        if (e.a == 123) { stringSynths_[ch].ReleaseAll(); guitarSynths_[ch].ReleaseAll(); padSynths_[ch].ReleaseAll(); }
        if (oneMode_[ch].load(std::memory_order_relaxed) && e.a != 0 && e.a != 32) oneSynths_[ch].Control(e.a, e.b); // mod wheel, sustain, all notes off
        if (e.a == 1) wt2Synths_[ch].SetModWheel(float(e.b) / 127.f); // (a mod matrix source)
        if (e.a == 120) wt2Synths_[ch].Kill();
        if (e.a == 123) wt2Synths_[ch].ReleaseAll();
        if (squeeMode_[ch].load(std::memory_order_relaxed) && e.a != 0 && e.a != 32) squeeSynths_[ch].Control(e.a, e.b); // wheel, breath, pedal, sustain, notes off
        if (e.a == 120) acidSynths_[ch].Kill();
        if (e.a == 123) acidSynths_[ch].ReleaseAll();
        if (e.a == 120) oldSynths_[ch].Kill();
        if (e.a == 123) oldSynths_[ch].ReleaseAll();
        if (e.a == 120) ngenSynths_[ch].Kill();
        if (e.a == 123) ngenSynths_[ch].ReleaseAll();
        if (e.a == 120) { chipSynths_[ch].Kill(); dsampSynths_[ch].Kill(); if (vocalSynths_[ch]) vocalSynths_[ch]->Kill(); }
        if (e.a == 123 && vocalSynths_[ch]) vocalSynths_[ch]->ReleaseAll();
        if (e.a == 120) { granSynths_[ch].Kill(); addSynths_[ch].Kill(); spcSynths_[ch].Kill(); }
        if (e.a == 123) { granSynths_[ch].ReleaseAll(); addSynths_[ch].ReleaseAll(); spcSynths_[ch].ReleaseAll(); }
        if (e.a == 123) chipSynths_[ch].ReleaseAll();
        if (e.a == 120) { samplers_[ch].Kill(); hexSynths_[ch].Kill(); monoSynths_[ch].Kill(); slicerSynths_[ch].Kill(); wtSynths_[ch].Kill(); if (dexedSynths_[ch]) dexedSynths_[ch]->Kill(); } // all sound off
        if (e.a == 123) { samplers_[ch].ReleaseAll(sampleRate_); hexSynths_[ch].ReleaseAll(); monoSynths_[ch].ReleaseAll(); slicerSynths_[ch].ReleaseAll(); wtSynths_[ch].ReleaseAll(); if (dexedSynths_[ch]) dexedSynths_[ch]->ReleaseAll(); } // all notes off
        if (e.a == 64 && dexedSynths_[ch]) dexedSynths_[ch]->Sustain(e.b >= 64);
        if (e.a == 1 && dexedSynths_[ch]) dexedSynths_[ch]->ModWheel(e.b);
        if (e.a == 120 || e.a == 123) std::fill(std::begin(keys_[ch]), std::end(keys_[ch]), 0);
        break;
    case Ev::Bend:
        userBend_[ch] = (e.a - 8192) / 8192.f * 2.f; // +-2 semitones within the +-24 wheel range
        applyBend(ch);
        break;
    case Ev::Program:
        applyProgram(ch, e.a, e.b);
        break;
    case Ev::Panic:
        active_.clear();
        for (int c = 0; c < kChannels; ++c) {
            if (synth_[c]) { tsf_channel_sounds_off_all(synth_[c], c); tsf_channel_set_sustain(synth_[c], c, 0); }
            samplers_[c].Kill();
            hexSynths_[c].Kill();
            monoSynths_[c].Kill();
            stringSynths_[c].Kill();
            guitarSynths_[c].Kill();
            padSynths_[c].Kill();
            oneSynths_[c].Kill();
            acidSynths_[c].Kill();
            oldSynths_[c].Kill();
            ngenSynths_[c].Kill();
            chipSynths_[c].Kill();
            dsampSynths_[c].Kill();
            if (vocalSynths_[c]) vocalSynths_[c]->Kill();
            granSynths_[c].Kill();
            addSynths_[c].Kill();
            spcSynths_[c].Kill();
            if (drumSynths_[c]) drumSynths_[c]->Kill(); // (PANIC missed the Drum Synth before)
            slicerSynths_[c].Kill();
            wtSynths_[c].Kill();
            wt2Synths_[c].Kill();
            squeeSynths_[c].Kill();
            if (dexedSynths_[c]) dexedSynths_[c]->Kill();
            for (const auto& fx : fx_[c])
                if (fx->IsNoteFx()) fx->NotesReset();
            noteIn_[c].clear();
            sfBase_[c] = sfLogical_[c] = -1;
            sfOff_[c] = sfTarget_[c] = 0;
            sfWheel(c);
            std::fill(std::begin(keys_[c]), std::end(keys_[c]), 0);
        }
        break;
    }
}

/* ------------------------------------------------------------ render */

void Engine::render(float* out, int frames)
{
    std::memset(out, 0, sizeof(float) * 2 * frames);
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        work_.swap(queue_);
    }
    std::lock_guard<std::mutex> lock(synthMutex_);
    FxContext fxCtx;
    fxCtx.block = ++block_;
    fxCtx.rate = sampleRate_;
    fxCtx.bpm = bpm_.load(std::memory_order_relaxed);
    fxCtx.playing = playing_.load(std::memory_order_relaxed);
    fxCtx.beat = seekTo_.load() >= 0 ? seekTo_.load() : position_.load(std::memory_order_relaxed);
    for (const Event& e : work_) apply(e);
    work_.clear();
    if (const float mp = std::clamp(masterPitch.load(std::memory_order_relaxed), -12.f, 12.f); mp != masterPitchOn_ || ++pitchCheck_ >= 64) {
        // the master Pitch to every instrument (also now and then: instruments made since)
        masterPitchOn_ = mp;
        pitchCheck_ = 0;
        if (mp != 0 || pitchWasOn_) for (int c = 0; c < kChannels; ++c) applyBend(c);
        pitchWasOn_ = mp != 0;
    }
    sequence(frames);
    looper(frames); // the Keyboard window's MIDI recorder
    histClock_ += frames;
    if (seq_ && !seq_->lanes.empty() && playing_.load(std::memory_order_relaxed)) automate(position_.load(std::memory_order_relaxed));
    fxCtx.levels = levels_;
    modulate(frames, fxCtx); // after automation (they never share a slider)
    runNoteFx(frames, fxCtx); // notes of this block through the note effects, to the instruments

    bool anySolo = false;
    for (const Strip& s : strip) anySolo |= s.solo.load(std::memory_order_relaxed);
    const int nBus = buses_.load(std::memory_order_relaxed);
    for (int b = 0; b < nBus; ++b) {
        if (busBuf_[b].size() < size_t(frames) * 2) busBuf_[b].resize(size_t(frames) * 2);
        std::fill(busBuf_[b].begin(), busBuf_[b].begin() + size_t(frames) * 2, 0.f);
    }

    const float decay = std::exp(-3.0f * frames / float(sampleRate_)); // ~ -26 dB/s meter fall
    int voices = 0;
    if (chBuf_.size() < size_t(frames) * 2) chBuf_.resize(size_t(frames) * 2);
    // audio taps: channels another channel's effect listens to (a Vocoder's carrier) are rendered
    // first, so their tap is this block's (a loop of them: the other one hears the previous block)
    int order[kChannels], nOrder = 0;
    bool source[kChannels] = {};
    for (int c = 0; c < kChannels; ++c) {
        if (tap_[c].size() < size_t(frames) * 2) tap_[c].assign(size_t(frames) * 2, 0.f); // (never: blocks are kBlock frames)
        tapPtr_[c] = tap_[c].data();
        for (const auto& fx : fx_[c]) {
            const int src = fx->SourceChannel();
            if (src >= 0 && src < kChannels && src != c) source[src] = true;
        }
    }
    // Audio Clips routed into a channel go first of all (their audio reaches it in this block)
    bool routed[kChannels] = {};
    for (int c = 0; c < kChannels; ++c) {
        routed[c] = strip[c].route.load(std::memory_order_relaxed) >= 1;
        hasIn_[c] = false;
    }
    for (int c = 0; c < kChannels; ++c) if (routed[c]) order[nOrder++] = c;
    for (int c = 0; c < kChannels; ++c) if (!routed[c] && source[c]) order[nOrder++] = c;
    for (int c = 0; c < kChannels; ++c) if (!routed[c] && !source[c]) order[nOrder++] = c;
    fxCtx.taps = tapPtr_;

    for (int oi = 0; oi < kChannels; ++oi) {
        const int c = order[oi];
        Strip& s = strip[c];
        tsf* t = synth_[c];
        Sampler& sp = samplers_[c];
        float pkL = 0, pkR = 0;
        HexSynth& hx = hexSynths_[c];
        const bool hexOn = hexMode_[c].load(std::memory_order_relaxed);
        MonoSynth& mn = monoSynths_[c];
        const bool monoOn = monoMode_[c].load(std::memory_order_relaxed);
        SlicerSynth& slc = slicerSynths_[c];
        const bool slicerOn = slicerMode_[c].load(std::memory_order_relaxed);
        WtSynth& wts = wtSynths_[c];
        const bool wtOn = wtMode_[c].load(std::memory_order_relaxed);
        DexedSynth* dx = dexedMode_[c].load(std::memory_order_relaxed) ? dexedSynths_[c].get() : nullptr;
        DrumSynth* dr = drumMode_[c].load(std::memory_order_relaxed) ? drumSynths_[c].get() : nullptr;
        StringSynth* str = stringMode_[c].load(std::memory_order_relaxed) ? &stringSynths_[c] : nullptr;
        GuitarSynth* gtr = guitarMode_[c].load(std::memory_order_relaxed) ? &guitarSynths_[c] : nullptr;
        PadSynth* pdn = padMode_[c].load(std::memory_order_relaxed) ? &padSynths_[c] : nullptr;
        OneSynth* one1 = oneMode_[c].load(std::memory_order_relaxed) ? &oneSynths_[c] : nullptr;
        Wt2Synth* wt2s = wt2Mode_[c].load(std::memory_order_relaxed) ? &wt2Synths_[c] : nullptr;
        SqueeSynth* sqs = squeeMode_[c].load(std::memory_order_relaxed) ? &squeeSynths_[c] : nullptr;
        AcidSynth* acd = acidMode_[c].load(std::memory_order_relaxed) ? &acidSynths_[c] : nullptr;
        OldSynth* olt = oldMode_[c].load(std::memory_order_relaxed) ? &oldSynths_[c] : nullptr;
        NoiseGenSynth* ngn = ngenMode_[c].load(std::memory_order_relaxed) ? &ngenSynths_[c] : nullptr;
        ChipSynth* chp = chipMode_[c].load(std::memory_order_relaxed) ? &chipSynths_[c] : nullptr;
        DrumSamplerSynth* dsm = dsampMode_[c].load(std::memory_order_relaxed) ? &dsampSynths_[c] : nullptr;
        VocalSynth* vcl = vocalMode_[c].load(std::memory_order_relaxed) ? vocalSynths_[c].get() : nullptr;
        GranularSynth* grn = granMode_[c].load(std::memory_order_relaxed) ? &granSynths_[c] : nullptr;
        AdditiveSynth* adds = addMode_[c].load(std::memory_order_relaxed) ? &addSynths_[c] : nullptr;
        SpectralSynth* spc = spcMode_[c].load(std::memory_order_relaxed) ? &spcSynths_[c] : nullptr;
        const int nv = sqs ? sqs->Active() : wt2s ? wt2s->Active() : one1 ? one1->Active() : pdn ? pdn->Active() : gtr ? gtr->Active() : spc ? spc->Active() : adds ? adds->Active() : grn ? grn->Active() : vcl ? vcl->Active() : dsm ? dsm->Active() : chp ? chp->Active() : ngn ? ngn->Active() : olt ? olt->Active() : acd ? acd->Active() : str ? str->Active() : dr ? dr->Active() : hexOn ? hx.Active() : monoOn ? mn.Active() : slicerOn ? slc.Active() : wtOn ? wts.Active() : dx ? dx->Active() : sp.Loaded() ? sp.Active() : t ? tsf_active_voice_count(t) : 0;
        const auto& chain = fx_[c];
        levels_[c] = 0;
        if (nv > 0 || !chain.empty() || hasIn_[c]) { // effects keep running for their tails (echo repeats)
            voices += nv;
            if (nv == 0 || hasIn_[c] || sp.Loaded() || hexOn || monoOn || slicerOn || wtOn || dx || dr || str || acd || olt || ngn || chp || dsm || vcl || grn || adds || spc || gtr || pdn || one1 || wt2s || sqs) std::fill(chBuf_.begin(), chBuf_.begin() + size_t(frames) * 2, 0.f);
            if (nv > 0) {
                if (sqs) sqs->Render(chBuf_.data(), frames, sampleRate_);
                else if (wt2s) wt2s->Render(chBuf_.data(), frames, sampleRate_, fxCtx.bpm);
                else if (one1) one1->Render(chBuf_.data(), frames, sampleRate_, fxCtx.bpm, fxCtx.beat, fxCtx.playing);
                else if (pdn) pdn->Render(chBuf_.data(), frames, sampleRate_, offline_.load(std::memory_order_relaxed));
                else if (gtr) gtr->Render(chBuf_.data(), frames, sampleRate_, fxCtx.bpm);
                else if (spc) spc->Render(chBuf_.data(), frames, sampleRate_, fxCtx.bpm);
                else if (adds) adds->Render(chBuf_.data(), frames, sampleRate_);
                else if (grn) grn->Render(chBuf_.data(), frames, sampleRate_);
                else if (vcl) vcl->Render(chBuf_.data(), frames, sampleRate_, offline_.load(std::memory_order_relaxed));
                else if (dsm) dsm->Render(chBuf_.data(), frames, sampleRate_);
                else if (chp) chp->Render(chBuf_.data(), frames, sampleRate_);
                else if (ngn) ngn->Render(chBuf_.data(), frames, sampleRate_);
                else if (olt) olt->Render(chBuf_.data(), frames, sampleRate_);
                else if (acd) acd->Render(chBuf_.data(), frames, sampleRate_);
                else if (str) str->Render(chBuf_.data(), frames, sampleRate_);
                else if (dr) dr->Render(chBuf_.data(), frames);
                else if (hexOn) hx.Render(chBuf_.data(), frames, sampleRate_);
                else if (monoOn) mn.Render(chBuf_.data(), frames, sampleRate_, fxCtx.bpm);
                else if (slicerOn) slc.Render(chBuf_.data(), frames, sampleRate_, fxCtx.bpm);
                else if (wtOn) wts.Render(chBuf_.data(), frames, sampleRate_);
                else if (dx) dx->Render(chBuf_.data(), frames);
                else if (sp.Loaded()) sp.Render(chBuf_.data(), frames);
                else tsf_render_float(t, chBuf_.data(), frames, 0);
            }
            if (hasIn_[c]) // the Audio Clips routed here: before the effects
                for (int i = 0; i < frames * 2; ++i) chBuf_[size_t(i)] += in_[c][size_t(i)];
            for (const auto& fx : chain)
                if (!fx->bypass.load(std::memory_order_relaxed)) fx->Process(chBuf_.data(), frames, fxCtx);
            { // its loudness, for the Envelope Follower (next block)
                float sum = 0;
                for (int i = 0; i < frames * 2; ++i) sum += chBuf_[size_t(i)] * chBuf_[size_t(i)];
                levels_[c] = std::sqrt(sum / float(std::max(1, frames * 2)));
            }
            if (source[c]) std::copy(chBuf_.begin(), chBuf_.begin() + size_t(frames) * 2, tap_[c].begin()); // after the effects, before fader / pan / mute
            // an Audio Clip with a route: into the master, or into a channel's input (that channel's
            // mute / solo then decide); no strip of its own, no sends
            const int route = s.route.load(std::memory_order_relaxed);
            const int dst = route - 1;
            const bool toCh = route >= 1 && dst < kChannels && dst != c;
            const bool audible = !s.mute.load(std::memory_order_relaxed) &&
                                 (toCh || !anySolo || s.solo.load(std::memory_order_relaxed));
            if (toCh && audible && !hasIn_[dst]) { std::fill(in_[dst].begin(), in_[dst].begin() + size_t(frames) * 2, 0.f); hasIn_[dst] = true; }
            const float g = s.gain.load(std::memory_order_relaxed);
            const float p = s.pan.load(std::memory_order_relaxed);
            // balance law: center = unity, hard side = +3 dB on that side
            const float gl = g * std::min(1.f, 1.f - p) * (p < 0 ? 1.f + .41f * -p : 1.f);
            const float gr = g * std::min(1.f, 1.f + p) * (p > 0 ? 1.f + .41f * p : 1.f);
            for (int i = 0; i < frames; ++i) {
                const float l = chBuf_[2 * i] * gl, r = chBuf_[2 * i + 1] * gr;
                pkL = std::max(pkL, std::fabs(l));
                pkR = std::max(pkR, std::fabs(r));
                if (!audible) continue;
                if (toCh) { in_[dst][2 * size_t(i)] += l; in_[dst][2 * size_t(i) + 1] += r; }
                else { out[2 * i] += l; out[2 * i + 1] += r; }
            }
            // sends: post-fader (fader, pan, mute) or pre (before them: only a solo elsewhere silences them)
            const bool pre = s.pre.load(std::memory_order_relaxed);
            const bool sendOn = route < 0 && (pre ? (!anySolo || s.solo.load(std::memory_order_relaxed)) : audible); // (a routed clip: none)
            for (int b = 0; sendOn && b < nBus; ++b) {
                const float sl = s.send[b].load(std::memory_order_relaxed);
                if (sl <= 0) continue;
                const float gsl = (pre ? 1.f : gl) * sl, gsr = (pre ? 1.f : gr) * sl;
                float* d = busBuf_[b].data();
                for (int i = 0; i < frames; ++i) { d[2 * i] += chBuf_[2 * i] * gsl; d[2 * i + 1] += chBuf_[2 * i + 1] * gsr; }
            }
            if (!audible) pkL = pkR = 0; // a muted strip shows no output
        } else if (source[c]) std::fill(tap_[c].begin(), tap_[c].begin() + size_t(frames) * 2, 0.f); // silent this block
        s.peakL.store(std::max(pkL, s.peakL.load(std::memory_order_relaxed) * decay), std::memory_order_relaxed);
        s.peakR.store(std::max(pkR, s.peakR.load(std::memory_order_relaxed) * decay), std::memory_order_relaxed);
    }

    for (int b = 0; b < nBus; ++b) { // send buses: effects, fader, pan, mute, into the master
        float* buf = busBuf_[b].data();
        for (const auto& fx : fx_[kBusFx + b])
            if (!fx->bypass.load(std::memory_order_relaxed)) fx->Process(buf, frames, fxCtx);
        Strip& s = bus[b];
        const bool on = !s.mute.load(std::memory_order_relaxed);
        const float g = s.gain.load(std::memory_order_relaxed), p = s.pan.load(std::memory_order_relaxed);
        const float gl = g * std::min(1.f, 1.f - p) * (p < 0 ? 1.f + .41f * -p : 1.f);
        const float gr = g * std::min(1.f, 1.f + p) * (p > 0 ? 1.f + .41f * p : 1.f);
        float pkL = 0, pkR = 0;
        if (on)
            for (int i = 0; i < frames; ++i) {
                const float l = buf[2 * i] * gl, r = buf[2 * i + 1] * gr;
                pkL = std::max(pkL, std::fabs(l));
                pkR = std::max(pkR, std::fabs(r));
                out[2 * i] += l;
                out[2 * i + 1] += r;
            }
        s.peakL.store(std::max(pkL, s.peakL.load(std::memory_order_relaxed) * decay), std::memory_order_relaxed);
        s.peakR.store(std::max(pkR, s.peakR.load(std::memory_order_relaxed) * decay), std::memory_order_relaxed);
    }

    for (const auto& fx : fx_[kMasterFx])
        if (!fx->bypass.load(std::memory_order_relaxed)) fx->Process(out, frames, fxCtx);

    const float mg = master.gain.load(std::memory_order_relaxed);
    const bool mMute = master.mute.load(std::memory_order_relaxed);
    float pkL = 0, pkR = 0;
    const float clickDecay = std::exp(-1.f / (.012f * sampleRate_)); // ~12 ms
    int nextClick = 0;
    const bool cap = capOn_.load(std::memory_order_acquire) && !capRing_.empty();
    const uint64_t capW = capWritten_.load(std::memory_order_relaxed);
    float capPk = 0;
    for (int i = 0; i < frames * 2; i += 2) {
        float l = mMute ? 0.f : out[i] * mg, r = mMute ? 0.f : out[i + 1] * mg;
        pkL = std::max(pkL, std::fabs(l));
        pkR = std::max(pkR, std::fabs(r));
        if (cap) { // Rec in the Audio Clips window: what plays, before the metronome
            const size_t k = size_t(((capW + uint64_t(i / 2)) & (kCapRing - 1)) * 2);
            capRing_[k] = std::clamp(l, -1.f, 1.f);
            capRing_[k + 1] = std::clamp(r, -1.f, 1.f);
            capPk = std::max(capPk, std::max(std::fabs(l), std::fabs(r)));
        }
        while (nextClick < nClicks_ && clicks_[nextClick].offset <= i / 2) { // metronome (not in the meter, not muted)
            const bool acc = clicks_[nextClick++].accent;
            clickInc_ = 2 * 3.14159265f * (acc ? 1760.f : 1175.f) / sampleRate_;
            clickAmp_ = (acc ? .45f : .28f) * metronomeVolume_.load(std::memory_order_relaxed) / .7f; // .7 = the old level
            clickPhase_ = 0;
            clickEnv_ = 1;
        }
        if (clickEnv_ > 1e-4f) {
            const float c = std::sin(clickPhase_) * clickEnv_ * clickAmp_;
            clickPhase_ += clickInc_;
            clickEnv_ *= clickDecay;
            l += c;
            r += c;
        }
        out[i] = std::clamp(l, -1.f, 1.f);
        out[i + 1] = std::clamp(r, -1.f, 1.f);
    }
    if (cap) {
        capWritten_.store(capW + uint64_t(frames), std::memory_order_release);
        capPeak_.store(std::max(capPk, capPeak_.load(std::memory_order_relaxed) * .9f), std::memory_order_relaxed);
    }
    nClicks_ = 0;
    if (preview_) { // sample preview: after the master, at the file's own speed (fades out over its last 5 ms)
        const SampleData& s = *preview_;
        const double step = double(s.rate) / sampleRate_, fadeLen = .005 * s.rate;
        for (int i = 0; i < frames; ++i) {
            if (previewPos_ >= double(s.frames) - 1) { preview_.reset(); previewOn_ = false; break; }
            const size_t i0 = size_t(previewPos_), i1 = i0 + 1;
            const float f = float(previewPos_ - double(i0));
            const float g = float(std::min(1.0, (double(s.frames) - previewPos_) / fadeLen)) * .8f;
            float l, r;
            if (s.channels == 2) {
                l = s.data[2 * i0] + (s.data[2 * i1] - s.data[2 * i0]) * f;
                r = s.data[2 * i0 + 1] + (s.data[2 * i1 + 1] - s.data[2 * i0 + 1]) * f;
            } else l = r = s.data[i0] + (s.data[i1] - s.data[i0]) * f;
            out[2 * i] = std::clamp(out[2 * i] + l * g, -1.f, 1.f);
            out[2 * i + 1] = std::clamp(out[2 * i + 1] + r * g, -1.f, 1.f);
            previewPos_ += step;
        }
    }
    master.peakL.store(std::max(pkL, master.peakL.load(std::memory_order_relaxed) * decay), std::memory_order_relaxed);
    master.peakR.store(std::max(pkR, master.peakR.load(std::memory_order_relaxed) * decay), std::memory_order_relaxed);
    voices_.store(voices, std::memory_order_relaxed);
}

/* ------------------------------------------------------------ device */

void Engine::StartDevice()
{
    if (running_) return;
    snd_pcm_t* pcm = nullptr;
    bool isFloat = true;
    const unsigned latencyUs = unsigned(std::clamp(bufferMs_, 2, 500)) * 1000;
    if (snd_pcm_open(&pcm, device_.c_str(), SND_PCM_STREAM_PLAYBACK, 0) != 0 && device_ != "default") {
        std::fprintf(stderr, "audio: can't open %s, using the default device\n", device_.c_str());
        snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0);
    }
    if (pcm) {
        if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_FLOAT_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, unsigned(sampleRate_), 1, latencyUs) < 0) {
            isFloat = false;
            if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, unsigned(sampleRate_), 1, latencyUs) < 0) {
                snd_pcm_close(pcm);
                pcm = nullptr;
            }
        }
    }
    if (pcm) {
        snd_pcm_uframes_t buffer = 0, period = 0;
        snd_pcm_get_params(pcm, &buffer, &period);
        char b[96];
        std::snprintf(b, sizeof b, "ALSA %d Hz %s %.1f ms", sampleRate_, isFloat ? "F32" : "S16", 1000.0 * buffer / sampleRate_);
        audioInfo_ = b;
        if (device_ != "default") audioInfo_ += " " + device_;
        audioOk_ = true;
    } else {
        audioInfo_ = "NO AUDIO DEVICE";
        std::fprintf(stderr, "audio: no ALSA playback device, running silent\n");
    }
    running_ = true;
    thread_ = std::thread([this, pcm, isFloat] { audioThread(pcm, isFloat); });
}

void Engine::RestartDevice()
{
    StopDevice();
    StartDevice();
}

std::vector<Engine::AudioDeviceInfo> Engine::OutputDevices()
{
    std::vector<AudioDeviceInfo> out = {{"default", "Default output"}};
    void** hints = nullptr;
    if (snd_device_name_hint(-1, "pcm", &hints) < 0 || !hints) return out;
    for (void** h = hints; *h; ++h) {
        char* name = snd_device_name_get_hint(*h, "NAME");
        char* desc = snd_device_name_get_hint(*h, "DESC");
        char* io = snd_device_name_get_hint(*h, "IOID");
        const bool playback = !io || std::string(io) == "Output"; // no IOID: both directions
        if (name && playback && std::string(name) != "default" && std::string(name) != "null") {
            std::string d = desc ? desc : name;
            for (char& c : d)
                if (c == '\n') c = ' ';
            out.push_back({name, d});
        }
        std::free(name);
        std::free(desc);
        std::free(io);
    }
    snd_device_name_free_hint(hints);
    return out;
}

void Engine::StopDevice()
{
    if (!running_) return;
    running_ = false;
    if (thread_.joinable()) thread_.join();
}

void Engine::audioThread(snd_pcm_t* pcm, bool isFloat)
{
    // flush denormals to zero: feedback effects decay into them and they are very slow on x86
    _mm_setcsr(_mm_getcsr() | 0x8040);
    std::vector<float> out(kBlock * 2);
    std::vector<int16_t> out16(kBlock * 2);
    auto next = std::chrono::steady_clock::now();
    const auto blockDur = std::chrono::nanoseconds(int64_t(1e9 * kBlock / sampleRate_));
    while (running_) {
        const auto t0 = std::chrono::steady_clock::now();
        render(out.data(), kBlock);
        const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        cpu_.store(float(cpu_.load() * .9 + .1 * used * sampleRate_ / kBlock), std::memory_order_relaxed);

        if (!pcm) { // silent: keep the clock so meters/events behave
            next += blockDur;
            std::this_thread::sleep_until(next);
            continue;
        }
        const void* data = out.data();
        if (!isFloat) {
            for (int i = 0; i < kBlock * 2; ++i) out16[i] = int16_t(std::lround(out[i] * 32767.f));
            data = out16.data();
        }
        snd_pcm_sframes_t left = kBlock;
        const char* p = static_cast<const char*>(data);
        const size_t frameBytes = isFloat ? 8 : 4;
        while (left > 0 && running_) {
            snd_pcm_sframes_t n = snd_pcm_writei(pcm, p, snd_pcm_uframes_t(left));
            if (n < 0) {
                n = snd_pcm_recover(pcm, int(n), 1);
                if (n < 0) { std::fprintf(stderr, "audio: %s\n", snd_strerror(int(n))); break; }
                continue;
            }
            left -= n;
            p += size_t(n) * frameBytes;
        }
    }
    if (pcm) {
        snd_pcm_drop(pcm);
        snd_pcm_close(pcm);
    }
}

} // namespace daw
