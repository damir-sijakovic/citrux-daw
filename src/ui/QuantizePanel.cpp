#include "ui/QuantizePanel.h"
#include "AppState.h"
#include "audio/Effects.h" // ParamInfo
#include "ui/PianoRollView.h"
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

// grid choices: label, beats (0 = the piano roll's snap)
const std::vector<std::pair<const char*, double>>& grids()
{
    static const std::vector<std::pair<const char*, double>> g = {
        {"Piano roll snap", 0},   {"1/1", 4},          {"1/2", 2},           {"1/4", 1},         {"1/8", .5},
        {"1/16", .25},            {"1/32", .125},      {"1/64", .0625},      {"1/6 (1/4 T)", 2.0 / 3}, {"1/12 (1/8 T)", 1.0 / 3},
        {"1/24 (1/16 T)", 1.0 / 6}, {"1/48 (1/32 T)", 1.0 / 12}, {"1/8 D", .75}, {"1/16 D", .375},
    };
    return g;
}

const std::vector<ParamInfo>& params()
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<const char*> gridNames, scaleNames;
        for (const auto& g : grids()) gridNames.push_back(g.first);
        for (const auto& s : QuantizeScales()) scaleNames.push_back(s.first);
        return std::vector<ParamInfo>{
            {"Grid", K::Choice, 0, float(gridNames.size() - 1), 5, "", gridNames},
            {"Start", K::Toggle, 0, 1, 1},
            {"Start strength", K::Linear, 0, 100, 100, "%"},
            {"Sensitivity", K::Linear, 0, 100, 100, "%"},
            {"End", K::Choice, 0, 2, 0, "", {"Keep length", "Snap end to grid", "Length = grid"}},
            {"End strength", K::Linear, 0, 100, 100, "%"},
            {"Swing", K::Linear, 0, 100, 0, "%"},
            {"Scale", K::Choice, 0, float(scaleNames.size() - 1), 0, "", scaleNames},
            {"Root", K::Choice, 0, 11, 0, "", {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}},
            {"Direction", K::Choice, 0, 2, 0, "", {"Nearest", "Up", "Down"}},
        };
    }();
    return ps;
}

const char* kTips[] = {
    "The rhythmic division notes snap to. Triplet grids (1/12, 1/24) for triplet parts",
    "Snap where notes begin",
    "How far toward the grid: 100 % = exact, less keeps some human feel",
    "Only notes this close to a grid line move (100 % = all; low = fix only the near misses)",
    "Keep the length, snap the note end to the grid, or make every note one grid step long",
    "How far the end / length moves toward its target",
    "Every second grid position later: 100 % = a full triplet shuffle",
    "Move notes into a scale (Off = keep the pitches)",
    "Root of the scale",
    "Where an off-scale note goes",
};

} // namespace

void QuantizePanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    if (Rml::Element* win = doc->GetElementById("win-quantize"))
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change, Rml::EventId::Mousescroll, Rml::EventId::Dblclick})
            win->AddEventListener(id, this);
    const auto& ps = params();
    v_.resize(ps.size());
    for (size_t i = 0; i < ps.size(); ++i) v_[i] = ps[i].def;
    std::string rml;
    for (size_t i = 0; i < ps.size(); ++i) {
        const ParamInfo& p = ps[i];
        const std::string si = std::to_string(i);
        if (i == kScale) rml += "<div class=\"fmhead\">Scale quantization</div>";
        if (i == kEnd) rml += "<div class=\"fmhead\">Note end</div>";
        if (i == kSwing) rml += "<div class=\"fmhead\">Groove</div>";
        rml += "<div class=\"fxp\" title=\"" + esc(kTips[i]) + "\"><span class=\"fxpn\" qzdef=\"" + si + "\" title=\"Double-click: default\">" +
               esc(p.name) + "</span>";
        if (p.kind == ParamInfo::Kind::Choice) {
            rml += "<select class=\"fxsel\" id=\"qzs" + si + "\" qz=\"" + si + "\">";
            for (size_t k = 0; k < p.choices.size(); ++k) rml += "<option value=\"" + std::to_string(k) + "\">" + esc(p.choices[k]) + "</option>";
            rml += "</select><div class=\"grow\"/>";
        } else if (p.kind == ParamInfo::Kind::Toggle) {
            rml += "<div class=\"btn fxtog\" id=\"qzs" + si + "\" qztog=\"" + si + "\">Quantize start</div><div class=\"grow\"/>";
        } else {
            rml += "<input type=\"range\" class=\"fxs\" id=\"qzs" + si + "\" qz=\"" + si +
                   "\" min=\"0\" max=\"1\" step=\"0.001\" value=\"0\"/><div class=\"fxpv screen\" id=\"qzv" + si + "\"/>";
        }
        rml += "</div>";
    }
    if (Rml::Element* box = doc->GetElementById("qz-params")) box->SetInnerRML(rml);
    shown_.assign(ps.size(), std::string("\x01"));
    refresh(true);
}

PianoRollView* QuantizePanel::pianoRoll() const { return doc_ ? dynamic_cast<PianoRollView*>(doc_->GetElementById("pianoroll")) : nullptr; }

QuantizeSettings QuantizePanel::settings() const
{
    QuantizeSettings q;
    const double g = grids()[size_t(std::clamp(int(v_[kGrid]), 0, int(grids().size()) - 1))].second;
    q.grid = g > 0 ? g : State().pianoSnap;
    q.start = v_[kStart] >= .5f;
    q.startStrength = v_[kStartStrength] / 100.f;
    q.sensitivity = v_[kSensitivity] / 100.f;
    q.end = QuantizeSettings::End(int(v_[kEnd]));
    q.endStrength = v_[kEndStrength] / 100.f;
    q.swing = v_[kSwing] / 100.f;
    q.scale = int(v_[kScale]);
    q.root = int(v_[kRoot]);
    q.dir = QuantizeSettings::Dir(int(v_[kDir]));
    return q;
}

void QuantizePanel::set(int i, float v)
{
    const ParamInfo& p = params()[size_t(i)];
    v = std::clamp(v, p.min, p.max);
    if (p.kind != ParamInfo::Kind::Linear) v = std::round(v);
    v_[size_t(i)] = v;
}

void QuantizePanel::refresh(bool sliders)
{
    const auto& ps = params();
    syncing_ = true;
    for (size_t i = 0; i < ps.size(); ++i) {
        const ParamInfo& p = ps[i];
        const std::string si = std::to_string(i), text = FormatParam(p, v_[i]);
        bool move = sliders;
        if (text != shown_[i]) {
            shown_[i] = text;
            if (p.kind == ParamInfo::Kind::Choice) {
                if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("qzs" + si))) s->SetValue(std::to_string(int(v_[i])));
            } else if (p.kind == ParamInfo::Kind::Toggle) {
                if (Rml::Element* b = doc_->GetElementById("qzs" + si)) b->SetClass("on", v_[i] >= .5f);
            } else {
                if (Rml::Element* e = doc_->GetElementById("qzv" + si)) e->SetInnerRML(esc(text));
                move = true;
            }
        }
        if (move && p.kind == ParamInfo::Kind::Linear)
            if (auto* in = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("qzs" + si))) {
                char b[32];
                std::snprintf(b, sizeof b, "%.4f", ParamToNorm(p, v_[i]));
                if (in->GetValue() != b) in->SetValue(b);
            }
    }
    syncing_ = false;
}

void QuantizePanel::Update()
{
    // what Apply works on
    std::string info = "no pattern";
    if (PianoRollView* pr = pianoRoll()) {
        const int n = pr->TargetCount();
        char b[96];
        std::snprintf(b, sizeof b, "%d %s", n, pr->HasSelection() ? (n == 1 ? "selected note" : "selected notes") : (n == 1 ? "note (all)" : "notes (all)"));
        info = b;
    }
    if (info != info_) {
        info_ = info;
        if (Rml::Element* e = doc_->GetElementById("qz-info")) e->SetInnerRML(esc(info));
    }
    if (PianoRollView* pr = pianoRoll())
        if (Rml::Element* u = doc_->GetElementById("qz-undo")) u->SetClass("dis", !pr->CanUndoQuantize());
}

void QuantizePanel::ProcessEvent(Rml::Event& e)
{
    Rml::Element* t = e.GetTargetElement();
    auto up = [&](const char* attr) { Rml::Element* x = t; while (x && !x->HasAttribute(attr)) x = x->GetParentNode(); return x; };
    switch (e.GetId()) {
    case Rml::EventId::Change:
        if (!syncing_ && t->HasAttribute("qz")) {
            const int i = t->GetAttribute<int>("qz", -1);
            if (i < 0 || i >= kCount) return;
            const ParamInfo& p = params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refresh(false);
        }
        break;
    case Rml::EventId::Dblclick:
        if (Rml::Element* d = up("qzdef")) {
            const int i = d->GetAttribute<int>("qzdef", -1);
            if (i >= 0 && i < kCount) { set(i, params()[size_t(i)].def); refresh(true); }
        }
        break;
    case Rml::EventId::Mousescroll:
        if (Rml::Element* s = up("qz")) {
            const int i = s->GetAttribute<int>("qz", -1);
            if (i < 0 || i >= kCount) return;
            const ParamInfo& p = params()[size_t(i)];
            const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
            if (p.kind == ParamInfo::Kind::Choice) set(i, v_[size_t(i)] + float(dir));
            else set(i, ParamFromNorm(p, ParamToNorm(p, v_[size_t(i)]) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
            refresh(true);
            e.StopPropagation();
        }
        break;
    case Rml::EventId::Click:
        if (Rml::Element* g = up("qztog")) {
            const int i = g->GetAttribute<int>("qztog", -1);
            if (i >= 0 && i < kCount) { set(i, v_[size_t(i)] >= .5f ? 0.f : 1.f); refresh(true); }
        } else if (Rml::Element* a = up("act")) {
            const std::string act = a->GetAttribute<Rml::String>("act", "");
            PianoRollView* pr = pianoRoll();
            if (!pr) { State().notify("OPEN THE PIANO ROLL FIRST"); return; }
            if (act == "qz:apply") {
                const int n = pr->Quantize(settings());
                State().notify("QUANTIZED " + std::to_string(n) + (n == 1 ? " NOTE" : " NOTES"));
            } else if (act == "qz:undo") {
                if (pr->UndoQuantize()) State().notify("QUANTIZE UNDONE");
            } else if (act == "qz:reset") {
                for (int i = 0; i < kCount; ++i) set(i, params()[size_t(i)].def);
                refresh(true);
            }
        }
        break;
    default: break;
    }
}

} // namespace daw
