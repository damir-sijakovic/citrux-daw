#include "ui/InstrumentPanel.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/RackPanel.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace daw {

namespace {
std::string esc(const std::string& s)
{
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else o += c;
    }
    return o;
}
std::string presetValue(int bank, int prog) { return std::to_string(bank) + ":" + std::to_string(prog); }
const char* kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
std::string noteName(int key) { return std::string(kNoteNames[key % 12]) + std::to_string(key / 12 - 1); }
// attack / release steps, seconds
constexpr float kTimes[] = {0, .001f, .002f, .005f, .01f, .02f, .03f, .05f, .075f, .1f, .15f, .2f, .3f, .5f, .75f, 1, 1.5f, 2, 3, 5};
float stepTime(float v, int dir)
{
    const int n = int(std::size(kTimes));
    int i = 0;
    for (int k = 0; k < n; ++k)
        if (std::fabs(kTimes[k] - v) < std::fabs(kTimes[i] - v)) i = k;
    return kTimes[std::clamp(i + dir, 0, n - 1)];
}
std::string fmtTime(float s)
{
    char b[16];
    if (s < .001f) return "0ms";
    if (s < 1) std::snprintf(b, sizeof b, "%.0fms", s * 1000);
    else std::snprintf(b, sizeof b, "%.1fs", s);
    return b;
}
std::string fmtPct(float f)
{
    char b[16];
    std::snprintf(b, sizeof b, f > 0 && f < .1f ? "%.1f%%" : "%.0f%%", f * 100);
    return b;
}
} // namespace

void InstrumentPanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    if (Rml::Element* win = doc->GetElementById("win-instrument"))
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change, Rml::EventId::Mousescroll}) win->AddEventListener(id, this);
}

void InstrumentPanel::fillPresets()
{
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("inst-preset"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    char b[96];
    for (const Preset& p : Audio().Presets()) {
        std::snprintf(b, sizeof b, "%03d:%03d %s", p.bank, p.program, p.name.c_str());
        sel->Add(esc(b), presetValue(p.bank, p.program));
    }
    presetValue_.clear();
    syncing_ = false;
}

void InstrumentPanel::Update()
{
    Engine& eng = Audio();
    AppState& st = State();
    const int ch = st.channel;
    if (st.sfRevision != lastSfRev_) { lastSfRev_ = st.sfRevision; fillPresets(); }

    const bool smp = eng.IsSampler(ch);
    auto sample = eng.ChannelSample(ch);
    const SamplerParams& p = eng.sampler[ch];
    char b[200];
    std::snprintf(b, sizeof b, "%d|%d|%p|%d|%d%d%d|%g|%g|%g|%g|%s", ch, int(smp), (const void*)sample.get(), st.sfRevision, p.root.load(),
                  int(p.oneShot.load()), int(p.reverse.load()), p.attack.load(), p.release.load(), p.start.load(), p.end.load(),
                  eng.ChannelName(ch).c_str());
    if (sig_ != b) {
        sig_ = b;
        auto set = [&](const char* id, const std::string& v) { if (auto* e = doc_->GetElementById(id)) e->SetInnerRML(esc(v)); };
        auto show = [&](const char* id, bool on) { if (auto* e = doc_->GetElementById(id)) e->SetProperty("display", on ? "flex" : "none"); };
        std::snprintf(b, sizeof b, "Instrument - CH %02d %s", ch + 1, eng.ChannelName(ch).c_str());
        set("inst-title", b);
        if (auto* e = doc_->GetElementById("inst-type-sf")) e->SetClass("on", !smp);
        if (auto* e = doc_->GetElementById("inst-type-smp")) e->SetClass("on", smp);
        show("inst-sf", !smp);
        show("inst-smp", smp);
        set("inst-sfname", eng.SoundFontPath().empty() ? "no SoundFont" : std::filesystem::path(eng.SoundFontPath()).filename().string());
        if (sample) {
            std::snprintf(b, sizeof b, "%s   %.2f s  %s  %d kHz", sample->name.c_str(), sample->Seconds(), sample->channels == 2 ? "stereo" : "mono",
                          (sample->rate + 500) / 1000);
            set("inst-smpname", b);
        } else set("inst-smpname", "no sample: Choose... or click one in the browser's Samples tab");
        set("smp-root", noteName(p.root));
        set("smp-attack", fmtTime(p.attack));
        set("smp-release", fmtTime(p.release));
        set("smp-start", fmtPct(p.start));
        set("smp-end", fmtPct(p.end));
        if (auto* e = doc_->GetElementById("smp-oneshot")) e->SetClass("on", p.oneShot.load());
        if (auto* e = doc_->GetElementById("smp-reverse")) e->SetClass("on", p.reverse.load());
    }
    // the preset drop-down follows the channel
    const std::string v = presetValue(eng.ChannelBank(ch), eng.ChannelProgram(ch));
    if (v != presetValue_) {
        presetValue_ = v;
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("inst-preset"))) {
            syncing_ = true;
            sel->SetValue(v);
            syncing_ = false;
        }
    }
}

void InstrumentPanel::stepParam(const std::string& name, int dir, bool fine)
{
    SamplerParams& p = Audio().sampler[State().channel];
    const float pct = fine ? .001f : .01f;
    if (name == "root") p.root = std::clamp(p.root + dir, 0, 127);
    else if (name == "attack") p.attack = stepTime(p.attack, dir);
    else if (name == "release") p.release = stepTime(p.release, dir);
    else if (name == "start") p.start = std::clamp(p.start + dir * pct, 0.f, p.end - .001f);
    else if (name == "end") p.end = std::clamp(p.end + dir * pct, p.start + .001f, 1.f);
}

void InstrumentPanel::ProcessEvent(Rml::Event& e)
{
    Engine& eng = Audio();
    AppState& st = State();
    const int ch = st.channel;
    Rml::Element* t = e.GetTargetElement();
    if (e.GetId() == Rml::EventId::Change) {
        if (t->GetId() == "inst-preset" && !syncing_) {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            int bank = 0, prog = 0;
            if (std::sscanf(v.c_str(), "%d:%d", &bank, &prog) == 2) {
                presetValue_ = v;
                AssignPreset(ch, bank, prog);
            }
        }
        return;
    }
    if (e.GetId() == Rml::EventId::Mousescroll) {
        if (!t->HasAttribute("sv") || !eng.IsSampler(ch)) return;
        const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
        stepParam(t->GetAttribute<Rml::String>("sv", ""), dir, e.GetParameter<int>("shift_key", 0) != 0);
        e.StopPropagation();
        return;
    }
    Rml::Element* a = t;
    while (a && !a->HasAttribute("act")) a = a->GetParentNode();
    if (!a) return;
    const std::string act = a->GetAttribute<Rml::String>("act", "");
    const size_t colon = act.find(':');
    const std::string verb = act.substr(0, colon), rest = colon == std::string::npos ? "" : act.substr(colon + 1);
    if (verb == "inst") {
        if (rest == "sf" && eng.IsSampler(ch)) AssignPreset(ch, eng.ChannelBank(ch), eng.ChannelProgram(ch)); // back to its preset
        else if (rest == "smp" && !eng.IsSampler(ch)) { eng.sampler[ch].Reset(); eng.SetEmptySampler(ch); st.chooseSample = true; }
        else if (rest == "prev") RackPanel::StepProgram(ch, -1);
        else if (rest == "next") RackPanel::StepProgram(ch, 1);
        else if (rest == "choose") st.chooseSample = true;
    } else if (verb == "smp") { // smp:<param>[:+|-]
        if (!eng.IsSampler(ch)) return;
        const size_t c2 = rest.find(':');
        const std::string name = rest.substr(0, c2);
        SamplerParams& p = eng.sampler[ch];
        if (name == "oneshot") p.oneShot = !p.oneShot.load();
        else if (name == "reverse") p.reverse = !p.reverse.load();
        else if (c2 != std::string::npos) stepParam(name, rest.substr(c2 + 1) == "+" ? 1 : -1, false);
    }
}

} // namespace daw
