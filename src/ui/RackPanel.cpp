#include "ui/RackPanel.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/MidiIn.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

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
constexpr float kTimes[] = {0, .001f, .002f, .005f, .01f, .02f, .03f, .05f, .075f, .1f, .15f, .2f, .3f,
                            .5f, .75f, 1, 1.5f, 2, 3, 5};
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
bool isWav(const std::filesystem::path& p)
{
    std::string e = p.extension().string();
    for (char& c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
    return e == ".wav";
}
} // namespace

void RackPanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    Rml::Element* rack = doc->GetElementById("rack");
    std::string rml;
    for (int c = 0; c < kChannels; ++c) {
        char n[8];
        std::snprintf(n, sizeof n, "%02d", c + 1);
        const std::string i = std::to_string(c);
        rml += "<div class=\"crow\" id=\"crow" + i + "\">"
               "<div class=\"btn cnum\" act=\"chsel:" + i + "\">" + n + "</div>"
               "<div class=\"led\" id=\"cled" + i + "\"/>"
               "<div class=\"cname screen" + (c == kDrumChannel ? std::string(" drum") : "") + "\" id=\"cname" + i + "\" act=\"chsel:" + i + "\">-</div>"
               "<div class=\"arrows\"><div class=\"abtn\" act=\"prog-:" + i + "\">▲</div><div class=\"abtn\" act=\"prog+:" + i + "\">▼</div></div>"
               "<div class=\"cbp screen\" id=\"cbp" + i + "\">-</div>"
               "<div class=\"cvol screen\" id=\"cvol" + i + "\">-</div>"
               "<div class=\"btn sq m\" id=\"cmute" + i + "\" act=\"mute:" + i + "\" title=\"Mute\">M</div>"
               "<div class=\"btn sq s\" id=\"csolo" + i + "\" act=\"solo:" + i + "\" title=\"Solo\">S</div>"
               "</div>";
    }
    rack->SetInnerRML(rml);
    for (int c = 0; c < kChannels; ++c) {
        const std::string i = std::to_string(c);
        Row& r = rows_[c];
        r.el = doc->GetElementById("crow" + i);
        r.led = doc->GetElementById("cled" + i);
        r.name = doc->GetElementById("cname" + i);
        r.bp = doc->GetElementById("cbp" + i);
        r.vol = doc->GetElementById("cvol" + i);
        r.mute = doc->GetElementById("cmute" + i);
        r.solo = doc->GetElementById("csolo" + i);
    }
    Rml::Element* win = doc->GetElementById("win-channels");
    win->AddEventListener(Rml::EventId::Click, this);
    win->AddEventListener(Rml::EventId::Change, this);
    win->AddEventListener(Rml::EventId::Mousescroll, this);
}

void RackPanel::fillPresetSelect()
{
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("rack-preset"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    char b[96];
    for (const Preset& p : Audio().Presets()) {
        std::snprintf(b, sizeof b, "%03d:%03d %s", p.bank, p.program, p.name.c_str());
        sel->Add(esc(b), presetValue(p.bank, p.program));
    }
    selValue_.clear();
    syncing_ = false;
}

void RackPanel::Update(double dt)
{
    Engine& eng = Audio();
    const AppState& st = State();
    if (st.sfRevision != lastSfRev_) { lastSfRev_ = st.sfRevision; fillPresetSelect(); }

    char b[32];
    for (int c = 0; c < kChannels; ++c) {
        Row& r = rows_[c];
        const int bank = eng.ChannelBank(c), prog = eng.ChannelProgram(c);
        const bool smp = eng.IsSampler(c);
        const std::string name = eng.ChannelName(c);
        if (name != r.name_) { r.name_ = name; r.name->SetInnerRML(esc(name)); }
        r.name->SetClass("smp", smp);
        r.name->SetClass("drum", c == kDrumChannel && !smp);
        if (smp) std::snprintf(b, sizeof b, "SAMPLE");
        else std::snprintf(b, sizeof b, "%03d:%03d", bank, prog);
        if (r.bp_ != b) { r.bp_ = b; r.bp->SetInnerRML(b); }
        const float db = GainToDb(eng.strip[c].gain.load());
        if (db < -90) std::snprintf(b, sizeof b, "-inf");
        else std::snprintf(b, sizeof b, "%+.1f", std::fabs(db) < .05f ? 0.f : db);
        if (r.vol_ != b) { r.vol_ = b; r.vol->SetInnerRML(b); }
        r.el->SetClass("sel", c == st.channel);
        r.mute->SetClass("on", eng.strip[c].mute.load());
        r.solo->SetClass("on", eng.strip[c].solo.load());
        const unsigned n = eng.NoteCounter(c);
        if (n != r.notes) { r.notes = n; r.flash = .12; }
        else r.flash -= dt;
        r.led->SetClass("on", r.flash > 0);
    }

    updateSampler();

    // instrument drop-down follows the selected channel
    const std::string v = presetValue(eng.ChannelBank(st.channel), eng.ChannelProgram(st.channel));
    if (v != selValue_) {
        selValue_ = v;
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("rack-preset"))) {
            syncing_ = true;
            sel->SetValue(v);
            syncing_ = false;
        }
    }
}

void RackPanel::updateSampler()
{
    Engine& eng = Audio();
    const int ch = State().channel;
    auto sample = eng.ChannelSample(ch);
    const SamplerParams& p = eng.sampler[ch];
    char b[160];
    std::snprintf(b, sizeof b, "%d|%p|%d%d%d|%g|%g|%g|%g", ch, (const void*)sample.get(), p.root.load(), int(p.oneShot.load()),
                  int(p.reverse.load()), p.attack.load(), p.release.load(), p.start.load(), p.end.load());
    if (smpSig_ == b) return;
    smpSig_ = b;
    auto show = [&](const char* id, bool on, const char* disp) {
        if (auto* e = doc_->GetElementById(id)) e->SetProperty("display", on ? disp : "none");
    };
    const bool smp = sample != nullptr;
    show("rack-preset", !smp, "inline-block");
    show("rack-sample", smp, "block");
    show("rack-tosf", smp, "block");
    show("rack-sampler", smp, "flex");
    if (!smp) return;
    auto set = [&](const char* id, const std::string& v) { if (auto* e = doc_->GetElementById(id)) e->SetInnerRML(esc(v)); };
    std::snprintf(b, sizeof b, "%s  %.2fs %s %dk", sample->name.c_str(), sample->Seconds(), sample->channels == 2 ? "ST" : "M",
                  (sample->rate + 500) / 1000);
    set("rack-sample", b);
    set("smp-root", noteName(p.root));
    set("smp-attack", fmtTime(p.attack));
    set("smp-release", fmtTime(p.release));
    set("smp-start", fmtPct(p.start));
    set("smp-end", fmtPct(p.end));
    if (auto* e = doc_->GetElementById("smp-oneshot")) e->SetClass("on", p.oneShot.load());
    if (auto* e = doc_->GetElementById("smp-reverse")) e->SetClass("on", p.reverse.load());
}

void RackPanel::stepParam(const std::string& name, int dir, bool fine)
{
    SamplerParams& p = Audio().sampler[State().channel];
    const float pct = fine ? .001f : .01f;
    if (name == "root") p.root = std::clamp(p.root + dir, 0, 127);
    else if (name == "attack") p.attack = stepTime(p.attack, dir);
    else if (name == "release") p.release = stepTime(p.release, dir);
    else if (name == "start") p.start = std::clamp(p.start + dir * pct, 0.f, p.end - .001f);
    else if (name == "end") p.end = std::clamp(p.end + dir * pct, p.start + .001f, 1.f);
}

void RackPanel::StepSample(int ch, int delta)
{
    namespace fs = std::filesystem;
    auto cur = Audio().ChannelSample(ch);
    if (!cur) return;
    std::vector<fs::path> files;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(fs::path(cur->path).parent_path(), ec))
        if (e.is_regular_file(ec) && isWav(e.path())) files.push_back(e.path());
    if (files.empty()) return;
    std::sort(files.begin(), files.end());
    int idx = 0;
    for (size_t i = 0; i < files.size(); ++i)
        if (files[i] == fs::path(cur->path)) { idx = int(i); break; }
    idx = (idx + delta + int(files.size())) % int(files.size());
    AssignSample(ch, files[idx].string());
}

void RackPanel::StepProgram(int ch, int delta)
{
    Engine& eng = Audio();
    if (eng.IsSampler(ch)) { StepSample(ch, delta); return; }
    const auto& ps = eng.Presets();
    if (ps.empty()) return;
    const int bank = eng.ChannelBank(ch), prog = eng.ChannelProgram(ch);
    int idx = 0;
    for (size_t i = 0; i < ps.size(); ++i)
        if (ps[i].bank == bank && ps[i].program == prog) { idx = int(i); break; }
    idx = (idx + delta + int(ps.size())) % int(ps.size());
    eng.SetProgram(ch, ps[idx].bank, ps[idx].program);
}

void RackPanel::ResetGM()
{
    for (int c = 0; c < kChannels; ++c) AssignPreset(c, c == kDrumChannel ? 128 : 0, DefaultProgram(c));
}

void RackPanel::ProcessEvent(Rml::Event& e)
{
    Rml::Element* t = e.GetTargetElement();
    if (e.GetId() == Rml::EventId::Change) {
        if (t->GetId() == "rack-preset" && !syncing_) {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            int bank = 0, prog = 0;
            if (std::sscanf(v.c_str(), "%d:%d", &bank, &prog) == 2) {
                selValue_ = v;
                AssignPreset(State().channel, bank, prog);
            }
        }
        return;
    }
    if (e.GetId() == Rml::EventId::Mousescroll) {
        if (!t->HasAttribute("sv") || !Audio().IsSampler(State().channel)) return;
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
    const std::string verb = act.substr(0, colon);
    const int ch = colon == std::string::npos ? -1 : std::atoi(act.c_str() + colon + 1);
    Engine& eng = Audio();
    if (verb == "resetrack") { ResetGM(); return; }
    if (verb == "smpclear") { eng.ClearSample(State().channel); return; }
    if (verb == "smp") { // smp:<param>[:+|-]
        if (!eng.IsSampler(State().channel)) return;
        const std::string rest = act.substr(colon + 1);
        const size_t c2 = rest.find(':');
        const std::string name = rest.substr(0, c2);
        SamplerParams& p = eng.sampler[State().channel];
        if (name == "oneshot") p.oneShot = !p.oneShot.load();
        else if (name == "reverse") p.reverse = !p.reverse.load();
        else if (c2 != std::string::npos) stepParam(name, rest.substr(c2 + 1) == "+" ? 1 : -1, false);
        return;
    }
    if (ch < 0 || ch >= kChannels) return;
    if (verb == "chsel") { State().channel = ch; Midi().selectedChannel = ch; }
    else if (verb == "prog+") StepProgram(ch, 1);
    else if (verb == "prog-") StepProgram(ch, -1);
    else if (verb == "mute") eng.strip[ch].mute = !eng.strip[ch].mute.load();
    else if (verb == "solo") eng.strip[ch].solo = !eng.strip[ch].solo.load();
}

} // namespace daw
