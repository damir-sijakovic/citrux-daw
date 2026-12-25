#include "ui/GroovePanel.h"
#include "AppState.h"
#include "Groove.h"
#include "Presets.h"
#include "audio/Effects.h" // ParamInfo
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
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
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

const std::vector<ParamInfo>& params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<const char*> bases;
        for (const auto& b : GroovePanel::Bases()) bases.push_back(b.first);
        return std::vector<ParamInfo>{
            {"Base", K::Choice, 0, float(bases.size() - 1), 3, "", bases},
            {"Quantize", K::Linear, 0, 100, 0, "%"},
            {"Timing", K::Linear, 0, 100, 100, "%"},
            {"Random", K::Linear, 0, 100, 0, "%"},
            {"Velocity", K::Linear, 0, 100, 100, "%"},
            {"Global amount", K::Linear, 0, 130, 100, "%"},
        };
    }();
    return ps;
}

const char* kTips[] = {
    "The grid the groove's steps sit on: a swing 16 played as 1/8 swings the eighths",
    "The notes first pulled to the grid (100 % = exact), then the groove moves them",
    "How much of the groove's timing (its pushes and drags)",
    "Random timing, up to a quarter step, different on every loop",
    "How much of the groove's accents (its velocities)",
    "Every pattern's groove at once (the song's): 0 % = all as written, up to 130 % = exaggerated",
};

Pattern* pattern() { return State().pattern(); }

} // namespace

const std::vector<std::pair<const char*, double>>& GroovePanel::Bases()
{
    static const std::vector<std::pair<const char*, double>> b = {
        {"1/4", 1}, {"1/8", .5}, {"1/8 T", 1.0 / 3}, {"1/16", .25}, {"1/16 T", 1.0 / 6}, {"1/32", .125}};
    return b;
}

void GroovePanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    if (Rml::Element* win = doc->GetElementById("win-groove"))
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change, Rml::EventId::Mousescroll, Rml::EventId::Dblclick})
            win->AddEventListener(id, this);
    const auto& ps = params();
    std::string rml = "<div class=\"fxp\" title=\"The groove this pattern plays with (resources/presets/groove; drag one from the browser onto the piano roll)\">"
                      "<span class=\"fxpn\">Groove</span><select class=\"fxsel\" id=\"gr-sel\"></select><div class=\"grow\"/></div>";
    for (size_t i = 0; i < ps.size(); ++i) {
        const ParamInfo& p = ps[i];
        const std::string si = std::to_string(i);
        if (i == kAmount) rml += "<div class=\"fmhead\">Song</div>";
        rml += "<div class=\"fxp\" title=\"" + esc(kTips[i]) + "\"><span class=\"fxpn\" grdef=\"" + si + "\" title=\"Double-click: default\">" +
               esc(p.name) + "</span>";
        if (p.kind == ParamInfo::Kind::Choice) {
            rml += "<select class=\"fxsel\" id=\"grs" + si + "\" gr=\"" + si + "\">";
            for (size_t k = 0; k < p.choices.size(); ++k) rml += "<option value=\"" + std::to_string(k) + "\">" + esc(p.choices[k]) + "</option>";
            rml += "</select><div class=\"grow\"/>";
        } else {
            rml += "<input type=\"range\" class=\"fxs\" id=\"grs" + si + "\" gr=\"" + si +
                   "\" min=\"0\" max=\"1\" step=\"0.001\" value=\"0\"/><div class=\"fxpv screen\" id=\"grv" + si + "\"/>";
        }
        rml += "</div>";
    }
    if (Rml::Element* box = doc->GetElementById("gr-params")) box->SetInnerRML(rml);
    shown_.assign(ps.size(), std::string("\x01"));
    refresh(true);
}

float GroovePanel::get(int i) const
{
    const Pattern* p = pattern();
    const Groove g = p && p->groove.on() ? p->groove : Groove{};
    switch (i) {
    case kBase: {
        int best = kBase;
        for (int k = 0; k < int(Bases().size()); ++k)
            if (std::fabs(Bases()[size_t(k)].second - g.base) < std::fabs(Bases()[size_t(best)].second - g.base)) best = k;
        return float(best);
    }
    case kQuantize: return g.quantize * 100;
    case kTiming: return g.amountTiming * 100;
    case kRandom: return g.random * 100;
    case kVelocity: return g.amountVelocity * 100;
    default: return float(State().song.grooveAmount * 100);
    }
}

void GroovePanel::set(int i, float v)
{
    const ParamInfo& pi = params()[size_t(i)];
    v = std::clamp(v, pi.min, pi.max);
    if (pi.kind != ParamInfo::Kind::Linear) v = std::round(v);
    AppState& st = State();
    if (i == kAmount) { st.song.grooveAmount = v / 100; st.touch(); return; }
    Pattern* p = pattern();
    if (!p || !p->groove.on()) { st.notify("PICK A GROOVE FIRST"); return; }
    Groove& g = p->groove;
    switch (i) {
    case kBase: g.base = Bases()[size_t(v)].second; break;
    case kQuantize: g.quantize = v / 100; break;
    case kTiming: g.amountTiming = v / 100; break;
    case kRandom: g.random = v / 100; break;
    case kVelocity: g.amountVelocity = v / 100; break;
    default: break;
    }
    st.touch();
}

void GroovePanel::refresh(bool sliders)
{
    const auto& ps = params();
    syncing_ = true;
    for (size_t i = 0; i < ps.size(); ++i) {
        const ParamInfo& p = ps[i];
        const float v = get(int(i));
        const std::string si = std::to_string(i), text = FormatParam(p, v);
        bool move = sliders;
        if (text != shown_[i]) {
            shown_[i] = text;
            if (p.kind == ParamInfo::Kind::Choice) {
                if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("grs" + si))) s->SetValue(std::to_string(int(v)));
            } else {
                if (Rml::Element* e = doc_->GetElementById("grv" + si)) e->SetInnerRML(esc(text));
                move = true;
            }
        }
        if (move && p.kind == ParamInfo::Kind::Linear)
            if (auto* in = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("grs" + si))) {
                char b[32];
                std::snprintf(b, sizeof b, "%.4f", ParamToNorm(p, v));
                if (in->GetValue() != b) in->SetValue(b);
            }
    }
    syncing_ = false;
}

void GroovePanel::Update()
{
    AppState& st = State();
    const Pattern* p = pattern();
    // the groove list (the files change when one is saved) and the pattern's groove in it
    const std::string cur = p && p->groove.on() ? p->groove.name : "";
    const std::string sig = std::to_string(st.presetRevision) + "|" + std::to_string(st.currentPattern) + "|" + cur;
    if (sig != listSig_) {
        listSig_ = sig;
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("gr-sel"))) {
            syncing_ = true;
            sel->RemoveAll();
            sel->Add("None", "");
            bool found = cur.empty();
            for (const GrooveFile& f : GrooveFiles()) {
                sel->Add(esc(f.name), esc(f.path));
                if (f.name == cur && !found) { sel->SetValue(esc(f.path)); found = true; }
            }
            if (!found) { sel->Add(esc(cur) + " (in the song)", "*"); sel->SetValue("*"); } // a groove with no file (extracted, or from another computer)
            if (cur.empty()) sel->SetValue("");
            syncing_ = false;
        }
    }
    refresh(false);
    std::string info = "no pattern";
    if (p) {
        info = p->name + ": ";
        if (p->groove.on()) {
            char b[96];
            std::snprintf(b, sizeof b, "%zu steps of %s", p->groove.timing.size(), FormatParam(params()[kBase], get(kBase)).c_str());
            info += b;
        } else info += "no groove (as written)";
    }
    if (info != info_) {
        info_ = info;
        if (Rml::Element* e = doc_->GetElementById("gr-info")) e->SetInnerRML(esc(info));
    }
    if (Rml::Element* c = doc_->GetElementById("gr-commit")) c->SetClass("dis", !(p && p->groove.on()));
}

void GroovePanel::ProcessEvent(Rml::Event& e)
{
    Rml::Element* t = e.GetTargetElement();
    auto up = [&](const char* attr) { Rml::Element* x = t; while (x && !x->HasAttribute(attr)) x = x->GetParentNode(); return x; };
    AppState& st = State();
    switch (e.GetId()) {
    case Rml::EventId::Change:
        if (syncing_) break;
        if (t->GetId() == "gr-sel") {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            Pattern* p = pattern();
            if (v == "*" || !p) break;
            std::string err;
            if (!AssignGroove(*p, v, err)) st.notify(err);
            else st.notify(p->groove.on() ? "GROOVE " + p->groove.name : "NO GROOVE");
        } else if (t->HasAttribute("gr")) {
            const int i = t->GetAttribute<int>("gr", -1);
            if (i < 0 || i >= kCount) return;
            const ParamInfo& p = params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refresh(false);
        }
        break;
    case Rml::EventId::Dblclick:
        if (Rml::Element* d = up("grdef")) {
            const int i = d->GetAttribute<int>("grdef", -1);
            if (i >= 0 && i < kCount) { set(i, params()[size_t(i)].def); refresh(true); }
        }
        break;
    case Rml::EventId::Mousescroll:
        if (Rml::Element* s = up("gr")) {
            const int i = s->GetAttribute<int>("gr", -1);
            if (i < 0 || i >= kCount) return;
            const ParamInfo& p = params()[size_t(i)];
            const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
            if (p.kind == ParamInfo::Kind::Choice) set(i, get(i) + float(dir));
            else set(i, ParamFromNorm(p, ParamToNorm(p, get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
            refresh(true);
            e.StopPropagation();
        }
        break;
    case Rml::EventId::Click:
        if (Rml::Element* a = up("act")) {
            const std::string act = a->GetAttribute<Rml::String>("act", "");
            if (act == "gr:reset") {
                for (int i = kQuantize; i <= kVelocity; ++i) set(i, params()[size_t(i)].def);
                refresh(true);
            } else if (act == "gr:midi") { st.presetDialog = "groovemidi"; st.presetDir = PresetRoot() + "/midi"; }
            // gr:extract / gr:commit: the window manager (the piano roll's undo)
        }
        break;
    default: break;
    }
}

} // namespace daw
