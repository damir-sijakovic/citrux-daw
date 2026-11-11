#include "ui/InstrumentPanel.h"
#include "AppState.h"
#include "audio/Engine.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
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
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change, Rml::EventId::Mousescroll, Rml::EventId::Dblclick})
            win->AddEventListener(id, this);
    // HexWave rows (same look as effect parameters): built once, values refreshed per channel
    std::string rml;
    const auto& ps = HexParams::Params();
    for (size_t i = 0; i < ps.size(); ++i) {
        const ParamInfo& p = ps[i];
        const std::string si = std::to_string(i);
        rml += "<div class=\"fxp\"><span class=\"fxpn\" hxdef=\"" + si + "\" title=\"Double-click: default\">" + esc(p.name) + "</span>";
        if (p.kind == ParamInfo::Kind::Choice) {
            rml += "<select class=\"fxsel\" id=\"hxs" + si + "\" hx=\"" + si + "\">";
            for (size_t k = 0; k < p.choices.size(); ++k) rml += "<option value=\"" + std::to_string(k) + "\">" + esc(p.choices[k]) + "</option>";
            rml += "</select><div class=\"grow\"/>";
        } else if (p.kind == ParamInfo::Kind::Toggle) {
            rml += "<div class=\"btn fxtog\" id=\"hxs" + si + "\" hxtog=\"" + si + "\">" + esc(p.name) + "</div><div class=\"grow\"/>";
        } else {
            rml += "<input type=\"range\" class=\"fxs\" id=\"hxs" + si + "\" hx=\"" + si +
                   "\" min=\"0\" max=\"1\" step=\"0.0005\" value=\"0\"/><div class=\"fxpv screen\" id=\"hxv" + si + "\"/>";
        }
        rml += "</div>";
    }
    if (Rml::Element* box = doc->GetElementById("hex-params")) box->SetInnerRML(rml);
    hexShown_.assign(ps.size(), std::string("\x01"));
}

void InstrumentPanel::refreshHex(bool sliders)
{
    const HexParams& hp = Audio().hex[State().channel];
    const auto& ps = HexParams::Params();
    syncing_ = true;
    for (size_t i = 0; i < ps.size(); ++i) {
        const ParamInfo& p = ps[i];
        const std::string si = std::to_string(i);
        const float v = hp.Get(int(i));
        const std::string text = FormatParam(p, v);
        if (text != hexShown_[i]) {
            hexShown_[i] = text;
            if (p.kind == ParamInfo::Kind::Choice) {
                if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("hxs" + si))) s->SetValue(std::to_string(int(v)));
            } else if (p.kind == ParamInfo::Kind::Toggle) {
                if (Rml::Element* b = doc_->GetElementById("hxs" + si)) b->SetClass("on", v >= .5f);
            } else {
                if (Rml::Element* e = doc_->GetElementById("hxv" + si)) e->SetInnerRML(esc(text));
                sliders = true;
            }
        }
        if (sliders && (p.kind == ParamInfo::Kind::Linear || p.kind == ParamInfo::Kind::Log))
            if (auto* in = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("hxs" + si))) {
                char b[32];
                std::snprintf(b, sizeof b, "%.4f", ParamToNorm(p, v));
                if (in->GetValue() != b) in->SetValue(b);
            }
    }
    syncing_ = false;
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

    const bool smp = eng.IsSampler(ch), hx = eng.IsHexSynth(ch);
    if (hx) refreshHex(ch != hexChannel_);
    hexChannel_ = hx ? ch : -1;
    auto sample = eng.ChannelSample(ch);
    const SamplerParams& p = eng.sampler[ch];
    char b[200];
    std::snprintf(b, sizeof b, "%d|%d%d|%p|%d|%d%d%d|%g|%g|%g|%g|%s", ch, int(smp), int(hx), (const void*)sample.get(), st.sfRevision, p.root.load(),
                  int(p.oneShot.load()), int(p.reverse.load()), p.attack.load(), p.release.load(), p.start.load(), p.end.load(),
                  eng.ChannelName(ch).c_str());
    if (sig_ != b) {
        sig_ = b;
        auto set = [&](const char* id, const std::string& v) { if (auto* e = doc_->GetElementById(id)) e->SetInnerRML(esc(v)); };
        auto show = [&](const char* id, bool on) { if (auto* e = doc_->GetElementById(id)) e->SetProperty("display", on ? "flex" : "none"); };
        std::snprintf(b, sizeof b, "Instrument - CH %02d %s", ch + 1, eng.ChannelName(ch).c_str());
        set("inst-title", b);
        show("inst-sf", !smp && !hx);
        show("inst-smp", smp);
        show("inst-hex", hx);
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
    if (e.GetId() == Rml::EventId::Change && t->HasAttribute("hx")) { // HexWave slider / choice
        if (syncing_ || !eng.IsHexSynth(ch)) return;
        const int i = t->GetAttribute<int>("hx", -1);
        const auto& ps = HexParams::Params();
        if (i < 0 || i >= int(ps.size())) return;
        const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
        const ParamInfo& p = ps[size_t(i)];
        eng.hex[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
        refreshHex(i == HexParams::kWave); // a wave preset moves the shape sliders
        return;
    }
    if (e.GetId() == Rml::EventId::Dblclick) {
        Rml::Element* d = t;
        while (d && !d->HasAttribute("hxdef")) d = d->GetParentNode();
        if (d && eng.IsHexSynth(ch)) {
            const int i = d->GetAttribute<int>("hxdef", -1);
            if (i >= 0 && i < HexParams::kCount) { eng.hex[ch].Set(i, HexParams::Params()[size_t(i)].def); refreshHex(true); }
        }
        return;
    }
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
    if (e.GetId() == Rml::EventId::Mousescroll && eng.IsHexSynth(ch)) {
        Rml::Element* s = t;
        while (s && !s->HasAttribute("hx")) s = s->GetParentNode();
        if (!s) return;
        const int i = s->GetAttribute<int>("hx", -1);
        const auto& ps = HexParams::Params();
        if (i < 0 || i >= int(ps.size())) return;
        const ParamInfo& p = ps[size_t(i)];
        const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
        if (p.kind == ParamInfo::Kind::Choice) eng.hex[ch].Set(i, eng.hex[ch].Get(i) + dir);
        else {
            const float step = e.GetParameter<int>("shift_key", 0) ? .002f : .01f;
            eng.hex[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.hex[ch].Get(i)) + dir * step));
        }
        refreshHex(true);
        e.StopPropagation();
        return;
    }
    if (e.GetId() == Rml::EventId::Mousescroll) {
        if (!t->HasAttribute("sv") || !eng.IsSampler(ch)) return;
        const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
        stepParam(t->GetAttribute<Rml::String>("sv", ""), dir, e.GetParameter<int>("shift_key", 0) != 0);
        e.StopPropagation();
        return;
    }
    if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("hxtog")) x = x->GetParentNode(); return x; }();
        g && eng.IsHexSynth(ch)) {
        const int i = g->GetAttribute<int>("hxtog", -1);
        eng.hex[ch].Set(i, eng.hex[ch].Get(i) >= .5f ? 0.f : 1.f);
        refreshHex(true);
        return;
    }
    Rml::Element* a = t;
    while (a && !a->HasAttribute("act")) a = a->GetParentNode();
    if (!a) return;
    const std::string act = a->GetAttribute<Rml::String>("act", "");
    const size_t colon = act.find(':');
    const std::string verb = act.substr(0, colon), rest = colon == std::string::npos ? "" : act.substr(colon + 1);
    if (verb == "inst") {
        if (rest == "choose") st.chooseSample = true;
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
