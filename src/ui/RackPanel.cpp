#include "ui/RackPanel.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/MidiIn.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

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
        const Preset* p = eng.FindPreset(bank, prog);
        const std::string name = p ? p->name : "---";
        if (name != r.name_) { r.name_ = name; r.name->SetInnerRML(esc(name)); }
        std::snprintf(b, sizeof b, "%03d:%03d", bank, prog);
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

void RackPanel::StepProgram(int ch, int delta)
{
    Engine& eng = Audio();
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
    static const int gm[kChannels] = {0, 33, 48, 25, 81, 89, 61, 73, 4, 0, 11, 19, 56, 40, 29, 95};
    for (int c = 0; c < kChannels; ++c) Audio().SetProgram(c, c == kDrumChannel ? 128 : 0, gm[c]);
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
                Audio().SetProgram(State().channel, bank, prog);
            }
        }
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
    if (ch < 0 || ch >= kChannels) return;
    if (verb == "chsel") { State().channel = ch; Midi().selectedChannel = ch; }
    else if (verb == "prog+") StepProgram(ch, 1);
    else if (verb == "prog-") StepProgram(ch, -1);
    else if (verb == "mute") eng.strip[ch].mute = !eng.strip[ch].mute.load();
    else if (verb == "solo") eng.strip[ch].solo = !eng.strip[ch].solo.load();
}

} // namespace daw
