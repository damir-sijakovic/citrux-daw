#include "ui/SettingsPanel.h"
#include "AppState.h"
#include "Locale.h"
#include "audio/Engine.h"
#include "audio/MidiIn.h"
#include "ui/ColorScheme.h"
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace daw {

namespace {

std::string esc(const std::string& s)
{
    std::string o;
    for (char c : s) {
        if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '&') o += "&amp;";
        else o += c;
    }
    return o;
}

Rml::ElementFormControlSelect* select(Rml::ElementDocument* doc, const char* id)
{
    return dynamic_cast<Rml::ElementFormControlSelect*>(doc->GetElementById(id));
}

// the nearest of a select's numeric values
std::string nearest(const std::vector<int>& choices, int v)
{
    int best = choices.front();
    for (int c : choices)
        if (std::abs(c - v) < std::abs(best - v)) best = c;
    return std::to_string(best);
}

} // namespace

void SettingsPanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    if (Rml::Element* win = doc->GetElementById("win-settings"))
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change})
            win->AddEventListener(id, this);
}

void SettingsPanel::fillDevices()
{
    auto* sel = select(doc_, "set-dev");
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    devices_.clear();
    const std::string current = Audio().Device();
    bool found = false;
    for (const auto& d : Engine::OutputDevices()) {
        devices_.push_back(d.name);
        sel->Add(esc(d.name == "default" ? d.description : d.description + "  (" + d.name + ")"), std::to_string(devices_.size() - 1));
        found |= d.name == current;
    }
    if (!found) { // a saved device that is not there now: still listed (it is what Apply would use)
        devices_.push_back(current);
        sel->Add(esc(current + "  (not found)"), std::to_string(devices_.size() - 1));
    }
    for (size_t i = 0; i < devices_.size(); ++i)
        if (devices_[i] == current) sel->SetValue(std::to_string(i));
    syncing_ = false;
}

void SettingsPanel::refresh(bool all)
{
    Engine& eng = Audio();
    const AppState& st = State();
    syncing_ = true;
    if (all) {
        if (auto* s = select(doc_, "set-buf")) s->SetValue(nearest({5, 10, 20, 40, 80}, eng.BufferMs()));
        if (auto* s = select(doc_, "set-scale")) s->SetValue(nearest({75, 90, 100, 110, 125, 150, 175, 200}, int(std::lround(st.uiScale * 100))));
        if (auto* s = select(doc_, "set-midi")) s->SetValue(Midi().route == MidiIn::Route::Multi ? "multi" : "follow");
        if (auto* s = select(doc_, "set-colors")) s->SetValue(std::to_string(ColorScheme()));
        if (auto* s = select(doc_, "set-keys")) s->SetValue(std::to_string(st.keyLayout));
        if (auto* s = select(doc_, "set-qwertz")) s->SetValue(st.keyQwertz ? "1" : "0");
        if (auto* s = select(doc_, "set-language")) {
            s->RemoveAll();
            for (const auto& [code, name] : LocaleLanguages()) s->Add(name, code);
            s->SetValue(st.language);
        }
        if (auto* s = select(doc_, "set-backdrop")) { // None, then the images (the folder read again each time)
            s->RemoveAll();
            s->Add("None", "");
            for (const std::string& f : BackdropFiles()) s->Add(f.substr(0, f.rfind('.')), f);
            s->SetValue(st.backdrop);
        }
        if (auto* r = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("set-bpm"))) r->SetValue(std::to_string(st.newSongBpm));
        if (auto* r = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("set-metro")))
            r->SetValue(std::to_string(int(std::lround(eng.MetronomeVolume() * 100))));
    }
    if (Rml::Element* e = doc_->GetElementById("set-status")) e->SetInnerRML(esc(eng.AudioInfo()));
    if (Rml::Element* e = doc_->GetElementById("set-confirm")) e->SetClass("on", st.confirmExit);
    if (Rml::Element* e = doc_->GetElementById("set-keyrev")) e->SetClass("on", st.keyReverse);
    if (Rml::Element* e = doc_->GetElementById("set-tint")) e->SetClass("on", st.backdropTint);
    if (Rml::Element* e = doc_->GetElementById("set-bpmv")) e->SetInnerRML(std::to_string(st.newSongBpm) + " BPM");
    if (Rml::Element* e = doc_->GetElementById("set-metrov")) e->SetInnerRML(std::to_string(int(std::lround(eng.MetronomeVolume() * 100))) + " %");
    syncing_ = false;
}

void SettingsPanel::Update()
{
    if (!doc_) return;
    Rml::Element* win = doc_->GetElementById("win-settings");
    const bool shown = win && win->IsVisible();
    if (shown && !wasShown_) { fillDevices(); refresh(true); } // opened: the devices now, every value
    wasShown_ = shown;
    if (!shown) return;
    // what can change elsewhere: the toolbar's MIDI switch, the audio status
    const std::string sig = Audio().AudioInfo() + "|" + std::to_string(int(Midi().route.load()));
    if (sig != sig_) { sig_ = sig; refresh(true); }
}

void SettingsPanel::ProcessEvent(Rml::Event& e)
{
    Rml::Element* t = e.GetTargetElement();
    AppState& st = State();
    Engine& eng = Audio();
    if (e.GetId() == Rml::EventId::Change) {
        if (syncing_) return;
        const std::string id = t->GetId();
        const std::string v = e.GetParameter<Rml::String>("value", "");
        if (id == "set-midi") Midi().route = v == "multi" ? MidiIn::Route::Multi : MidiIn::Route::Follow;
        else if (id == "set-scale") { // live: the whole interface at the new size
            st.uiScale = std::clamp(std::atoi(v.c_str()), 50, 250) / 100.f;
            if (Rml::Context* c = doc_->GetContext()) c->SetDensityIndependentPixelRatio(st.screenScale * st.uiScale);
        } else if (id == "set-colors") { // the whole interface at once: the stylesheet and the drawn views
            SetColorScheme(std::atoi(v.c_str()));
            ApplyColorScheme(doc_, st.root);
            ApplyBackdrop(doc_); // a tint takes the new background color
        } else if (id == "set-language") { // read when the program starts (the layout is built in it)
            if (v != st.language) {
                st.language = v;
                st.notify("RESTART CITRUX TO CHANGE THE LANGUAGE");
            }
        } else if (id == "set-backdrop") { // live
            st.backdrop = v;
            ApplyBackdrop(doc_);
        } else if (id == "set-keys") st.keyLayout = std::clamp(std::atoi(v.c_str()), 0, 2);
        else if (id == "set-qwertz") st.keyQwertz = v == "1";
        else if (id == "set-bpm") st.newSongBpm = std::clamp(std::atoi(v.c_str()), 20, 300);
        else if (id == "set-metro") eng.SetMetronomeVolume(float(std::atof(v.c_str())) / 100.f);
        else return; // the device and buffer wait for Apply
        refresh(false);
        SaveSession();
        return;
    }
    if (e.GetId() != Rml::EventId::Click) return;
    Rml::Element* a = t;
    while (a && !a->HasAttribute("act")) a = a->GetParentNode();
    const std::string act = a ? a->GetAttribute<Rml::String>("act", "") : "";
    if (act == "set:tint") { // the backdrop under the scheme's background color
        st.backdropTint = !st.backdropTint;
        ApplyBackdrop(doc_);
        refresh(false);
        SaveSession();
        return;
    }
    if (act == "set:keyrev") { // the PC keys' notes reversed
        st.keyReverse = !st.keyReverse;
        refresh(false);
        SaveSession();
        return;
    }
    if (act == "set:confirm") {
        st.confirmExit = !st.confirmExit;
        refresh(false);
        SaveSession();
    } else if (act == "set:devices") {
        fillDevices();
    } else if (act == "set:apply") { // restart the audio with the chosen output and buffer
        std::string device = eng.Device();
        int buffer = eng.BufferMs();
        if (auto* s = select(doc_, "set-dev")) {
            const int i = std::atoi(s->GetValue().c_str());
            if (i >= 0 && i < int(devices_.size())) device = devices_[size_t(i)];
        }
        if (auto* s = select(doc_, "set-buf")) buffer = std::clamp(std::atoi(s->GetValue().c_str()), 2, 500);
        eng.SetDeviceOptions(device, buffer);
        eng.RestartDevice();
        st.notify("AUDIO: " + eng.AudioInfo());
        refresh(true);
        SaveSession();
    }
}

} // namespace daw
