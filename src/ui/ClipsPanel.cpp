#include "ui/ClipsPanel.h"
#include "AppState.h"
#include "Locale.h"
#include "audio/Engine.h"
#include "ui/Dialog.h"
#include "ui/NvgView.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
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
constexpr float kTimes[] = {0, .001f, .002f, .005f, .01f, .02f, .03f, .05f, .075f, .1f, .15f, .2f, .3f, .5f, .75f, 1, 1.5f, 2, 3, 5};
float stepTime(float v, int dir)
{
    const int n = int(std::size(kTimes));
    int i = 0;
    for (int k = 0; k < n; ++k)
        if (std::fabs(kTimes[k] - v) < std::fabs(kTimes[i] - v)) i = k;
    return kTimes[std::clamp(i + dir, 0, n - 1)];
}
std::string msText(float s)
{
    char b[16];
    if (s < 1) std::snprintf(b, sizeof b, "%.0fms", s * 1000);
    else std::snprintf(b, sizeof b, "%.2fs", s);
    return b;
}
} // namespace

// the selected clip's setting `name` one step (dir), as the Instrument window's sampler does
static void stepClip(int c, const std::string& name, int dir, bool fine)
{
    SamplerParams& p = Audio().sampler[c];
    const float pct = fine ? .001f : .01f;
    if (name == "attack") p.attack = stepTime(p.attack, dir);
    else if (name == "fadeout") p.fadeOut = stepTime(p.fadeOut, dir);
    else if (name == "start") p.start = std::clamp(p.start + dir * pct, 0.f, p.end - .001f);
    else if (name == "end") p.end = std::clamp(p.end + dir * pct, p.start + .001f, 1.f);
    if (name == "start" || name == "end") SyncClipPattern(c); // its pattern (and playlist clips) follow the trim
    State().touch();
}

void ClipsPanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    if (Rml::Element* w = doc->GetElementById("win-clips"))
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change, Rml::EventId::Mousescroll, Rml::EventId::Dblclick})
            w->AddEventListener(id, this);
}

void ClipsPanel::stopPlay()
{
    if (playCh_ >= 0) {
        Audio().NoteOff(playCh_, playKey_);
        if (savedStart_ >= 0 && IsClipChannel(playCh_)) { // a selection was played: the clip's own trim back
            SamplerParams& p = Audio().sampler[playCh_];
            p.start = savedStart_;
            p.end = savedEnd_;
        }
    }
    savedStart_ = savedEnd_ = -1;
    playCh_ = -1;
}

void ClipsPanel::Update()
{
    if (!doc_) return;
    { // the play button: back to play when the clip has ended (or went)
        static int shownPlay = -1;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (playCh_ >= 0 && (now >= playEnd_ || !IsClipChannel(playCh_))) stopPlay();
        float pos = -1; // the waveform's progress line: from Start (Rev: from End) at the file's own speed
        if (playCh_ >= 0 && playCh_ == State().clipSel)
            if (auto smp = Audio().ChannelSample(playCh_); smp && smp->Seconds() > 0) {
                const SamplerParams& p = Audio().sampler[playCh_];
                const float moved = float((now - playStart_) / smp->Seconds());
                pos = p.reverse.load() ? p.end.load() - moved : p.start.load() + moved;
                if (pos < p.start.load() || pos > p.end.load()) pos = -1; // (its release, past the end)
            }
        State().clipPlayPos = pos;
        if (int(playCh_ >= 0) != shownPlay) {
            shownPlay = playCh_ >= 0;
            if (Rml::Element* i = doc_->GetElementById("clip-playicon")) {
                i->SetAttribute("kind", playCh_ >= 0 ? "stop" : "play");
                static_cast<NvgView*>(i)->MarkDirty();
            }
            if (Rml::Element* b = doc_->GetElementById("clip-play")) b->SetClass("on", playCh_ >= 0);
        }
    }
    // Rec: the take grows; the button blinks, the time counts
    const bool recording_ = ClipRecording();
    if (recording_) {
        ClipRecPoll();
        blink_ += 1.0 / 60;
    }
    char t[32];
    const double secs = ClipRecSeconds();
    std::snprintf(t, sizeof t, "%d:%04.1f", int(secs) / 60, std::fmod(secs, 60.0));
    const std::string shown = std::string(recording_ ? "R" : "-") + (recording_ && std::fmod(blink_, 1.0) < .5 ? "1" : "0") + t;
    if (shown != shownTime_) {
        shownTime_ = shown;
        if (Rml::Element* e = doc_->GetElementById("clip-rectime")) e->SetInnerRML(recording_ ? t : "0:00.0");
        if (Rml::Element* b = doc_->GetElementById("clip-rec")) b->SetClass("armed", recording_ && std::fmod(blink_, 1.0) < .5);
        if (Rml::Element* i = doc_->GetElementById("clip-recicon")) { // Rec / Stop
            i->SetAttribute("kind", recording_ ? "stop" : "rec");
            static_cast<NvgView*>(i)->MarkDirty();
        }
    }
    Engine& eng = Audio();
    AppState& stw = State();
    if (stw.clipSel >= 0 && !IsClipChannel(stw.clipSel)) { stw.clipSel = -1; stw.clipRangeA = stw.clipRangeB = -1; } // removed
    if (stw.clipSel < 0 && !ClipChannels().empty()) stw.clipSel = ClipChannels().front();
    { // the editor: the selected clip's values
        std::string name = "-";
        char b[160] = "-";
        if (stw.clipSel >= 0) {
            const SamplerParams& p = eng.sampler[stw.clipSel];
            name = eng.ChannelName(stw.clipSel);
            if (auto smp = eng.ChannelSample(stw.clipSel)) name = smp->name;
            const bool sel = savedStart_ >= 0 && playCh_ == stw.clipSel; // (a selection playing: its own trim shown)
            std::snprintf(b, sizeof b, "%d|%s|%s|%.1f|%.1f|%d", stw.clipSel, msText(p.attack).c_str(), msText(p.fadeOut).c_str(),
                          (sel ? savedStart_ : p.start.load()) * 100, (sel ? savedEnd_ : p.end.load()) * 100, int(p.reverse.load()));
        }
        if (b != editSig_) {
            editSig_ = b;
            auto set = [&](const char* id, const std::string& v) { if (Rml::Element* e = doc_->GetElementById(id)) e->SetInnerRML(v); };
            const bool has = stw.clipSel >= 0;
            const SamplerParams& p = eng.sampler[std::max(0, stw.clipSel)];
            char v[32];
            set("clip-editname", has ? std::string(kNoTrMark) + esc(name) : "-");
            set("clip-fadein", has ? msText(p.attack) : "-");
            set("clip-fadeout", has ? msText(p.fadeOut) : "-");
            const bool sel = savedStart_ >= 0 && playCh_ == stw.clipSel;
            std::snprintf(v, sizeof v, "%.1f%%", (sel ? savedStart_ : p.start.load()) * 100);
            set("clip-start", has ? v : "-");
            std::snprintf(v, sizeof v, "%.1f%%", (sel ? savedEnd_ : p.end.load()) * 100);
            set("clip-end", has ? v : "-");
            if (Rml::Element* r = doc_->GetElementById("clip-rev")) r->SetClass("on", has && p.reverse.load());
        }
    }
    // rebuilt when the clips, their settings or the channel names (the routes' choices) change
    std::string sig = std::to_string(stw.clipSel) + "|";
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
        list->SetInnerRML("<div class=\"clipsempty\">Drag a sample from the browser onto the playlist, or record what plays (the red button): it becomes an audio clip here.</div>");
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
        rml += "<div class=\"crow" + std::string(st.clipSel == c ? " sel" : "") + "\">";
        rml += "<div class=\"btn cnum\" clipsel=\"" + ci + "\">" + num + "</div>";
        rml += "<div class=\"cname screen smp\" clipsel=\"" + ci + "\" title=\"Click: select it (edit it below: trim, fades, reverse)\">" + NoTr(esc(name)) + "</div>";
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
        if (attr("clipplay") >= 0) { // hear the selected clip / stop
            if (playCh_ >= 0) { stopPlay(); return; }
            if (!valid(st.clipSel)) { st.notify("SELECT AN AUDIO CLIP FIRST"); return; }
            SamplerParams& p = eng.sampler[st.clipSel];
            auto smp = eng.ChannelSample(st.clipSel);
            if (!smp) return;
            if (st.clipRangeA >= 0 && st.clipRangeB > st.clipRangeA) { // a selection: only it (the trim set to it while it plays)
                savedStart_ = p.start.load();
                savedEnd_ = p.end.load();
                p.start = st.clipRangeA;
                p.end = st.clipRangeB;
            }
            playCh_ = st.clipSel;
            playKey_ = p.root.load(); // its own pitch
            playStart_ = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            playEnd_ = playStart_ +
                       smp->Seconds() * std::max(.001f, p.end.load() - p.start.load()) + p.release.load() + .05;
            eng.NoteOn(playCh_, playKey_, 100);
            return;
        }
        for (Rml::Element* x = t; x; x = x->GetParentNode()) // the editor: Rev, the arrows
            if (x->HasAttribute("clipa")) {
                if (!valid(st.clipSel)) { st.notify("SELECT AN AUDIO CLIP FIRST"); return; }
                if (savedStart_ >= 0) stopPlay(); // a selection preview: its own trim back before an edit
                const std::string a = x->GetAttribute<Rml::String>("clipa", "");
                if (a == "reverse") { eng.sampler[st.clipSel].reverse = !eng.sampler[st.clipSel].reverse.load(); st.touch(); }
                else if (const size_t k = a.find(':'); k != std::string::npos) stepClip(st.clipSel, a.substr(0, k), a.substr(k + 1) == "+" ? 1 : -1, false);
                return;
            }
        if (attr("cliprec") >= 0) { // Rec / Stop
            if (ClipRecording()) {
                std::string err;
                const std::string name = ClipRecStop(err);
                st.notify(name.empty() ? err : "RECORDED " + name);
            } else {
                blink_ = 0;
                ClipRecStart();
                st.notify("RECORDING WHAT PLAYS: STOP MAKES THE CLIP");
            }
            return;
        }
        if (const int c = attr("clipsel"); valid(c)) { // select it: the editor below shows it (not the Instrument window)
            if (st.clipSel != c) st.clipRangeA = st.clipRangeB = -1; // another clip: no range
            st.clipSel = c;
            sig_.clear();
        } else if (const int c2 = attr("clipmute"); valid(c2)) {
            eng.strip[c2].mute = !eng.strip[c2].mute.load();
            st.touch();
        } else if (const int c3 = attr("clipdel"); valid(c3)) { // (the selection moves on in Update)
            std::string name = eng.ChannelName(c3);
            if (auto smp = eng.ChannelSample(c3)) name = smp->name;
            Dialog().Ask("Remove audio clip", TrF("Remove the audio clip {name} and its clips on the playlist?", {{"name", name}}),
                         {{"Remove", [c3] { RemoveChannel(c3); }, DialogButton::Danger, true}, {"Cancel", nullptr, DialogButton::Cancel}});
        }
        break;
    }
    case Rml::EventId::Mousescroll: {
        for (Rml::Element* x = t; x; x = x->GetParentNode()) // the editor's values: the wheel steps them
            if (x->HasAttribute("clipv")) {
                if (savedStart_ >= 0) stopPlay(); // (as above)
                if (valid(st.clipSel))
                    stepClip(st.clipSel, x->GetAttribute<Rml::String>("clipv", ""), e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1, e.GetParameter<int>("shift_key", 0) != 0);
                e.StopPropagation();
                return;
            }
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
