#include "ui/RackPanel.h"
#include "AppState.h"
#include "Locale.h"
#include "audio/Engine.h"
#include "ui/Dialog.h"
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
bool isWav(const std::filesystem::path& p)
{
    std::string e = p.extension().string();
    for (char& c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
    return e == ".wav" || e == ".flac" || e == ".ogg";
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
               "<div class=\"cname screen\" id=\"cname" + i + "\" act=\"chsel:" + i + "\" title=\"Click: select. Double-click: Instrument window\">-</div>"
               "<div class=\"arrows\"><div class=\"abtn\" act=\"prog-:" + i + "\">▲</div><div class=\"abtn\" act=\"prog+:" + i + "\">▼</div></div>"
               "<div class=\"cbp screen\" id=\"cbp" + i + "\">-</div>"
               "<div class=\"cvol screen\" id=\"cvol" + i + "\">-</div>"
               "<div class=\"btn sq m\" id=\"cmute" + i + "\" act=\"mute:" + i + "\" title=\"Mute\">M</div>"
               "<div class=\"btn sq s\" id=\"csolo" + i + "\" act=\"solo:" + i + "\" title=\"Solo\">S</div>"
               "<div class=\"btn sq cdel\" id=\"cdel" + i + "\" act=\"chdel:" + i + "\" title=\"Remove the channel (click twice)\">×</div>"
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
        r.del = doc->GetElementById("cdel" + i);
    }
    Rml::Element* win = doc->GetElementById("win-channels");
    for (auto id : {Rml::EventId::Click, Rml::EventId::Change, Rml::EventId::Dblclick, Rml::EventId::Mousedown}) win->AddEventListener(id, this);
}

void RackPanel::CloseMenu()
{
    if (Rml::Element* m = doc_ ? doc_->GetElementById("rackmenu") : nullptr) m->SetClass("open", false);
    menuCh_ = -1;
}

void RackPanel::Update(double dt)
{
    Engine& eng = Audio();
    const AppState& st = State();
    if (resetAdd_) {
        resetAdd_ = false;
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("rack-add"))) sel->SetSelection(0);
    }

    char b[32];
    for (int c = 0; c < kChannels; ++c) {
        Row& r = rows_[c];
        const bool used = st.used[size_t(c)] && !IsClipChannel(c); // Audio Clips: the Audio Clips window
        if (used != r.shown) { r.shown = used; r.el->SetProperty("display", used ? "flex" : "none"); }
        if (!used) continue;
        const int bank = eng.ChannelBank(c), prog = eng.ChannelProgram(c);
        const bool smp = eng.IsSampler(c);
        const std::string name = eng.ChannelName(c);
        if (name != r.name_) { r.name_ = name; r.name->SetInnerRML(esc(name)); }
        r.name->SetClass("smp", smp);
        r.name->SetClass("drum", bank == 128 && !smp);
        if (smp) std::snprintf(b, sizeof b, IsClipChannel(c) ? "AUDIO" : "SAMPLE");
        else if (eng.IsDexed(c)) std::snprintf(b, sizeof b, "FM");
        else if (eng.IsHexSynth(c)) std::snprintf(b, sizeof b, "HEXWAVE");
        else if (eng.IsWavetable(c)) std::snprintf(b, sizeof b, "WAVETBL");
        else if (eng.IsMono(c)) std::snprintf(b, sizeof b, "MONO");
        else if (eng.IsDrumSynth(c)) std::snprintf(b, sizeof b, "DRUMS");
        else if (eng.IsString(c)) std::snprintf(b, sizeof b, "STRING");
        else if (eng.IsAcid(c)) std::snprintf(b, sizeof b, "ACID");
        else if (eng.IsOldtimer(c)) std::snprintf(b, sizeof b, "OLDTIMER");
        else if (eng.IsNoiseGen(c)) std::snprintf(b, sizeof b, "NOISE");
        else if (eng.IsChip(c)) std::snprintf(b, sizeof b, "CHIP");
        else if (eng.IsDrumSampler(c)) std::snprintf(b, sizeof b, "DRUMSMP");
        else if (eng.IsVocal(c)) std::snprintf(b, sizeof b, "VOCAL");
        else if (eng.IsGranular(c)) std::snprintf(b, sizeof b, "GRANULAR");
        else if (eng.IsAdditive(c)) std::snprintf(b, sizeof b, "ADDITIVE");
        else if (eng.IsSpectral(c)) std::snprintf(b, sizeof b, "SPECTRAL");
        else if (eng.IsGuitar(c)) std::snprintf(b, sizeof b, "GUITAR");
        else if (eng.IsPad(c)) std::snprintf(b, sizeof b, "PAD");
        else if (eng.IsOne(c)) std::snprintf(b, sizeof b, "ONE");
        else if (eng.IsWt2(c)) std::snprintf(b, sizeof b, "WAVETBL2");
        else if (eng.IsSquee(c)) std::snprintf(b, sizeof b, "SQUEE");
        else if (eng.IsEmptyChannel(c)) std::snprintf(b, sizeof b, "EMPTY");
        else if (eng.IsSlicer(c)) std::snprintf(b, sizeof b, "SLICER");
        else std::snprintf(b, sizeof b, "%03d:%03d", bank, prog);
        if (r.bp_ != b) { r.bp_ = b; r.bp->SetInnerRML(b); }
        const float db = GainToDb(eng.strip[c].gain.load());
        if (db < -90) std::snprintf(b, sizeof b, "-inf");
        else std::snprintf(b, sizeof b, "%+.1f", std::fabs(db) < .05f ? 0.f : db);
        if (r.vol_ != b) { r.vol_ = b; r.vol->SetInnerRML(b); }
        r.el->SetClass("sel", c == st.channel && !st.master);
        r.mute->SetClass("on", eng.strip[c].mute.load());
        r.solo->SetClass("on", eng.strip[c].solo.load());
        const unsigned n = eng.NoteCounter(c);
        if (n != r.notes) { r.notes = n; r.flash = .12; }
        else r.flash -= dt;
        r.led->SetClass("on", r.flash > 0);
    }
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
    if (eng.IsSynth(ch)) return;
    const auto& ps = eng.Presets(ch);
    if (ps.empty()) return;
    const int bank = eng.ChannelBank(ch), prog = eng.ChannelProgram(ch);
    int idx = 0;
    for (size_t i = 0; i < ps.size(); ++i)
        if (ps[i].bank == bank && ps[i].program == prog) { idx = int(i); break; }
    idx = (idx + delta + int(ps.size())) % int(ps.size());
    eng.SetProgram(ch, ps[idx].bank, ps[idx].program);
}

void RackPanel::ProcessEvent(Rml::Event& e)
{
    Rml::Element* t = e.GetTargetElement();
    if (e.GetId() == Rml::EventId::Change) {
        if (t->GetId() == "rack-add") {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            if (v == "sf" || v == "sample" || v == "hexwave" || v == "fm" || v == "wavetable" || v == "mono" || v == "slicer" || v == "clip" || v == "drums" || v == "string" || v == "acid" || v == "oldtimer" || v == "noise" || v == "empty" || v == "chip" || v == "dsamp" || v == "vocal" || v == "granular" || v == "additive" || v == "spectral" || v == "guitar" || v == "padsynth" || v == "onesynth" || v == "wavetable2" || v == "squee") {
                AddInstrument(v == "sample" ? Instrument::Sample : v == "hexwave" ? Instrument::HexWave : v == "fm" ? Instrument::Dexed
                              : v == "wavetable" ? Instrument::Wavetable : v == "mono" ? Instrument::Mono
                              : v == "slicer" ? Instrument::Slicer : v == "clip" ? Instrument::PlaylistSample : v == "drums" ? Instrument::Drums : v == "string" ? Instrument::String : v == "acid" ? Instrument::Acid : v == "oldtimer" ? Instrument::Oldtimer : v == "noise" ? Instrument::NoiseGen : v == "empty" ? Instrument::Empty : v == "chip" ? Instrument::Chip : v == "dsamp" ? Instrument::DrumSampler : v == "vocal" ? Instrument::Vocal : v == "granular" ? Instrument::Granular : v == "additive" ? Instrument::Additive : v == "spectral" ? Instrument::Spectral : v == "guitar" ? Instrument::Guitar : v == "padsynth" ? Instrument::Pad : v == "onesynth" ? Instrument::One : v == "wavetable2" ? Instrument::Wavetable2 : v == "squee" ? Instrument::Squee : Instrument::SoundFont);
                resetAdd_ = true; // back to the "Add instrument..." label next frame (not from inside its own change event)
            }
        }
        return;
    }
    Rml::Element* a = t;
    while (a && !a->HasAttribute("act")) a = a->GetParentNode();
    if (e.GetId() == Rml::EventId::Mousedown) {
        // right-click a channel's row: the "Replace instrument" menu at the mouse
        if (e.GetParameter<int>("button", 0) != 1) return;
        Rml::Element* row = t;
        while (row && row->GetId().rfind("crow", 0) != 0) row = row->GetParentNode();
        Rml::Element* menu = doc_->GetElementById("rackmenu");
        Rml::Element* win = doc_->GetElementById("win-channels");
        if (!row || !menu || !win) return;
        menuCh_ = std::atoi(row->GetId().c_str() + 4);
        if (!ChannelUsed(menuCh_)) { menuCh_ = -1; return; }
        char title[96];
        std::snprintf(title, sizeof title, "Replace %02d %s", menuCh_ + 1, Audio().ChannelName(menuCh_).c_str());
        if (Rml::Element* h = doc_->GetElementById("rackmenu-title")) h->SetInnerRML(title);
        const Rml::Vector2f o = win->GetAbsoluteOffset(Rml::BoxArea::Border);
        const float mx = e.GetParameter<float>("mouse_x", 0.f) - o.x, my = e.GetParameter<float>("mouse_y", 0.f) - o.y;
        menu->SetProperty("left", std::to_string(int(mx)) + "px");
        menu->SetProperty("top", std::to_string(int(my)) + "px");
        menu->SetClass("open", true);
        e.StopPropagation();
        return;
    }
    if (!a) { CloseMenu(); return; }
    const std::string act = a->GetAttribute<Rml::String>("act", "");
    const size_t colon = act.find(':');
    const std::string verb = act.substr(0, colon);
    if (verb == "rackrep" && e.GetId() == Rml::EventId::Click) { // a menu choice: ask first
        const int ch = menuCh_;
        CloseMenu();
        if (ch < 0 || !ChannelUsed(ch)) return;
        const std::string v = act.substr(colon + 1);
        const Instrument kind = v == "sample" ? Instrument::Sample : v == "hexwave" ? Instrument::HexWave : v == "fm" ? Instrument::Dexed
                                : v == "wavetable" ? Instrument::Wavetable : v == "mono" ? Instrument::Mono
                                : v == "slicer" ? Instrument::Slicer : v == "clip" ? Instrument::PlaylistSample : v == "drums" ? Instrument::Drums : v == "string" ? Instrument::String : v == "acid" ? Instrument::Acid : v == "oldtimer" ? Instrument::Oldtimer : v == "noise" ? Instrument::NoiseGen : v == "empty" ? Instrument::Empty : v == "chip" ? Instrument::Chip : v == "dsamp" ? Instrument::DrumSampler : v == "vocal" ? Instrument::Vocal : v == "granular" ? Instrument::Granular : v == "additive" ? Instrument::Additive : v == "spectral" ? Instrument::Spectral : v == "guitar" ? Instrument::Guitar : v == "padsynth" ? Instrument::Pad : v == "onesynth" ? Instrument::One : v == "wavetable2" ? Instrument::Wavetable2 : v == "squee" ? Instrument::Squee : Instrument::SoundFont;
        const std::string newName = a->GetInnerRML();
        char text[256];
        std::snprintf(text, sizeof text, "Do you want to replace the instrument of channel %02d (%s) with %s?\nIts patterns, mixer settings and effects stay.",
                      ch + 1, Audio().ChannelName(ch).c_str(), newName.c_str());
        Dialog().Ask("Replace instrument", text,
                     {{"Replace", [ch, kind] { ReplaceInstrument(ch, kind); }, DialogButton::Danger, true}, {"Cancel", nullptr, DialogButton::Cancel}});
        return;
    }
    CloseMenu();
    const int ch = colon == std::string::npos ? -1 : std::atoi(act.c_str() + colon + 1);
    Engine& eng = Audio();
    AppState& st = State();
    if (ch < 0 || ch >= kChannels) return;
    if (e.GetId() == Rml::EventId::Dblclick) {
        if (verb == "chsel") { st.selectChannel(ch); st.openInstrument = true; }
        return;
    }
    if (verb == "chsel") st.selectChannel(ch);
    else if (verb == "prog+") StepProgram(ch, 1);
    else if (verb == "prog-") StepProgram(ch, -1);
    else if (verb == "mute") eng.strip[ch].mute = !eng.strip[ch].mute.load();
    else if (verb == "solo") eng.strip[ch].solo = !eng.strip[ch].solo.load();
    else if (verb == "chdel") {
        char name[96];
        std::snprintf(name, sizeof name, "%02d %s", ch + 1, eng.ChannelName(ch).c_str());
        if (UsedChannels().size() <= 1) {
            Dialog().Ask("Remove channel", TrF("Channel {name} is the last channel and can not be removed.", {{"name", name}}),
                         {{"OK", nullptr, DialogButton::Cancel, true}});
            return;
        }
        int pats = 0;
        for (const Pattern& p : st.song.patterns) pats += p.channel == ch;
        std::string text = std::string("Remove channel ") + name + "?";
        if (pats) text += "\nIts " + std::to_string(pats) + " pattern" + (pats > 1 ? "s" : "") + " and their clips in the playlist are deleted too.";
        Dialog().Ask("Remove channel", text,
                     {{"Remove", [ch] { RemoveChannel(ch); }, DialogButton::Danger, true}, {"Cancel", nullptr, DialogButton::Cancel}});
    }
}

} // namespace daw
