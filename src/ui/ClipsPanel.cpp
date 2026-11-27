#include "ui/ClipsPanel.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Dialog.h"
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
        if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '&') o += "&amp;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}
std::string dbText(float gain)
{
    const float db = 20 * std::log10(std::max(gain, 1e-6f));
    char b[16];
    if (db < -90) std::snprintf(b, sizeof b, "-inf");
    else std::snprintf(b, sizeof b, "%+.1f", std::fabs(db) < .05f ? 0.f : db);
    return b;
}
} // namespace

void ClipsPanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    if (Rml::Element* w = doc->GetElementById("win-clips"))
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change, Rml::EventId::Mousescroll, Rml::EventId::Dblclick})
            w->AddEventListener(id, this);
}

void ClipsPanel::Update()
{
    if (!doc_) return;
    const AppState& st = State();
    Engine& eng = Audio();
    // rebuilt when the clips, their settings or the channel names (the routes' choices) change
    std::string sig = std::to_string(st.master ? -1 : st.channel) + "|";
    for (int c : ClipChannels()) {
        const Strip& s = eng.strip[c];
        char b[64];
        std::snprintf(b, sizeof b, "%d:%d:%d:%.4f:", c, s.route.load(), int(s.mute.load()), s.gain.load());
        sig += b + eng.ChannelName(c) + "|";
    }
    sig += "#";
    for (int c : RackChannels()) sig += std::to_string(c) + eng.ChannelName(c) + "|";
    if (sig == sig_) return;
    sig_ = sig;
    rebuild();
}

void ClipsPanel::rebuild()
{
    Rml::Element* list = doc_->GetElementById("clips");
    if (!list) return;
    const AppState& st = State();
    Engine& eng = Audio();
    const std::vector<int> clips = ClipChannels();
    if (clips.empty()) {
        list->SetInnerRML("<div class=\"clipsempty\">Drag a sample from the browser onto the playlist: it becomes an audio clip here.</div>");
        return;
    }
    std::string rml;
    int n = 0;
    for (int c : clips) {
        const Strip& s = eng.strip[c];
        const std::string ci = std::to_string(c);
        char num[16];
        std::snprintf(num, sizeof num, "%02d", ++n);
        std::string name = eng.ChannelName(c);
        if (auto smp = eng.ChannelSample(c)) name = smp->name;
        rml += "<div class=\"crow" + std::string(!st.master && st.channel == c ? " sel" : "") + "\">";
        rml += "<div class=\"btn cnum\" clipsel=\"" + ci + "\">" + num + "</div>";
        rml += "<div class=\"cname screen smp\" clipsel=\"" + ci + "\" title=\"Click: edit it (trim, fades, reverse) in the Instrument window\">" + esc(name) + "</div>";
        rml += "<div class=\"cvol screen\" clipvol=\"" + ci + "\" title=\"Volume (wheel, Shift = fine; double-click = 0 dB)\">" + dbText(s.gain.load()) + "</div>";
        rml += "<span class=\"label\">Mixer</span>";
        rml += "<select class=\"fxsel cliproute\" cliproute=\"" + ci + "\" title=\"Where it plays: the master, or a channel (into its effects, fader and sends)\">";
        rml += "<option value=\"0\">[00] Master</option>";
        bool found = s.route.load() <= 0;
        for (int r : RackChannels()) {
            char b[96];
            std::snprintf(b, sizeof b, "[%02d] %s", r + 1, eng.ChannelName(r).c_str());
            rml += "<option value=\"" + std::to_string(r + 1) + "\">" + esc(b) + "</option>";
            found |= s.route.load() == r + 1;
        }
        if (!found) rml += "<option value=\"" + std::to_string(s.route.load()) + "\">[" + std::to_string(s.route.load()) + "] (not in use)</option>";
        rml += "</select>";
        rml += "<div class=\"btn sq m" + std::string(s.mute.load() ? " on" : "") + "\" clipmute=\"" + ci + "\" title=\"Mute\">M</div>";
        rml += "<div class=\"btn sq\" clipdel=\"" + ci + "\" title=\"Remove this audio clip (and its clips on the playlist)\">×</div>";
        rml += "</div>";
    }
    list->SetInnerRML(rml);
    // the drop-downs show their route
    for (int c : clips) {
        Rml::ElementList els;
        list->GetElementsByClassName(els, "cliproute");
        for (Rml::Element* e : els)
            if (e->GetAttribute<int>("cliproute", -1) == c)
                if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(e)) sel->SetValue(std::to_string(std::max(0, eng.strip[c].route.load())));
    }
}

void ClipsPanel::ProcessEvent(Rml::Event& e)
{
    Rml::Element* t = e.GetTargetElement();
    auto attr = [&](const char* name) -> int {
        for (Rml::Element* x = t; x; x = x->GetParentNode())
            if (x->HasAttribute(name)) return x->GetAttribute<int>(name, -1);
        return -1;
    };
    AppState& st = State();
    Engine& eng = Audio();
    auto valid = [&](int c) { return c >= 0 && c < kChannels && IsClipChannel(c); };
    switch (e.GetId()) {
    case Rml::EventId::Change: {
        const int c = attr("cliproute");
        if (!valid(c)) return;
        const int r = std::atoi(e.GetParameter<Rml::String>("value", "0").c_str());
        if (r == eng.strip[c].route.load()) return;
        eng.strip[c].route = std::clamp(r, 0, kChannels);
        st.touch();
        break;
    }
    case Rml::EventId::Click: {
        if (const int c = attr("clipsel"); valid(c)) { // edit it: the Instrument window shows the audio clip
            st.selectChannel(c);
            st.openInstrument = true;
        } else if (const int c2 = attr("clipmute"); valid(c2)) {
            eng.strip[c2].mute = !eng.strip[c2].mute.load();
            st.touch();
        } else if (const int c3 = attr("clipdel"); valid(c3)) {
            std::string name = eng.ChannelName(c3);
            if (auto smp = eng.ChannelSample(c3)) name = smp->name;
            Dialog().Ask("Remove audio clip", "Remove the audio clip " + name + " and its clips on the playlist?",
                         {{"Remove", [c3] { RemoveChannel(c3); }, DialogButton::Danger, true}, {"Cancel", nullptr, DialogButton::Cancel}});
        }
        break;
    }
    case Rml::EventId::Mousescroll: {
        const int c = attr("clipvol");
        if (!valid(c)) return;
        const float step = e.GetParameter<int>("shift_key", 0) ? .1f : 1.f;
        const float db = 20 * std::log10(std::max(eng.strip[c].gain.load(), 1e-6f));
        const float nd = std::clamp((db < -90 ? -60.f : db) + (e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? step : -step), -60.f, 6.f);
        eng.strip[c].gain = std::pow(10.f, nd / 20.f);
        st.touch();
        e.StopPropagation();
        break;
    }
    case Rml::EventId::Dblclick:
        if (const int c = attr("clipvol"); valid(c)) { eng.strip[c].gain = 1.f; st.touch(); }
        break;
    default: break;
    }
}

} // namespace daw
