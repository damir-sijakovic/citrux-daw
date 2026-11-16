#include "ui/AutomationPanel.h"
#include "AppState.h"
#include "Automation.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>

namespace daw {

namespace {
std::string esc(const std::string& s)
{
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}
} // namespace

void AutomationPanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    if (Rml::Element* win = doc->GetElementById("win-automation"))
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change}) win->AddEventListener(id, this);
}

void AutomationPanel::Update()
{
    AppState& st = State();
    Engine& eng = Audio();
    if (!st.song.findLane(st.autoLane) && !st.song.automation.empty()) st.autoLane = st.song.automation.front().id;
    // the lanes
    std::string sig = std::to_string(st.autoLane) + "|" + std::to_string(st.sfRevision) + "|" + std::to_string(eng.FxRevision());
    for (const AutoLane& l : st.song.automation) sig += "|" + std::to_string(l.id) + l.target + (l.on ? "1" : "0");
    if (sig != laneSig_) {
        laneSig_ = sig;
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("auto-lane"))) {
            syncing_ = true;
            sel->RemoveAll();
            if (st.song.automation.empty()) sel->Add("(no lanes)", "0");
            for (const AutoLane& l : st.song.automation) {
                const AutoTarget d = DescribeAutoTarget(l.target);
                sel->Add(esc((l.on ? "" : "(off) ") + (d.valid ? d.label : l.target + " (missing)")), std::to_string(l.id));
            }
            sel->SetValue(std::to_string(st.autoLane));
            syncing_ = false;
        }
        const AutoLane* l = st.song.findLane(st.autoLane);
        if (Rml::Element* b = doc_->GetElementById("auto-on")) b->SetClass("on", l && l->on);
    }
    // what can be added: the selected channel (the master / a bus when selected in the mixer)
    const int chain = st.fxTarget();
    std::string asig = std::to_string(chain) + "|" + std::to_string(eng.FxRevision()) + "|" + eng.ChannelName(chain < kChannels ? chain : 0) + "|" +
                       std::to_string(eng.Buses());
    if (asig != addSig_) {
        addSig_ = asig;
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("auto-add"))) {
            syncing_ = true;
            sel->RemoveAll();
            const std::string who = chain == kMasterFx ? "Master" : chain >= kBusFx ? "Bus " + std::to_string(chain - kBusFx + 1)
                                                                                    : "CH " + std::to_string(chain + 1);
            sel->Add(esc("Add lane for " + who + "..."), "");
            for (const auto& [target, label] : AutoTargetsFor(chain)) sel->Add(esc(label), target);
            sel->SetValue("");
            syncing_ = false;
        }
    }
}

void AutomationPanel::ProcessEvent(Rml::Event& e)
{
    AppState& st = State();
    Rml::Element* t = e.GetTargetElement();
    if (e.GetId() == Rml::EventId::Change) {
        if (syncing_) return;
        const std::string v = e.GetParameter<Rml::String>("value", "");
        if (t->GetId() == "auto-lane") st.autoLane = std::atoi(v.c_str());
        else if (t->GetId() == "auto-add" && !v.empty()) { AddAutomationLane(v); addSig_.clear(); }
        laneSig_.clear();
        return;
    }
    Rml::Element* a = t;
    while (a && !a->HasAttribute("act")) a = a->GetParentNode();
    if (!a) return;
    const std::string act = a->GetAttribute<Rml::String>("act", "");
    if (act == "auto:on") {
        if (AutoLane* l = st.song.findLane(st.autoLane)) { l->on = !l->on; st.touch(); }
    } else if (act == "auto:del") {
        if (st.song.findLane(st.autoLane)) RemoveAutomationLane(st.autoLane);
    }
    laneSig_.clear();
}

} // namespace daw
