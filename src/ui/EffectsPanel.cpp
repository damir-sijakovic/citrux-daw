#include "ui/EffectsPanel.h"
#include "audio/NotepadFx.h"
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>
#include "AppState.h"
#include "Presets.h"
#include "Automation.h"
#include "ui/FxView.h"
#include "ui/PlayerView.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cstdio>
#include <cstdlib>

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
std::string normStr(float n)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.4f", n);
    return b;
}
} // namespace

void EffectsPanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    std::fill(std::begin(sel_), std::end(sel_), -1);
    if (Rml::Element* win = doc->GetElementById("win-effects"))
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change, Rml::EventId::Mousescroll, Rml::EventId::Dblclick, Rml::EventId::Mousedown})
            win->AddEventListener(id, this);
    renderAvailable();
}

int& EffectsPanel::sel() { return sel_[State().fxTarget()]; }

Effect* EffectsPanel::selected() const { return Audio().Fx(State().fxTarget(), sel_[State().fxTarget()]); }

void EffectsPanel::Update()
{
    Engine& eng = Audio();
    const int ch = State().fxTarget();
    int& s = sel();
    if (eng.FxCount(ch) == 0) s = -1;
    else s = std::clamp(s, 0, eng.FxCount(ch) - 1);
    if (rerender_) { rerender_ = false; renderOptions(); } // asked for from inside an event (its select must not go mid-event)

    // preset files: save the selected effect, or load one (on the selected effect when it is that
    // type, else as a new effect after it); from the Load / Save buttons or dropped from the browser
    AppState& st = State();
    if (st.fileKind == "fxload" || st.fileKind == "fxsave") {
        const std::string kind = st.fileKind, path = st.filePath, name = std::filesystem::path(path).stem().string();
        st.fileKind.clear();
        std::string err;
        if (kind == "fxsave") {
            if (Effect* fx = selected(); fx && SaveEffectPreset(*fx, path, err)) { ++st.presetRevision; st.notify("SAVED " + name); }
            else if (fx) st.notify(err);
        } else if (const std::string type = EffectPresetType(path, err); type.empty()) st.notify(err);
        else {
            Effect* fx = selected();
            if (!fx || fx->TypeId() != type) {
                fx = eng.AddFx(ch, type, s < 0 ? -1 : s + 1);
                if (!fx) st.notify("THIS EFFECT CAN NOT GO HERE");
                for (int i = 0; fx && i < eng.FxCount(ch); ++i)
                    if (eng.Fx(ch, i) == fx) s = i;
            }
            if (fx && ApplyEffectPreset(*fx, path, err)) {
                st.notify("LOADED " + name);
                st.openEffects = true;
                shownVals_.assign(shownVals_.size(), std::string("\x01"));
                shownPreset_ = -2;
                refreshValues(true);
            } else if (fx) st.notify(err);
        }
    }

    char title[160];
    if (ch == kMasterFx) std::snprintf(title, sizeof title, "Effects - 00 MASTER");
    else if (ch >= kBusFx) std::snprintf(title, sizeof title, "Effects - SEND BUS %d", ch - kBusFx + 1);
    else std::snprintf(title, sizeof title, "Effects - CH %02d %s", ch + 1, eng.ChannelName(ch).c_str());
    std::string sig = std::to_string(ch) + "|" + std::to_string(eng.FxRevision()) + "|" + std::to_string(s) + "|" + title;
    for (const auto& sc : eng.Sidechains()) // the Sidechain dropdowns list them (with their channel names)
        sig += "|" + std::to_string(sc.id) + "@" + std::to_string(sc.chain) + (sc.chain >= kMasterFx ? "" : eng.ChannelName(sc.chain));
    for (int c : RackChannels()) sig += "|u" + std::to_string(c) + eng.ChannelName(c); // the channel dropdowns (Vocoder carrier)
    if (sig != sig_) {
        sig_ = sig;
        if (Rml::Element* t = doc_->GetElementById("fx-title")) t->SetInnerRML(esc(title));
        renderAvailable(); // the master has no note effects
        renderChain();
        renderOptions();
    }
    // bypass LEDs follow the engine state
    for (int i = 0; i < eng.FxCount(ch); ++i)
        if (Rml::Element* led = doc_->GetElementById("fxled" + std::to_string(i))) led->SetClass("on", !eng.Fx(ch, i)->bypass);
    if (Rml::Element* b = doc_->GetElementById("fx-bypass")) b->SetClass("on", selected() && selected()->bypass);
    const std::string status = selected() ? selected()->Status() : std::string();
    if (status != status_) {
        status_ = status;
        if (Rml::Element* st = doc_->GetElementById("fx-status")) st->SetInnerRML(esc(status));
    }
    refreshValues(false);
}

void EffectsPanel::renderAvailable()
{
    Rml::Element* list = doc_->GetElementById("fx-avail");
    if (!list) return;
    const bool master = State().fxTarget() >= kMasterFx; // the master or a send bus
    std::string rml;
    for (int sec = 0; sec < 3; ++sec) { // modulators, note effects (they come before the instrument), audio effects
        if (sec < 2 && master) continue;   // the master and the send buses have no notes
        static const char* const kSec[3] = {"Modulation FX", "Note FX", "Audio FX"};
        static const char* const kIc[3] = {"ic-mod", "ic-note", "ic-fx"};
        rml += std::string("<div class=\"row cat\"><span class=\"tw\"/><span class=\"nm\">") + kSec[sec] + "</span></div>";
        for (const EffectType& t : EffectTypes()) {
            const auto probe = t.make();
            if ((probe->IsModFx() ? 0 : probe->IsNoteFx() ? 1 : 2) != sec) continue;
            rml += std::string("<div class=\"row\" fxadd=\"") + t.id + "\" title=\"" + esc(t.info) +
                   " (click to add)\"><span class=\"tw\"/><div class=\"ic " + kIc[sec] + "\"/><span class=\"nm\">" +
                   esc(t.name) + "</span></div>";
        }
    }
    list->SetInnerRML(rml);
}

void EffectsPanel::renderChain()
{
    Rml::Element* list = doc_->GetElementById("fx-chain");
    if (!list) return;
    Engine& eng = Audio();
    const int ch = State().fxTarget(), n = eng.FxCount(ch);
    std::string rml;
    const int nNote = eng.NoteFxCount(ch), nMod = eng.ModFxCount(ch);
    for (int i = 0; i < n; ++i) {
        const Effect* fx = eng.Fx(ch, i);
        const std::string si = std::to_string(i);
        if (i == 0 && nMod > 0) rml += "<div class=\"row cat\"><span class=\"tw\"/><span class=\"nm\">Modulation FX</span></div>";
        if (i == nMod && nNote > nMod) rml += "<div class=\"row cat\"><span class=\"tw\"/><span class=\"nm\">Note FX -> instrument</span></div>";
        if (i == nNote) rml += "<div class=\"row cat\"><span class=\"tw\"/><span class=\"nm\">Audio FX</span></div>";
        rml += std::string("<div class=\"row fxrow") + (i == sel() ? " sel" : "") + "\" fxsel=\"" + si + "\"><span class=\"pn\">" +
               std::to_string(i + 1) + "</span><div class=\"led fxled" + (fx->bypass ? "" : " on") + "\" id=\"fxled" + si +
               "\" fxbyp=\"" + si + "\" title=\"On / bypass\"/><span class=\"nm\">" + esc(fx->DisplayName()) + "</span></div>";
    }
    if (n == 0) rml = "<div class=\"row empty\"><span class=\"tw\"/><span class=\"nm\">add from the left</span></div>";
    list->SetInnerRML(rml);
}

void EffectsPanel::renderOptions()
{
    Rml::Element* box = doc_->GetElementById("fx-opts");
    Rml::Element* head = doc_->GetElementById("fx-opt-title");
    if (!box) return;
    shownVals_.clear();
    shownDis_.clear();
    Effect* fx = selected();
    if (head) head->SetInnerRML(fx ? esc(std::to_string(sel() + 1) + ". " + fx->DisplayName()) : "Options");
    if (!fx) {
        box->SetInnerRML("<div class=\"fxnone\">select an effect in the chain</div>");
        return;
    }
    const auto& ps = fx->Params();
    std::string rml;
    if (fx->IsModFx()) { // what it moves: the type, then the slider (the ones free of automation and other modulators)
        const int ch = State().fxTarget();
        const std::string cur = ModTargetOf(ch, sel());
        if (!cur.empty()) modType_ = ModTargetType(ch, cur);
        static const char* const kTypes[3] = {"Instrument", "Midi FX", "Effects"};
        rml += "<div class=\"fxp\"><span class=\"fxpn\">Type</span><select class=\"fxsel\" id=\"fx-modtype\">";
        for (int k = 0; k < 3; ++k) rml += "<option value=\"" + std::to_string(k) + "\">" + kTypes[k] + "</option>";
        rml += "</select><div class=\"grow\"/></div>";
        rml += "<div class=\"fxp\"><span class=\"fxpn\">Slider</span><select class=\"fxsel\" id=\"fx-modtarget\"><option value=\"\">(none)</option>";
        for (const auto& [t, label] : ModTargetsFor(ch, modType_, cur)) rml += "<option value=\"" + esc(t) + "\">" + esc(label) + "</option>";
        rml += "</select><div class=\"grow\"/></div>";
    }
    if (const char* tag = fx->ViewTag()) rml += std::string("<") + tag + " id=\"fx-view\"/>";
    if (dynamic_cast<RecorderFx*>(fx)) // the recording into another note effect, below this one
        rml += "<div class=\"fxp\"><span class=\"fxpn\">Open in</span><select class=\"fxsel\" id=\"fx-openin\"><option value=\"\">-</option>"
               "<option value=\"player\">Player</option></select><div class=\"grow\"/></div>";
    if (dynamic_cast<NotepadFx*>(fx)) rml += "<textarea id=\"fx-notepad\" class=\"fxnotepad\" rows=\"14\" wrap=\"hard\"/>"; // its text: set below
    if (!fx->Presets().empty()) { // a menu of named settings
        rml += "<div class=\"fxp\"><span class=\"fxpn\">Preset</span><select class=\"fxsel\" id=\"fx-preset\"><option value=\"\">-</option>";
        for (size_t k = 0; k < fx->Presets().size(); ++k) rml += "<option value=\"" + std::to_string(k) + "\">" + esc(fx->Presets()[k].name) + "</option>";
        rml += "</select><div class=\"grow\"/></div>";
    }
    for (size_t i = 0; i < ps.size(); ++i) {
        const ParamInfo& p = ps[i];
        if (p.kind == ParamInfo::Kind::Hidden || p.inView) continue;
        const std::string si = std::to_string(i);
        rml += "<div class=\"fxp\" id=\"fxp" + si + "\"><span class=\"fxpn\" id=\"fxn" + si + "\" fxdef=\"" + si + "\" title=\"Double-click: default. Right-click: automate\">" +
               esc(p.name) + "</span>";
        if (p.kind == ParamInfo::Kind::SidechainRef) { // live list of the Sidechain effects
            Engine& eng = Audio();
            const int cur = int(fx->Get(int(i)));
            bool found = cur == 0;
            rml += "<select class=\"fxsel fxscsel\" id=\"fxs" + si + "\" pi=\"" + si + "\"><option value=\"0\">Off</option>";
            for (const auto& sc : eng.Sidechains()) {
                char b[96];
                if (sc.chain == kMasterFx) std::snprintf(b, sizeof b, "#%d · Master", sc.id);
                else if (sc.chain >= kBusFx) std::snprintf(b, sizeof b, "#%d · Bus %d", sc.id, sc.chain - kBusFx + 1);
                else std::snprintf(b, sizeof b, "#%d · CH%02d %s", sc.id, sc.chain + 1, eng.ChannelName(sc.chain).c_str());
                rml += "<option value=\"" + std::to_string(sc.id) + "\">" + esc(b) + "</option>";
                found |= sc.id == cur;
            }
            if (!found) rml += "<option value=\"" + std::to_string(cur) + "\">#" + std::to_string(cur) + " (missing)</option>";
            rml += "</select><div class=\"grow\"/>";
        } else if (p.kind == ParamInfo::Kind::ChannelRef) { // the channels in use, by name
            Engine& eng = Audio();
            const int cur = int(fx->Get(int(i)));
            bool found = cur == 0;
            rml += "<select class=\"fxsel fxscsel\" id=\"fxs" + si + "\" pi=\"" + si + "\"><option value=\"0\">None</option>";
            for (int c : RackChannels()) {
                if (c == State().channel && !State().master && State().bus < 0) continue; // not itself
                if (fx->IsNoteFx() && eng.NoteRouteLoops(State().channel, c)) continue; // Route: never a loop
                char b[96];
                std::snprintf(b, sizeof b, "CH%02d %s", c + 1, eng.ChannelName(c).c_str());
                rml += "<option value=\"" + std::to_string(c + 1) + "\">" + esc(b) + "</option>";
                found |= c + 1 == cur;
            }
            if (!found) rml += "<option value=\"" + std::to_string(cur) + "\">CH" + std::to_string(cur) + " (not in use)</option>";
            rml += "</select><div class=\"grow\"/>";
        } else if (p.kind == ParamInfo::Kind::Choice) {
            rml += "<select class=\"fxsel\" id=\"fxs" + si + "\" pi=\"" + si + "\">";
            for (size_t k = 0; k < p.choices.size(); ++k)
                rml += "<option value=\"" + std::to_string(k) + "\">" + esc(p.choices[k]) + "</option>";
            rml += "</select><div class=\"grow\"/>";
        } else if (p.kind == ParamInfo::Kind::Toggle) {
            rml += "<div class=\"btn fxtog\" id=\"fxs" + si + "\" fxtog=\"" + si + "\">" + esc(p.name) + "</div><div class=\"grow\"/>";
        } else {
            rml += "<input type=\"range\" class=\"fxs\" id=\"fxs" + si + "\" pi=\"" + si + "\" min=\"0\" max=\"1\" step=\"0.0005\" value=\"" +
                   normStr(ParamToNorm(p, fx->Get(int(i)))) + "\"/><div class=\"fxpv screen\" id=\"fxv" + si + "\"/>";
        }
        rml += "</div>";
    }
    syncing_ = true;
    box->SetInnerRML(rml);
    if (fx->IsModFx()) { // the drop-downs show the modulator's target
        if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("fx-modtype"))) s->SetValue(std::to_string(modType_));
        if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("fx-modtarget"))) s->SetValue(ModTargetOf(State().fxTarget(), sel()));
    }
    syncing_ = false;
    if (auto* view = dynamic_cast<FxView*>(doc_->GetElementById("fx-view"))) view->SetTarget(State().fxTarget(), sel());
    if (auto* np = dynamic_cast<NotepadFx*>(fx))
        if (auto* ta = dynamic_cast<Rml::ElementFormControlTextArea*>(doc_->GetElementById("fx-notepad"))) ta->SetValue(np->Text());
    shownVals_.assign(ps.size(), std::string("\x01"));
    shownPreset_ = -2;
    shownDis_.assign(ps.size(), -1);
    refreshValues(true);
}

void EffectsPanel::refreshValues(bool sliders)
{
    Effect* fx = selected();
    if (!fx || shownVals_.size() != fx->Params().size()) return;
    const auto& ps = fx->Params();
    syncing_ = true;
    for (size_t i = 0; i < ps.size(); ++i) {
        const ParamInfo& p = ps[i];
        if (p.kind == ParamInfo::Kind::Hidden || p.inView) continue;
        const std::string si = std::to_string(i);
        const float v = fx->Get(int(i));
        const std::string text = FormatParam(p, v);
        if (text != shownVals_[i]) {
            shownVals_[i] = text;
            if (p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::SidechainRef || p.kind == ParamInfo::Kind::ChannelRef) {
                if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("fxs" + si))) s->SetValue(std::to_string(int(v)));
            } else if (p.kind == ParamInfo::Kind::Toggle) {
                if (Rml::Element* b = doc_->GetElementById("fxs" + si)) b->SetClass("on", v >= .5f);
            } else if (Rml::Element* e = doc_->GetElementById("fxv" + si)) e->SetInnerRML(esc(text));
        }
        // the slider follows every change (automation, presets...) except while the user drags it
        const bool dragging = int(i) == userParam_ && std::chrono::duration<double>(std::chrono::steady_clock::now() - userTime_).count() < .4;
        if ((sliders || !dragging) && (p.kind == ParamInfo::Kind::Linear || p.kind == ParamInfo::Kind::Log))
            if (auto* in = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("fxs" + si))) {
                const std::string want = normStr(ParamToNorm(p, v));
                if (in->GetValue() != want) in->SetValue(want);
            }
        if (Rml::Element* n = doc_->GetElementById("fxn" + si)) { // automated: the name in green; modulated: in orange
            const std::string target = "fx:" + AutoChainToken(State().fxTarget()) + ":" + std::to_string(sel() + 1) + ":" + fx->TypeId() + ":" + si;
            n->SetClass("auto", IsAutomated(target));
            n->SetClass("mod", IsModulated(target));
        }
        const int dis = p.disabledBy >= 0 && fx->Get(p.disabledBy) != 0 ? 1 : 0;
        if (dis != shownDis_[i]) {
            shownDis_[i] = dis;
            if (Rml::Element* row = doc_->GetElementById("fxp" + si)) row->SetClass("dis", dis != 0);
        }
    }
    if (!fx->Presets().empty()) { // the menu names the preset the settings equal ("-" once edited)
        const int m = fx->MatchPreset();
        if (m != shownPreset_) {
            shownPreset_ = m;
            if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("fx-preset"))) s->SetValue(m < 0 ? "" : std::to_string(m));
        }
    }
    syncing_ = false;
}

void EffectsPanel::setParam(int i, float v, bool moveSlider)
{
    Effect* fx = selected();
    if (!fx) return;
    fx->Set(i, v);
    refreshValues(moveSlider);
}

void EffectsPanel::ProcessEvent(Rml::Event& e)
{
    Engine& eng = Audio();
    const int ch = State().fxTarget();
    Rml::Element* t = e.GetTargetElement();
    auto attrUp = [&](const char* name) {
        Rml::Element* a = t;
        while (a && !a->HasAttribute(name)) a = a->GetParentNode();
        return a;
    };

    switch (e.GetId()) {
    case Rml::EventId::Mousedown: // right-click a parameter's name: automate it
        if (e.GetParameter<int>("button", 0) == 1)
            if (Rml::Element* d = attrUp("fxdef"); d && selected()) {
                Effect* fx = selected();
                const std::string target = "fx:" + AutoChainToken(ch) + ":" + std::to_string(sel() + 1) + ":" + fx->TypeId() + ":" +
                                           std::to_string(d->GetAttribute<int>("fxdef", 0));
                if (AddAutomationLane(target)) { State().openAutomation = true; State().notify("AUTOMATION: " + DescribeAutoTarget(target).label); }
            }
        break;
    case Rml::EventId::Change: {
        if (!syncing_ && t->GetId() == "fx-notepad") { // the Notepad's text, as it is typed
            if (auto* np = dynamic_cast<NotepadFx*>(selected())) {
                const std::string v = e.GetParameter<Rml::String>("value", "");
                if (v != np->Text()) { np->SetText(v); State().touch(); }
            }
            return;
        }
        if (!syncing_ && t->GetId() == "fx-openin") { // Recorder > Open in: a new Player right below it, with the recording
            const std::string v = e.GetParameter<Rml::String>("value", "");
            auto* rec = dynamic_cast<RecorderFx*>(selected());
            if (!rec || v != "player") return;
            const auto ev = rec->Recorded();
            if (ev.empty()) { State().notify("NOTHING RECORDED"); rerender_ = true; return; }
            const double q = rec->QuantizeBeats();
            if (auto* pl = dynamic_cast<PlayerFx*>(eng.AddFx(ch, "player", sel() + 1))) {
                const int n = RecordingToPlayer(*pl, ev, q);
                for (int i = 0; i < eng.FxCount(ch); ++i)
                    if (eng.Fx(ch, i) == pl) sel() = i;
                State().touch();
                State().notify(std::to_string(n) + " NOTES INTO A PLAYER");
            } else State().notify("NO ROOM FOR ANOTHER EFFECT");
            rerender_ = true; // (the Player's options, next frame)
            return;
        }
        if (!syncing_ && t->GetId() == "fx-preset") {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            if (Effect* fx = selected(); fx && !v.empty()) { fx->ApplyPreset(size_t(std::atoi(v.c_str()))); refreshValues(true); }
            return;
        }
        if (!syncing_ && (t->GetId() == "fx-modtype" || t->GetId() == "fx-modtarget")) { // a modulator's target
            const std::string v = e.GetParameter<Rml::String>("value", "");
            if (t->GetId() == "fx-modtype") {
                modType_ = std::clamp(std::atoi(v.c_str()), 0, 2);
                SetModTarget(ch, sel(), ""); // another type: no slider yet (the old one gets its value back)
            } else {
                SetModTarget(ch, sel(), v);
                if (!v.empty()) State().notify("MODULATES: " + DescribeAutoTarget(v).label);
            }
            rerender_ = true; // next frame: rebuilding now would delete the select whose event this is
            return;
        }
        if (syncing_ || !t->HasAttribute("pi")) return;
        Effect* fx = selected();
        const int i = t->GetAttribute<int>("pi", -1);
        if (!fx || i < 0 || i >= int(fx->Params().size())) return;
        const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
        const ParamInfo& p = fx->Params()[size_t(i)];
        const bool direct = p.kind == ParamInfo::Kind::Choice || p.kind == ParamInfo::Kind::SidechainRef || p.kind == ParamInfo::Kind::ChannelRef;
        userParam_ = i; // the user moves this one: leave its slider alone for a moment
        userTime_ = std::chrono::steady_clock::now();
        setParam(i, direct ? raw : ParamFromNorm(p, raw), false);
        break;
    }
    case Rml::EventId::Mousescroll: {
        Rml::Element* s = attrUp("pi");
        Effect* fx = selected();
        if (!s || !fx) return;
        const int i = s->GetAttribute<int>("pi", -1);
        if (i < 0 || i >= int(fx->Params().size())) return;
        const ParamInfo& p = fx->Params()[size_t(i)];
        const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
        if (p.kind == ParamInfo::Kind::SidechainRef || p.kind == ParamInfo::Kind::ChannelRef) break; // IDs / channels: not a range to scroll through
        if (p.kind == ParamInfo::Kind::Choice) setParam(i, fx->Get(i) + dir, false);
        else {
            const float step = e.GetParameter<int>("shift_key", 0) ? .002f : .01f;
            setParam(i, ParamFromNorm(p, ParamToNorm(p, fx->Get(i)) + dir * step), true);
        }
        e.StopPropagation();
        break;
    }
    case Rml::EventId::Dblclick:
        if (Rml::Element* d = attrUp("fxdef")) {
            Effect* fx = selected();
            const int i = d->GetAttribute<int>("fxdef", -1);
            if (fx && i >= 0 && i < int(fx->Params().size())) setParam(i, fx->Params()[size_t(i)].def, true);
        }
        break;
    case Rml::EventId::Click: {
        if (Rml::Element* a = attrUp("fxadd")) {
            const int at = sel() < 0 ? -1 : sel() + 1;
            if (Effect* added = eng.AddFx(ch, a->GetAttribute<Rml::String>("fxadd", ""), at)) { // the engine picks its section
                for (int i = 0; i < eng.FxCount(ch); ++i)
                    if (eng.Fx(ch, i) == added) sel() = i;
            }
            else State().notify("NOTE EFFECTS GO ON CHANNELS, NOT THE MASTER");
        } else if (Rml::Element* b = attrUp("fxbyp")) {
            if (Effect* fx = eng.Fx(ch, b->GetAttribute<int>("fxbyp", -1))) fx->bypass = !fx->bypass;
        } else if (Rml::Element* s = attrUp("fxsel")) {
            sel() = s->GetAttribute<int>("fxsel", -1);
        } else if (Rml::Element* g = attrUp("fxtog")) {
            if (Effect* fx = selected()) {
                const int i = g->GetAttribute<int>("fxtog", -1);
                setParam(i, fx->Get(i) >= .5f ? 0.f : 1.f, false);
            }
        } else if (Rml::Element* c = attrUp("fxcmd")) {
            const std::string cmd = c->GetAttribute<Rml::String>("fxcmd", "");
            Effect* fx = selected();
            if (!fx) return;
            if (cmd == "up" && sel() > 0) { if (eng.MoveFx(ch, sel(), -1)) --sel(); }
            else if (cmd == "down" && sel() + 1 < eng.FxCount(ch)) { if (eng.MoveFx(ch, sel(), 1)) ++sel(); }
            else if (cmd == "bypass") fx->bypass = !fx->bypass;
            else if (cmd == "remove") {
                SetModTarget(ch, sel(), ""); // a modulator: its slider back where it was
                eng.RemoveFx(ch, sel());
            }
            else if (cmd == "reset") { fx->ResetParams(); refreshValues(true); }
            else if (cmd == "load" || cmd == "save") {
                State().presetDialog = cmd == "load" ? "fxload" : "fxsave";
                State().presetDir = EffectPresetDir(*fx);
            }
        }
        break;
    }
    default: break;
    }
}

} // namespace daw
