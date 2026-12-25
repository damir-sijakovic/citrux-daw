#include "ui/WindowManager.h"
#include "audio/RecorderFx.h"
#include <sys/stat.h>
#include "ui/Dialog.h"
#include "AppState.h"
#include "Locale.h"
#include "NoteNames.h"
#include <fstream>
#include "Presets.h"
#include "Groove.h"
#include "audio/Engine.h"
#include "audio/MidiIn.h"
#include "ui/NvgView.h"
#include "ui/SpectralCanvas.h"
#include "ui/PianoRollView.h"
#include "ui/PlayerView.h"
#include "ui/PlaylistView.h"
#include "ui/RackPanel.h"
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <vector>

namespace daw {

namespace {
std::pair<std::string, std::string> splitAct(const std::string& a)
{
    const size_t c = a.find(':');
    return c == std::string::npos ? std::make_pair(a, std::string()) : std::make_pair(a.substr(0, c), a.substr(c + 1));
}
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
// single-quote a string for /bin/sh
std::string shq(const std::string& s)
{
    std::string o = "'";
    for (char c : s) { if (c == '\'') o += "'\\''"; else o += c; }
    return o + "'";
}
std::string fmtPos(double beats)
{
    const int bar = int(beats / 4) + 1, beat = int(std::fmod(beats, 4.0)) + 1, tick = int(std::fmod(beats, 1.0) * 96);
    char b[32];
    std::snprintf(b, sizeof b, "%03d:%02d:%03d", bar, beat, tick);
    return b;
}
} // namespace

float WindowManager::dp() const
{
    return doc_ && doc_->GetContext() ? doc_->GetContext()->GetDensityIndependentPixelRatio() : 1.f;
}

PianoRollView* WindowManager::pianoRoll() { return dynamic_cast<PianoRollView*>(doc_->GetElementById("pianoroll")); }
PlaylistView* WindowManager::playlist() { return dynamic_cast<PlaylistView*>(doc_->GetElementById("playlist")); }

void WindowManager::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    workspace_ = doc->GetElementById("workspace");
    for (auto id : {Rml::EventId::Click, Rml::EventId::Mousedown, Rml::EventId::Dragstart, Rml::EventId::Drag,
                    Rml::EventId::Dragend, Rml::EventId::Change, Rml::EventId::Mousescroll, Rml::EventId::Dblclick})
        doc->AddEventListener(id, this);

    const struct { const char* id; float minW, minH; } defs[] = {
        {"playlist", 420, 200}, {"pianoroll", 520, 240}, {"channels", 400, 220}, {"keyboard", 420, 140}, {"mixer", 480, 300}, {"effects", 560, 220}, {"instrument", 460, 300}, {"quantize", 300, 260}, {"groove", 300, 250}, {"automation", 520, 200}, {"settings", 380, 320}, {"clips", 420, 140}};
    for (const auto& d : defs) {
        Win w;
        w.el = doc->GetElementById(std::string("win-") + d.id);
        w.minW = d.minW; w.minH = d.minH;
        if (w.el) wins_[d.id] = w;
    }
    if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc->GetElementById("midi-route")))
        sel->SetValue(Midi().route == MidiIn::Route::Multi ? "multi" : "follow");
    SetSongMode(State().songMode);
    if (auto* b = doc->GetElementById("bpm")) b->SetInnerRML(std::to_string(int(State().song.bpm)));
}

void WindowManager::applyRect(Win& w)
{
    w.el->SetProperty(Rml::PropertyId::Left, Rml::Property(w.x, Rml::Unit::DP));
    w.el->SetProperty(Rml::PropertyId::Top, Rml::Property(w.y, Rml::Unit::DP));
    w.el->SetProperty(Rml::PropertyId::Width, Rml::Property(w.w, Rml::Unit::DP));
    w.el->SetProperty(Rml::PropertyId::Height, Rml::Property(w.h, Rml::Unit::DP));
}

void WindowManager::focus(Win& w)
{
    for (auto& [k, o] : wins_) o.el->SetClass("focus", &o == &w);
    w.el->SetProperty(Rml::PropertyId::ZIndex, Rml::Property(float(++zTop_), Rml::Unit::NUMBER));
}

WindowManager::Win* WindowManager::winFor(Rml::Element* el)
{
    for (; el; el = el->GetParentNode())
        for (auto& [k, w] : wins_)
            if (w.el == el) return &w;
    return nullptr;
}

void WindowManager::ShowWindow(const std::string& id, bool show)
{
    auto it = wins_.find(id);
    if (it == wins_.end()) return;
    Win& w = it->second;
    if (show && w.w == 0) { // first show: place relative to the workspace
        const float W = workspace_->GetClientWidth() / dp(), H = workspace_->GetClientHeight() / dp();
        const struct { const char* id; float x, y, w, h; } P[] = {
            {"playlist", .01f, .01f, .60f, .45f}, {"channels", .62f, .01f, .37f, .45f}, {"pianoroll", .01f, .47f, .98f, .52f},
            {"mixer", .12f, .08f, .80f, .62f}, {"keyboard", .01f, .70f, .98f, .29f},
            {"effects", .20f, .12f, .60f, .45f}, {"instrument", .30f, .08f, .45f, .60f}, {"quantize", .60f, .06f, .28f, .62f}, {"groove", .56f, .10f, .28f, .50f}, {"automation", .02f, .55f, .96f, .40f},
            {"settings", .32f, .08f, .36f, .72f}, {"clips", .58f, .10f, .40f, .35f}};
        for (const auto& p : P)
            if (id == p.id) {
                w.w = std::min(std::max(w.minW, p.w * W), W); w.h = std::min(std::max(w.minH, p.h * H), H);
                w.x = std::clamp(p.x * W, 0.f, std::max(0.f, W - w.w)); w.y = std::clamp(p.y * H, 0.f, std::max(0.f, H - w.h));
            }
        applyRect(w);
    }
    w.shown = show;
    w.el->SetProperty("display", show ? "flex" : "none");
    if (show) focus(w);
    if (auto* b = doc_->GetElementById("btn-" + id)) b->SetClass("on", show);
}

void WindowManager::ToggleWindow(const std::string& id)
{
    auto it = wins_.find(id);
    if (it != wins_.end()) ShowWindow(id, !it->second.shown);
}

void WindowManager::ToggleSidebar()
{
    Rml::Element* b = doc_->GetElementById("browser");
    const bool hidden = b->IsClassSet("hidden");
    b->SetClass("hidden", !hidden);
    if (auto* btn = doc_->GetElementById("btn-sidebar")) btn->SetClass("on", hidden);
}

void WindowManager::StepChannel(int delta)
{
    // through the channels in use; 00 (master) sits above the first one
    const std::vector<int> used = RackChannels();
    int pos = -1; // -1 = master
    if (!State().master)
        for (size_t i = 0; i < used.size(); ++i)
            if (used[i] == State().channel) pos = int(i);
    pos = std::clamp(pos + delta, -1, int(used.size()) - 1);
    SelectChannel(pos < 0 ? -1 : used[size_t(pos)]);
}

void WindowManager::SelectChannel(int ch)
{
    if (ch < 0) { State().selectMaster(); return; }
    ch = std::clamp(ch, 0, kChannels - 1);
    const int before = KeyboardChannel();
    State().selectChannel(ch);
    if (hold_ && KeyboardChannel() != before) { // the sustain pedal follows the channel the keys play
        Audio().Controller(before, 64, 0);
        Audio().Controller(KeyboardChannel(), 64, 127);
    }
}

void WindowManager::SetOctave(int oct) { State().octave = std::clamp(oct, 0, 8); }

/* ------------------------------------------------------------ transport */

void WindowManager::TogglePlay()
{
    Engine& eng = Audio();
    if (eng.Playing()) eng.Pause(); else eng.Play();
}

void WindowManager::Stop()
{
    Audio().Stop();
}

void WindowManager::ToggleRecord()
{
    Engine& eng = Audio();
    eng.SetRecording(!eng.Recording());
    if (!eng.Recording()) drainRecording(true);
}

// the one Patt / Song button: its text is the mode (set only on a change: no re-layout every frame)
void WindowManager::showSongMode()
{
    auto* b = doc_ ? doc_->GetElementById("btn-mode") : nullptr;
    if (!b) return;
    const bool song = State().songMode;
    if (shownSongMode_ == int(song)) return;
    shownSongMode_ = int(song);
    if (auto* t = b->GetFirstChild()) t->SetInnerRML(song ? "Song" : "Patt");
}

void WindowManager::SetSongMode(bool song)
{
    AppState& st = State();
    if (st.songMode != song) { st.songMode = song; Audio().Locate(0); }
    showSongMode();
}

// Turn recorded live notes into pattern notes (the current pattern, its channel only).
void WindowManager::drainRecording(bool flush)
{
    AppState& st = State();
    std::vector<RecEvent> evs;
    Audio().TakeRecorded(evs);
    Pattern* p = st.pattern();
    if (!p || p->length <= 0) { recPending_.clear(); return; }
    auto local = [&](double pos) {
        if (st.songMode)
            for (const Clip& c : st.song.clips)
                if (c.patternId == p->id && pos >= c.start && pos < c.start + c.length) return std::fmod(pos - c.start, p->length);
        return std::fmod(pos, p->length);
    };
    bool changed = false;
    auto finish = [&](int key, double endBeat) {
        auto it = recPending_.find(key);
        if (it == recPending_.end()) return;
        double len = endBeat - it->second.first;
        if (len <= 1e-6) len += p->length; // wrapped around the loop
        Note n;
        n.id = st.song.newId();
        n.key = key;
        n.start = it->second.first;
        n.length = std::clamp(len, 1.0 / 32, double(p->length));
        n.velocity = it->second.second;
        p->notes.push_back(n);
        recPending_.erase(it);
        changed = true;
    };
    for (const RecEvent& e : evs) {
        if (e.ch != p->channel) continue;
        const double b = local(e.beat);
        if (e.on) { finish(e.key, b); recPending_[e.key] = {b, e.vel}; }
        else finish(e.key, b);
    }
    if (flush) {
        const double b = local(Audio().Position());
        std::vector<int> keys;
        for (auto& [k, v] : recPending_) keys.push_back(k);
        for (int k : keys) finish(k, b);
    }
    if (changed) st.touch();
}

/* ------------------------------------------------------------ patterns */

void WindowManager::clonePattern()
{
    AppState& st = State();
    Pattern* p = st.pattern();
    if (!p) return;
    Pattern c = *p;
    c.id = st.song.newId();
    c.name = p->name + " copy";
    c.color = kPatternColors[st.song.patterns.size() % 8];
    for (Note& n : c.notes) n.id = st.song.newId();
    st.song.patterns.push_back(c);
    st.selectPattern(c.id);
}

void WindowManager::deletePattern()
{
    AppState& st = State();
    const int id = st.currentPattern;
    auto& ps = st.song.patterns;
    auto it = std::find_if(ps.begin(), ps.end(), [id](const Pattern& p) { return p.id == id; });
    if (it == ps.end()) return;
    const size_t idx = size_t(it - ps.begin());
    ps.erase(it);
    auto& cl = st.song.clips;
    cl.erase(std::remove_if(cl.begin(), cl.end(), [id](const Clip& c) { return c.patternId == id; }), cl.end());
    st.currentPattern = 0;
    if (!ps.empty()) st.selectPattern(ps[std::min(idx, ps.size() - 1)].id);
    st.touch();
}

void WindowManager::syncSelects()
{
    AppState& st = State();
    Engine& eng = Audio();
    // pattern lists
    std::string sig = std::to_string(st.currentPattern);
    for (const Pattern& p : st.song.patterns) sig += "|" + std::to_string(p.id) + p.name + (IsClipChannel(p.channel) ? "a" : "");
    if (sig != patSig_) {
        patSig_ = sig;
        for (const char* id : {"pl-pat", "pr-pat"}) {
            auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id));
            if (!sel) continue;
            sel->RemoveAll();
            for (const Pattern& p : st.song.patterns)
                if (!IsClipChannel(p.channel)) sel->Add(esc(p.name), std::to_string(p.id)); // (an Audio Clip's pattern: not a MIDI pattern)
            sel->Add("+ New pattern", "new");
            sel->SetValue(std::to_string(st.currentPattern));
        }
    }
    // the piano roll's groove list, the pattern's groove chosen
    {
        const Pattern* gp = st.pattern();
        const std::string cur = gp && gp->groove.on() ? gp->groove.name : "";
        const std::string gsig = std::to_string(st.presetRevision) + "|" + std::to_string(st.currentPattern) + "|" + cur;
        if (gsig != grooveSig_)
            if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("pr-groove"))) {
                grooveSig_ = gsig;
                syncingGroove_ = true;
                sel->RemoveAll();
                sel->Add("None", "");
                bool found = cur.empty();
                for (const GrooveFile& f : GrooveFiles()) {
                    sel->Add(esc(f.name), esc(f.path));
                    if (!found && f.name == cur) { sel->SetValue(esc(f.path)); found = true; }
                }
                if (!found) { sel->Add(esc(cur) + " (in the song)", "*"); sel->SetValue("*"); }
                if (cur.empty()) sel->SetValue("");
                syncingGroove_ = false;
            }
    }
    // channel list of the piano roll (shows each channel's instrument)
    const Pattern* p = st.pattern();
    std::string csig = std::to_string(p ? p->channel : -1) + "/" + std::to_string(st.sfRevision);
    for (int c : RackChannels()) csig += "," + std::to_string(c) + eng.ChannelName(c);
    if (csig != chSig_) {
        chSig_ = csig;
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("pr-ch"))) {
            sel->RemoveAll();
            char b[96];
            for (int c : RackChannels()) {
                std::snprintf(b, sizeof b, "%02d %s", c + 1, eng.ChannelName(c).c_str());
                sel->Add(esc(b), std::to_string(c));
            }
            if (p) sel->SetValue(std::to_string(p->channel));
        }
    }
}

/* ------------------------------------------------------------ dialog */

// Runs a zenity file dialog on a thread; Update() picks up the result (kind + path).
void WindowManager::fileDialog(const std::string& kind, const std::string& args)
{
    {
        std::lock_guard<std::mutex> lock(dialogMutex_);
        if (dialogOpen_) return;
        dialogOpen_ = true;
    }
    std::thread([this, kind, args] {
        const std::string cmd = "zenity --file-selection " + args + " 2>/dev/null";
        std::string out;
        if (FILE* p = popen(cmd.c_str(), "r")) {
            char buf[4096];
            while (std::fgets(buf, sizeof buf, p)) out += buf;
            pclose(p);
        } else {
            std::fprintf(stderr, "zenity not available\n");
        }
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        std::lock_guard<std::mutex> lock(dialogMutex_);
        dialogResult_ = out;
        dialogKind_ = kind;
        dialogFinished_ = true;
        dialogOpen_ = false;
    }).detach();
}

void WindowManager::OpenSoundFontDialog()
{
    std::string start = Audio().ChannelSoundFont(State().channel);
    if (start.empty()) start = State().root + "/resources/soundfonts/";
    fileDialog("sf", "--title='SoundFont for the channel' --file-filter='SoundFont (*.sf2) | *.sf2 *.SF2' --file-filter='All files | *' --filename=" +
                         shq(start));
}

void WindowManager::OpenSongDialog()
{
    if (Unsaved() && !Dialog().IsOpen()) {
        Dialog().Ask("Open song", TrF("The song \"{name}\" has unsaved changes. Open another song anyway?", {{"name", songName()}}),
                     {{"Open anyway", [this] { openSongFile(); }, DialogButton::Danger, true}, {"Cancel", nullptr, DialogButton::Cancel}});
        return;
    }
    openSongFile();
}

void WindowManager::openSongFile()
{
    const std::string start = State().songFile.empty() ? SongsDir() + "/" : State().songFile;
    fileDialog("open", "--title='Open song' --file-filter='Citrux song (*.dsong) | *.dsong' --filename=" + shq(start));
}

void WindowManager::SaveSongDialog()
{
    const std::string start = State().songFile.empty() ? SongsDir() + "/untitled.dsong" : State().songFile;
    std::error_code ec;
    std::filesystem::create_directories(SongsDir(), ec);
    fileDialog("save", "--save --confirm-overwrite --title='Save song as' --file-filter='Citrux song (*.dsong) | *.dsong' --filename=" + shq(start));
}

extern "C" long long citrux_build_time(void); // the Makefile writes it at link time

// The About box's version: 0.<the build's time> (unix seconds, written in at link time)
void WindowManager::setAboutVersion()
{
    Rml::Element* e = doc_->GetElementById("about-version");
    if (!e) return;
    e->SetInnerRML("version 0." + std::to_string(citrux_build_time())); // (written in when it was linked: see the Makefile)
}

void WindowManager::ExportWavDialog()
{
    const std::string name = State().songFile.empty() ? "untitled" : std::filesystem::path(State().songFile).stem().string();
    std::error_code ec;
    std::filesystem::create_directories(ExportsDir(), ec);
    fileDialog("exportwav", "--save --confirm-overwrite --title='Export as WAV' --file-filter='WAV audio (*.wav) | *.wav' --filename=" +
                                shq(ExportsDir() + "/" + name + ".wav"));
}

// The recorder's notes into the current pattern at the beat under the mouse (the piano roll's grid).
void WindowManager::dropRecording()
{
    AppState& st = State();
    Rml::Element* hover = doc_->GetContext() ? doc_->GetContext()->GetHoverElement() : nullptr;
    std::string win;
    for (Rml::Element* x = hover; x; x = x->GetParentNode())
        if (x->IsClassSet("win")) { win = x->GetId(); break; }
    if (win != "win-pianoroll") { st.notify("DROP THE RECORDING ON THE PIANO ROLL"); return; }
    const std::vector<Engine::LoopNote> ev = Audio().LooperNotes();
    if (ev.empty()) { st.notify("NOTHING RECORDED"); return; }
    std::vector<RecorderFx::RecNote> notes;
    for (const auto& n : ev) notes.push_back({n.beat, n.on, n.key, n.vel});
    dropNotes(notes, 0);
}

// A Recorder's recording or a Player's clip (its handle dragged) onto the piano roll, or onto a Player.
void WindowManager::dropNoteFx()
{
    AppState& st = State();
    Effect* src = Audio().Fx(st.noteDragChain, st.noteDragIndex);
    st.noteDragChain = st.noteDragIndex = -1;
    auto* rec = dynamic_cast<RecorderFx*>(src);
    auto* player = dynamic_cast<PlayerFx*>(src);
    if (!rec && !player) return;
    // the notes as note-on / note-off events (a Player's clip: in time order, an off before an on at the same beat)
    std::vector<RecorderFx::RecNote> ev;
    double quant = 0;
    if (rec) { ev = rec->Recorded(); quant = rec->QuantizeBeats(); }
    else {
        for (const auto& n : player->GetNotes()) {
            ev.push_back({n.start, true, uint8_t(n.key), uint8_t(n.vel)});
            ev.push_back({n.start + n.length, false, uint8_t(n.key), 0});
        }
        std::stable_sort(ev.begin(), ev.end(), [](const auto& a, const auto& b) { return a.beat < b.beat || (a.beat == b.beat && !a.on && b.on); });
    }
    Rml::Element* hover = doc_->GetContext() ? doc_->GetContext()->GetHoverElement() : nullptr;
    if (PlayerView* pv = PlayerViewAt(hover)) { // onto a Player: the notes become its clip
        if (pv->Target() == player) return;      // onto itself
        if (ev.empty()) { st.notify("NOTHING RECORDED"); return; }
        const int n = RecordingToPlayer(*pv->Target(), ev, quant);
        st.touch();
        st.notify(std::to_string(n) + " NOTES INTO THE PLAYER");
        return;
    }
    std::string win;
    for (Rml::Element* x = hover; x; x = x->GetParentNode())
        if (x->IsClassSet("win")) { win = x->GetId(); break; }
    if (win != "win-pianoroll") { st.notify(rec ? "DROP THE RECORDING ON THE PIANO ROLL OR A PLAYER" : "DROP THE NOTES ON THE PIANO ROLL"); return; }
    if (ev.empty()) { st.notify(rec ? "NOTHING RECORDED" : "NO NOTES"); return; }
    dropNotes(ev, quant);
}

void WindowManager::dropNotes(const std::vector<RecorderFx::RecNote>& ev, double quant)
{
    AppState& st = State();
    Pattern* p = st.pattern();
    PianoRollView* pr = pianoRoll();
    if (!p || !pr) { st.notify("NO PATTERN"); return; }
    pr->Checkpoint(); // undoable
    double at = pr->BeatAtWindowX(recX_, recY_); // where the drag ended
    const double snap = st.pianoSnap > 0 ? st.pianoSnap : .25;
    at = std::floor(at / snap + 1e-9) * snap;
    // pair the note-ons with their note-offs
    double startAt[128];
    int velAt[128];
    std::fill(std::begin(startAt), std::end(startAt), -1.0);
    int added = 0;
    double end = 0;
    for (const auto& n : ev) {
        if (n.on) { startAt[n.key] = n.beat; velAt[n.key] = n.vel; continue; }
        if (startAt[n.key] < 0) continue;
        Note note;
        note.id = st.song.newId();
        note.key = n.key;
        note.start = at + (quant > 0 ? std::round(startAt[n.key] / quant) * quant : startAt[n.key]);
        note.length = std::max(1.0 / 64, n.beat - startAt[n.key]);
        note.velocity = velAt[n.key];
        p->notes.push_back(note);
        end = std::max(end, note.start + note.length);
        startAt[n.key] = -1;
        ++added;
    }
    if (end > p->length) p->length = std::ceil(end / 4) * 4; // the pattern grows to whole bars
    st.touch();
    st.notify(std::to_string(added) + " NOTES INTO " + p->name);
}

void WindowManager::SaveSong()
{
    const std::string& f = State().songFile;
    if (f.empty() || f.rfind(ShippedSongsDir() + "/", 0) == 0) { // new, or an example: into the user's songs
        if (!f.empty()) State().songFile = SongsDir() + "/" + std::filesystem::path(f).filename().string();
        SaveSongDialog();
        return;
    }
    std::string err;
    if (SaveSongFile(State().songFile, err)) State().notify("SAVED " + std::filesystem::path(State().songFile).stem().string());
    else State().notify(err);
}

/* ------------------------------------------------------------ keys */

bool WindowManager::OnKey(Rml::Input::KeyIdentifier key, int modifiers)
{
    using namespace Rml::Input;
    Rml::Element* f = doc_->GetContext()->GetFocusElement();
    const bool typing = f && (f->GetTagName() == "input" || f->GetTagName() == "textarea" || f->GetTagName() == "select");
    const bool ctrl = modifiers & KM_CTRL;
    PianoRollView* pr = pianoRoll();
    // QWERTZ (Settings > Layout): the key codes are positions, so the letters Y and Z are swapped
    if (State().keyQwertz && (key == KI_Y || key == KI_Z)) key = key == KI_Y ? KI_Z : KI_Y;
    switch (key) {
    case KI_F2: ToggleWindow("clips"); return true;
    case KI_F3: ToggleWindow("instrument"); return true;
    case KI_F4: ToggleWindow("keyboard"); return true;
    case KI_F5: ToggleWindow("playlist"); return true;
    case KI_F6: ToggleWindow("channels"); return true;
    case KI_F7: ToggleWindow("pianoroll"); return true;
    case KI_F8: ToggleSidebar(); return true;
    case KI_F9: ToggleWindow("mixer"); return true;
    case KI_F10: ToggleWindow("effects"); return true;
    case KI_SPACE: if (typing) return false; TogglePlay(); return true;
    case KI_ESCAPE: ShowMenu(false); Audio().AllNotesOff(); return !typing;
    case KI_PRIOR: SetOctave(State().octave + 1); return true;
    case KI_NEXT: SetOctave(State().octave - 1); return true;
    case KI_UP: if (typing) return false; if (ctrl && pr) pr->Transpose(modifiers & KM_SHIFT ? 12 : 1); else StepChannel(-1); return true;
    case KI_DOWN: if (typing) return false; if (ctrl && pr) pr->Transpose(modifiers & KM_SHIFT ? -12 : -1); else StepChannel(1); return true;
    case KI_LEFT: if (typing) return false; RackPanel::StepProgram(State().channel, -1); return true;
    case KI_RIGHT: if (typing) return false; RackPanel::StepProgram(State().channel, 1); return true;
    case KI_DELETE: if (typing || !pr) return false; pr->DeleteSelected(); return true;
    case KI_A: if (!ctrl || typing || !pr) return false; pr->SelectAll(); return true;
    case KI_C: if (!ctrl || typing || !pr) return false; if (int n = pr->Copy()) State().notify(std::to_string(n) + " NOTES COPIED"); return true;
    case KI_X: if (!ctrl || typing || !pr) return false; if (int n = pr->Cut()) State().notify(std::to_string(n) + " NOTES CUT"); return true;
    case KI_V: { // at the beat under the mouse when it is over the piano roll
        if (!ctrl || typing || !pr) return false;
        bool over = false;
        for (Rml::Element* x = doc_->GetContext()->GetHoverElement(); x && !over; x = x->GetParentNode()) over = x == pr;
        if (int n = pr->Paste(over)) State().notify(std::to_string(n) + " NOTES PASTED");
        return true;
    }
    case KI_D: if (!ctrl || typing || !pr) return false; pr->Duplicate(); return true;
    case KI_Z: // Ctrl+Shift+Z: redo
        if (ctrl && !typing && SpectralCanvas::Hovered()) { // over the Spectral picture: its own undo
            const int ch = State().channel;
            if (modifiers & KM_SHIFT ? !SpectralCanvas::Redo(ch) : !SpectralCanvas::Undo(ch)) State().notify(modifiers & KM_SHIFT ? "NOTHING TO REDO" : "NOTHING TO UNDO");
            return true;
        }
        if (!ctrl || typing || !pr) return false;
        if (modifiers & KM_SHIFT ? !pr->Redo() : !pr->Undo()) State().notify(modifiers & KM_SHIFT ? "NOTHING TO REDO" : "NOTHING TO UNDO");
        return true;
    case KI_Y: if (!ctrl || typing || !pr) return false; if (!pr->Redo()) State().notify("NOTHING TO REDO"); return true;
    case KI_Q: if (!ctrl || typing || !pr) return false; pr->Quantize(); return true;
    case KI_R: if (!ctrl || typing) return false; ToggleRecord(); return true;
    case KI_S: if (!ctrl || typing) return false; SaveSong(); return true;
    default: return false;
    }
}

/* ------------------------------------------------------------ frame */

void WindowManager::setText(const char* id, const std::string& text)
{
    std::string& cache = shown_[id];
    if (text == cache) return;
    cache = text;
    if (auto* e = doc_->GetElementById(id)) e->SetInnerRML(esc(text));
}

void WindowManager::Update(double dt)
{
    for (const char* id : {"mi-clip2pl", "mi-clipnorm"}) // the Audio Clips menu: needs a clip selected
        if (Rml::Element* m = doc_->GetElementById(id)) m->SetClass("dis", State().clipSel < 0 || !IsClipChannel(State().clipSel));
    for (const char* id : {"mi-clipfadein", "mi-clipfadeout", "mi-clipdelsel"}) // ... and a range of its waveform
        if (Rml::Element* m = doc_->GetElementById(id)) m->SetClass("dis", State().clipSel < 0 || State().clipRangeA < 0);
    if (Rml::Element* m = doc_->GetElementById("mi-keepsel")) { // the piano roll menu: needs a selection
        PianoRollView* pv = pianoRoll();
        m->SetClass("dis", !(pv && pv->HasSelection()));
    }
    uiTime_ += dt;
    if (!exportPath_.empty() && --exportWait_ <= 0) { // the export (blocks for a moment: rendered faster than real time)
        std::string err;
        double sec = 0;
        const std::string name = std::filesystem::path(exportPath_).filename().string();
        if (ExportWav(exportPath_, err, &sec)) {
            char b[32];
            std::snprintf(b, sizeof b, " (%d:%02d)", int(sec) / 60, int(sec) % 60);
            State().notify("EXPORTED " + name + b);
        } else Dialog().Ask("Export failed", err, {{"OK", nullptr, DialogButton::Cancel, true}});
        exportPath_.clear();
    }
    AppState& st = State();
    Engine& eng = Audio();

    {
        std::lock_guard<std::mutex> lock(dialogMutex_);
        if (dialogFinished_ && dialogResult_.empty() && dialogKind_ == "save") closeAfterSave_ = false; // save dialog cancelled
        dialogFinished_ = false;
        if (!dialogResult_.empty()) {
            std::string err;
            if (dialogKind_ == "sf") st.pendingSf = dialogResult_;
            else if (dialogKind_ == "instload" || dialogKind_ == "fxload" || dialogKind_ == "groovemidi") { st.fileKind = dialogKind_; st.filePath = dialogResult_; }
            else if (dialogKind_ == "instsave" || dialogKind_ == "fxsave" || dialogKind_ == "blocksave" || dialogKind_ == "midisave") {
                std::string path = dialogResult_;
                const char* ext = dialogKind_ == "blocksave" ? ".block" : dialogKind_ == "midisave" ? ".mid" : ".preset";
                if (std::filesystem::path(path).extension() != ext) path += ext;
                st.fileKind = dialogKind_;
                st.filePath = path;
            }
            else if (dialogKind_ == "open" && !LoadSongFile(dialogResult_, err)) Dialog().Ask("Open failed", err, {{"OK", nullptr, DialogButton::Cancel, true}});
            else if (dialogKind_ == "wtload0" || dialogKind_ == "wtload1") {
                if (!Audio().IsWavetable(st.channel)) st.notify("the channel is no longer a wavetable synth");
                else if (!AssignWavetable(st.channel, dialogKind_ == "wtload1" ? 1 : 0, dialogResult_, err)) st.notify(err);
                else { st.notify("LOADED " + std::filesystem::path(dialogResult_).stem().string()); st.touch(); }
            }
            else if (dialogKind_.rfind("w2load", 0) == 0 || dialogKind_.rfind("w2audio", 0) == 0) { // Wavetable 2: a .wav table, or a table made from a sound
                const bool audio = dialogKind_.rfind("w2audio", 0) == 0;
                const int osc = std::clamp(dialogKind_.back() - '0', 0, Wt2Params::kOscs - 1);
                if (!Audio().IsWt2(st.channel)) st.notify("the channel is no longer a Wavetable 2 synth");
                else if (!AssignWt2Table(st.channel, osc, (audio ? "audio:" : "") + dialogResult_, err)) st.notify(err);
                else { st.notify(std::string(audio ? "MADE A TABLE FROM " : "LOADED ") + std::filesystem::path(dialogResult_).stem().string()); st.touch(); }
            }
            else if (dialogKind_ == "dx7syx") {
                if (!Audio().IsDexed(st.channel)) st.notify("the channel is no longer an FM synth");
                else st.dx7Loaded = dialogResult_;
            }
            else if (dialogKind_ == "squeesyx") {
                if (!Audio().IsSquee(st.channel)) st.notify("the channel is no longer a Squee synth");
                else if (!Audio().squee[st.channel].LoadProgram(dialogResult_, 0, err)) st.notify(err);
                else { st.notify("LOADED " + Audio().squee[st.channel].patchName); st.touch(); }
            }
            else if (dialogKind_ == "sy1load" || dialogKind_ == "sy1save") {
                OneParams& op = Audio().one[st.channel];
                if (!Audio().IsOne(st.channel)) st.notify("the channel is no longer a One synth");
                else if (dialogKind_ == "sy1load") {
                    if (!op.LoadSy1(dialogResult_, err)) st.notify(err);
                    else { st.notify("LOADED " + op.patchName); st.touch(); }
                } else {
                    std::string path = dialogResult_;
                    if (std::filesystem::path(path).extension().empty()) path += ".sy1";
                    if (!op.SaveSy1(path, err)) st.notify(err);
                    else { op.patchFile = path; st.notify("SAVED " + std::filesystem::path(path).filename().string()); }
                }
            }
            else if (dialogKind_ == "spcimg") {
                if (!Audio().IsSpectral(st.channel)) st.notify("the channel is no longer a Spectral synth");
                else if (!SpectralCanvas::LoadPicture(st.channel, dialogResult_, err)) st.notify(err);
                else st.notify("LOADED " + std::filesystem::path(dialogResult_).stem().string());
            }
            else if (dialogKind_ == "fxfile") {
                Effect* fx = Audio().Fx(fxFileChain_, fxFileIndex_);
                if (!fx || !fx->UsesFile()) st.notify("the effect is gone");
                else {
                    fx->SetFilePath(dialogResult_);
                    if (std::string(fx->TypeId()) == "convolution") fx->Set(0, 0); // Source: Sample file
                    st.notify("LOADED " + std::filesystem::path(dialogResult_).stem().string());
                    st.touch();
                }
            }
            else if (dialogKind_ == "sample") {
                UseChannel(st.channel);
                if (AssignSample(st.channel, dialogResult_)) st.openInstrument = true;
            } else if (dialogKind_ == "exportwav") { // drawn first ("EXPORTING"), done a moment later
                exportPath_ = dialogResult_;
                if (std::filesystem::path(exportPath_).extension() != ".wav") exportPath_ += ".wav";
                exportWait_ = 2;
                st.notify("EXPORTING " + std::filesystem::path(exportPath_).filename().string() + " ...");
            } else if (dialogKind_ == "save") {
                std::string path = dialogResult_;
                if (std::filesystem::path(path).extension() != ".dsong") path += ".dsong";
                if (SaveSongFile(path, err)) {
                    st.notify("SAVED " + std::filesystem::path(path).stem().string());
                    if (closeAfterSave_) st.quit = true;
                } else Dialog().Ask("Save failed", err, {{"OK", nullptr, DialogButton::Cancel, true}});
                closeAfterSave_ = false;
            }
            dialogResult_.clear();
        }
    }

    // recording + sequence publishing
    const bool playing = eng.Playing();
    if (eng.Recording()) drainRecording(wasPlaying_ && !playing);
    wasPlaying_ = playing;
    if (st.song.bpm != pubBpm_) SyncClipPatterns(); // audio clips keep the length of their sample at the new tempo
    if (st.songRevision != pubRev_ || st.songMode != pubMode_ || st.currentPattern != pubPattern_ || st.song.bpm != pubBpm_) {
        pubRev_ = st.songRevision; pubMode_ = st.songMode; pubPattern_ = st.currentPattern; pubBpm_ = st.song.bpm;
        PublishSequence();
    }
    if (st.openPianoRoll) { st.openPianoRoll = false; ShowWindow("pianoroll", true); }
    if (st.openInstrument) { st.openInstrument = false; ShowWindow("instrument", true); }
    if (st.showWindow == "about") { if (Rml::Element* a = doc_->GetElementById("about")) a->SetClass("open", true); setAboutVersion(); st.showWindow.clear(); } // the About box
    if (!st.showWindow.empty()) { ShowWindow(st.showWindow, true); st.showWindow.clear(); }
    if (!st.hideWindow.empty()) { ShowWindow(st.hideWindow, false); st.hideWindow.clear(); }
    if (st.openEffects) { st.openEffects = false; ShowWindow("effects", true); }
    if (st.openAutomation) { st.openAutomation = false; ShowWindow("automation", true); }
    if (auto* m = doc_->GetElementById("mi-autonest")) m->SetClass("on", st.autoNested);
    if (st.chooseSoundFont) { st.chooseSoundFont = false; OpenSoundFontDialog(); }
    if (!st.presetDialog.empty()) { // preset file dialogs (resources/presets/...)
        const std::string kind = st.presetDialog;
        st.presetDialog.clear();
        std::error_code ec;
        std::filesystem::create_directories(st.presetDir, ec);
        const bool save = kind == "instsave" || kind == "fxsave" || kind == "blocksave" || kind == "midisave";
        const bool midi = kind == "midisave", grooveMidi = kind == "groovemidi";
        const std::string filter = kind == "blocksave" ? "Block (*.block) | *.block" : midi || grooveMidi ? "MIDI (*.mid *.midi) | *.mid *.midi" : "Preset (*.preset) | *.preset";
        std::string file = st.presetDir + "/";
        if (midi)
            if (const Pattern* p = st.song.findPattern(st.currentPattern); p && !p->name.empty()) file += p->name + ".mid";
        fileDialog(kind, std::string("--title='") + (midi ? "Save as MIDI" : grooveMidi ? "A groove from a MIDI file" : save ? "Save preset" : "Load preset") + "'" + (save ? " --save --confirm-overwrite" : "") +
                             " --file-filter='" + filter + "' --file-filter='All files | *' --filename=" + shq(file));
    }
    if (st.fileKind == "blocksave") { // Save Block: the piano roll's pattern with its channel's instrument and effects
        const std::string path = st.filePath;
        st.fileKind.clear();
        std::string err;
        if (SaveBlockFile(path, st.currentPattern, err)) { ++st.presetRevision; st.notify("SAVED BLOCK " + std::filesystem::path(path).stem().string()); }
        else st.notify(err);
    }
    if (st.fileKind == "groovemidi" || st.fileKind == "grooveload") { // a groove from a MIDI file (saved, then used) / a .groove dropped on the piano roll
        const bool midi = st.fileKind == "groovemidi";
        std::string path = st.filePath, err;
        st.fileKind.clear();
        Pattern* p = st.pattern();
        Groove g;
        if (!p) st.notify("NO PATTERN IN THE PIANO ROLL");
        else if (midi && (!GrooveFromMidi(path, p->groove.on() ? p->groove.base : .25, g, err) || !SaveNewGroove(g, path, err))) st.notify(err);
        else if (!AssignGroove(*p, path, err)) st.notify(err);
        else {
            if (midi) ++st.presetRevision;
            st.notify("GROOVE " + p->groove.name + (midi ? " (FROM THE MIDI FILE)" : ""));
        }
    }
    if (st.fileKind == "midisave") { // Save as MIDI: the piano roll's pattern
        const std::string path = st.filePath;
        st.fileKind.clear();
        std::string err;
        if (ExportMidi(st.song, st.currentPattern, path, err)) { ++st.presetRevision; st.notify("SAVED MIDI " + std::filesystem::path(path).filename().string()); }
        else st.notify(err);
    }
    if (st.fileKind == "clipsample") { // a sample dropped on the playlist: an Audio Clip channel, pattern and clip
        const std::string path = st.filePath;
        st.fileKind.clear();
        int track = 0;
        double beat = 0;
        std::string err;
        if (PlaylistView* pl = playlist(); !pl || !pl->CellAt(st.dropX, st.dropY, track, beat)) st.notify("DROP SAMPLES ON THE PLAYLIST TRACKS");
        else if (!AddPlaylistSample(path, track, beat, err)) st.notify(err);
        else {
            st.notify("AUDIO CLIP " + std::filesystem::path(path).stem().string());
            ShowWindow("clips", true); // the new audio clip in the Audio Clips window
        }
    }
    if (st.fileKind == "block") { // a block dropped on the playlist: a new channel, pattern and clip there
        const std::string path = st.filePath;
        st.fileKind.clear();
        int track = 0;
        double beat = 0;
        std::string err;
        if (PlaylistView* pl = playlist(); !pl || !pl->CellAt(st.dropX, st.dropY, track, beat)) st.notify("DROP BLOCKS ON THE PLAYLIST TRACKS");
        else if (!LoadBlockFile(path, track, beat, err)) st.notify(err);
        else st.notify("BLOCK " + std::filesystem::path(path).stem().string());
    }
    if (st.fileKind == "midi") { // a MIDI file dropped on the piano roll: its notes added where it was dropped (on the grid)
        const std::string path = st.filePath;
        st.fileKind.clear();
        Pattern* p = st.song.findPattern(st.currentPattern);
        if (!p) {
            if (!ChannelUsed(st.channel)) UseChannel(st.channel);
            st.selectPattern(st.song.addPattern(st.channel).id);
            p = st.song.findPattern(st.currentPattern);
        }
        const int ch = p->channel;
        if (PianoRollView* pv = pianoRoll()) pv->Checkpoint(); // undoable
        double at = 0;
        if (PianoRollView* pr = pianoRoll()) {
            const double snap = st.pianoSnap > 0 ? st.pianoSnap : .25;
            at = std::floor(pr->BeatAtWindowX(st.dropX, st.dropY) / snap + 1e-9) * snap;
        }
        std::string err;
        if (!ImportMidi(st.song, p->id, path, err, at)) st.notify(err);
        else {
            if (!ChannelUsed(ch) || (!eng.HasSoundFont(ch) && !eng.IsSynth(ch) && !eng.IsSampler(ch))) { // a silent channel: a GM sound (any built-in synth, the Drum Synth too, stays)
                UseChannel(ch);
                AssignPreset(ch, ch == 9 ? 128 : 0, 0);
            }
            st.notify("ADDED " + std::filesystem::path(path).stem().string());
        }
    }
    if (st.chooseWavetable >= 0) {
        const int osc = st.chooseWavetable;
        st.chooseWavetable = -1;
        std::string start = State().root + "/resources/wavetables/";
        const std::string cur = eng.wt[st.channel].table[osc];
        if (cur.rfind("builtin:", 0) != 0 && std::filesystem::is_regular_file(cur)) start = cur;
        fileDialog(osc ? "wtload1" : "wtload0", std::string("--title='Wavetable for oscillator ") + (osc ? "B" : "A") +
                                                    "' --file-filter='Wavetable (*.wav) | *.wav *.WAV' --file-filter='All files | *' --filename=" + shq(start));
    }
    if (st.chooseWt2 >= 0) { // Wavetable 2: 0..2 a .wav table for A / B / C, 3..5 a sound to make one from
        const int osc = st.chooseWt2 % Wt2Params::kOscs;
        const bool audio = st.chooseWt2 >= Wt2Params::kOscs;
        st.chooseWt2 = -1;
        std::string start = State().root + (audio ? "/resources/samples/" : "/resources/wavetables/");
        std::string cur = eng.wt2[st.channel].table[osc];
        if (cur.rfind("audio:", 0) == 0) cur = cur.substr(6);
        if (std::filesystem::is_regular_file(cur)) start = cur;
        const std::string ab(1, char('A' + osc));
        if (audio)
            fileDialog(std::string("w2audio") + char('0' + osc), "--title='A sound to make a wavetable from (oscillator " + ab +
                                                                    ")' --file-filter='Audio (*.wav, *.flac, *.ogg) | *.wav *.WAV *.flac *.FLAC *.ogg *.OGG' --file-filter='All files | *' --filename=" + shq(start));
        else
            fileDialog(std::string("w2load") + char('0' + osc), "--title='Wavetable for oscillator " + ab +
                                                                   "' --file-filter='Wavetable (*.wav) | *.wav *.WAV' --file-filter='All files | *' --filename=" + shq(start));
    }
    if (st.chooseDx7Syx) { // FM: a DX7 .syx (a bank or a single voice)
        st.chooseDx7Syx = false;
        fileDialog("dx7syx", "--title='Load a DX7 .syx (FM)' --file-filter='DX7 voices (*.syx) | *.syx *.SYX' --file-filter='All files | *' --filename=" + shq(UserFilesDir() + "/dx7/"));
    }
    if (st.chooseSqueeBank) { // Squee: a .syx program dump
        st.chooseSqueeBank = 0;
        const SqueeParams& q = eng.squee[st.channel];
        const std::string start = q.bankFile.empty() ? UserFilesDir() + "/squee/" : q.bankFile;
        fileDialog("squeesyx", "--title='Load a .syx program dump (Squee)' --file-filter='Program dump (*.syx) | *.syx *.SYX' --file-filter='All files | *' --filename=" + shq(start));
    }
    if (st.chooseSy1) { // One: a .sy1 patch to load, or where to save one
        const bool save = st.chooseSy1 == 2;
        st.chooseSy1 = 0;
        const OneParams& op = eng.one[st.channel];
        std::string start = op.patchFile.empty() ? State().root + "/resources/presets/instrument/one/" : op.patchFile;
        if (save) start = (op.patchFile.empty() ? start : std::filesystem::path(op.patchFile).parent_path().string() + "/") + op.patchName + ".sy1";
        fileDialog(save ? "sy1save" : "sy1load", std::string("--title='") + (save ? "Save as a .sy1 patch" : "Load a .sy1 patch") + "'" +
                                                     (save ? " --save --confirm-overwrite" : "") +
                                                     " --file-filter='Synth1 patch (*.sy1) | *.sy1 *.SY1' --file-filter='All files | *' --filename=" + shq(start));
    }
    if (st.chooseSpectralPicture) {
        st.chooseSpectralPicture = false;
        fileDialog("spcimg", "--title='A picture for the Spectral synth' --file-filter='Pictures (*.png, *.jpg, *.bmp, *.gif, *.tga) | *.png *.PNG *.jpg *.JPG *.jpeg *.JPEG *.bmp *.BMP *.gif *.GIF *.tga *.TGA' --file-filter='All files | *' --filename=" + shq(State().root + "/resources/images/"));
    }
    if (st.chooseFxFileChain >= 0) { // an effect's sample (Convolution's impulse response)
        fxFileChain_ = st.chooseFxFileChain;
        fxFileIndex_ = st.chooseFxFileIndex;
        st.chooseFxFileChain = -1;
        std::string start = State().root + "/resources/samples/";
        if (Effect* fx = eng.Fx(fxFileChain_, fxFileIndex_); fx && !fx->FilePath().empty()) start = fx->FilePath();
        fileDialog("fxfile", "--title='Sample for the effect (impulse response)' --file-filter='Audio (*.wav, *.flac, *.ogg) | *.wav *.WAV *.flac *.FLAC *.ogg *.OGG' --file-filter='All files | *' --filename=" + shq(start));
    }
    if (st.chooseSample) {
        st.chooseSample = false;
        std::string start = State().root + "/resources/samples/";
        if (auto s = eng.ChannelSample(st.channel)) start = s->path;
        fileDialog("sample", "--title='Choose a sample' --file-filter='Audio (*.wav, *.flac, *.ogg) | *.wav *.WAV *.flac *.FLAC *.ogg *.OGG' --file-filter='All files | *' --filename=" + shq(start));
    }
    syncSelects();

    // transport readouts
    const double pos = eng.Position();
    setText("time", fmtPos(pos));
    setText("bpm", std::to_string(int(std::lround(st.song.bpm)))); // follows edits from anywhere (remote, session)
    if (auto* led = doc_->GetElementById("beat-led")) led->SetClass("on", playing && std::fmod(pos, 1.0) < .15);
    if (auto* b = doc_->GetElementById("btn-play")) {
        if (b->IsClassSet("on") != playing) {
            b->SetClass("on", playing);
            if (auto* icon = b->GetFirstChild()) { icon->SetAttribute("kind", playing ? "stop" : "play"); static_cast<NvgView*>(icon)->MarkDirty(); } // one button: play / stop
        }
    }
    if (auto* b = doc_->GetElementById("btn-rec")) b->SetClass("on", eng.Recording());
    if (auto* b = doc_->GetElementById("btn-metro")) b->SetClass("on", eng.Metronome());
    showSongMode();

    char b[128];
    std::snprintf(b, sizeof b, "%02d", st.master ? 0 : st.channel + 1);
    setText("ch-num", b);
    const std::string chName = eng.ChannelName(st.channel);
    setText("ch-preset", !st.status.empty() ? st.status : st.master ? "MASTER" : chName); // "LOADING x.sf2..." while a SoundFont loads
    setText("oct", std::to_string(st.octave));
    setText("tb-oct", std::to_string(st.octave)); // the toolbar's copy
    setText("vel", std::to_string(st.velocity));
    const int kch = KeyboardChannel(); // the selected channel, or the Keyboard window's pick
    std::snprintf(b, sizeof b, "Keyboard - CH %02d - %s", kch + 1, eng.ChannelName(kch).c_str());
    setText("kb-title", b);
    { // the MIDI recorder: its settings to the engine, its state to the buttons
        eng.SetLooper(kch, double(st.recLen), st.recFirst, st.recAuto, st.recLoop, st.recOverdub);
        const int ls = eng.LooperState();
        const bool blink = std::fmod(uiTime_, .5) < .25; // armed: Rec blinks
        std::string rs = std::to_string(ls) + (ls == Engine::kLoopArmed && blink ? "b" : "") + std::to_string(st.recLen) +
                         (st.recFirst ? "f" : "") + (st.recAuto ? "a" : "") + (st.recLoop ? "l" : "") + (st.recOverdub ? "o" : "") +
                         (eng.LooperCount() ? "n" : "");
        if (rs != recSig_) {
            recSig_ = rs;
            setText("kb-len", std::to_string(st.recLen));
            const bool playing = ls == Engine::kLoopPlaying || ls == Engine::kLoopOverdub;
            if (auto* b = doc_->GetElementById("kb-play")) {
                b->SetClass("on", playing);
                if (auto* icon = b->GetFirstChild()) { icon->SetAttribute("kind", playing ? "stop" : "play"); static_cast<NvgView*>(icon)->MarkDirty(); }
            }
            if (auto* b = doc_->GetElementById("kb-rec")) {
                b->SetClass("on", ls == Engine::kLoopRecording || ls == Engine::kLoopOverdub || (ls == Engine::kLoopArmed && blink));
                b->SetClass("armed", ls == Engine::kLoopArmed);
            }
            for (const auto& [id, on] : {std::pair<const char*, bool>{"kb-opt-first", st.recFirst}, {"kb-opt-auto", st.recAuto},
                                         {"kb-opt-loop", st.recLoop}, {"kb-opt-over", st.recOverdub}})
                if (Rml::Element* m = doc_->GetElementById(id)) m->SetClass("on", on);
        }
    }
    { // Auto-switch, and the instrument dropdown while it is off
        std::string sig = std::string(st.kbAuto ? "A" : "M") + std::to_string(kch);
        for (int c : RackChannels()) sig += "|" + std::to_string(c) + eng.ChannelName(c);
        if (sig != kbSig_) {
            kbSig_ = sig;
            kbSync_ = true;
            if (Rml::Element* e = doc_->GetElementById("kb-auto")) e->SetClass("on", st.kbAuto);
            if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("kb-target"))) {
                sel->RemoveAll();
                char nb[96];
                for (int c : RackChannels()) {
                    std::snprintf(nb, sizeof nb, "%02d %s", c + 1, eng.ChannelName(c).c_str());
                    sel->Add(esc(nb), std::to_string(c));
                }
                sel->SetValue(std::to_string(kch));
                if (st.kbAuto) sel->SetProperty("display", "none");
                else sel->RemoveProperty("display");
            }
            kbSync_ = false;
        }
    }
    { // the last key pressed on the channel (mouse, PC keys, MIDI): a key that is down now and was not before
        static uint8_t down[128] = {};
        static int downChannel = -1, last = -1;
        if (kch != downChannel) { downChannel = kch; std::fill(std::begin(down), std::end(down), uint8_t(0)); }
        for (int n = 0; n < 128; ++n) {
            const uint8_t v = Audio().KeyVelocity(kch, n) > 0;
            if (v && !down[n]) last = n;
            down[n] = v;
        }
        setText("kb-note", last < 0 ? std::string("---") : kTrackerPitch[last % 12] + std::to_string(last / 12 - 1)); // always 3 characters
    }
    setText("i-audio", eng.AudioInfo());

    if (const Pattern* p = st.pattern()) {
        std::snprintf(b, sizeof b, "Piano roll - %s - CH %02d %s", p->name.c_str(), p->channel + 1, eng.ChannelName(p->channel).c_str());
        setText("pr-title", b);
        std::snprintf(b, sizeof b, "%g", p->length / 4);
        setText("pr-bars", b);
    } else setText("pr-title", "Piano roll");

    statTimer_ -= dt;
    { // VOX / CPU meters; a notice takes their place for a moment
        const bool notice = st.noticeTime > 0;
        for (const char* id : {"vox-l", "vox", "cpu-l", "cpu"})
            if (auto* e = doc_->GetElementById(id)) e->SetClass("toff", notice);
        if (auto* e = doc_->GetElementById("stat")) e->SetClass("toff", !notice);
        if (notice) {
            st.noticeTime -= dt;
            setText("stat", st.notice);
            if (st.noticeTime <= 0) statTimer_ = 0;
        } else if (statTimer_ <= 0) {
            statTimer_ = .25;
            const int cpu = int(eng.CpuLoad() * 100 + .5f);
            setText("vox", std::to_string(eng.ActiveVoices()));
            setText("cpu", std::to_string(cpu) + "%");
            if (auto* e = doc_->GetElementById("cpu")) { e->SetClass("warn", cpu > 70 && cpu <= 90); e->SetClass("hot", cpu > 90); }
        }
    }

    const unsigned m = Midi().EventCounter();
    if (m != lastMidi_) { lastMidi_ = m; midiFlash_ = .1; } else midiFlash_ -= dt;
    if (auto* led = doc_->GetElementById("midi-led")) {
        led->SetClass("on", midiFlash_ > 0);
        led->SetClass("dead", !Midi().Ok());
    }
}

void WindowManager::ShowMenu(bool show)
{
    if (Rml::Element* m = doc_->GetElementById("appmenu")) m->SetClass("open", show);
    if (Rml::Element* l = doc_->GetElementById("logo")) l->SetClass("on", show);
}

std::string WindowManager::songName() const
{
    return State().songFile.empty() ? std::string("untitled") : std::filesystem::path(State().songFile).stem().string();
}

void WindowManager::AskQuit()
{
    AppState& st = State();
    if (Dialog().IsOpen()) return;
    if (!Unsaved()) {
        if (!st.confirmExit) { st.quit = true; return; } // Settings: Ask before exit off
        Dialog().Ask("Close Citrux", "Do you want to close Citrux?",
                     {{"Close", [] { State().quit = true; }, DialogButton::Normal, true}, {"Cancel", nullptr, DialogButton::Cancel}});
        return;
    }
    Dialog().Ask("Close Citrux", TrF("Save changes to \"{name}\" before closing?", {{"name", songName()}}),
                 {{"Save",
                   [this, &st] {
                       if (st.songFile.empty()) { closeAfterSave_ = true; SaveSongDialog(); return; } // asks for a name first
                       std::string err;
                       if (SaveSongFile(st.songFile, err)) st.quit = true;
                       else Dialog().Ask("Save failed", err, {{"OK", nullptr, DialogButton::Cancel, true}});
                   },
                   DialogButton::Normal, true},
                  {"Don't save", [] { State().quit = true; }, DialogButton::Danger},
                  {"Cancel", nullptr, DialogButton::Cancel}});
}

/* ------------------------------------------------------------ events */

void WindowManager::ProcessEvent(Rml::Event& e)
{
    AppState& st = State();
    Rml::Element* t = e.GetTargetElement();
    Rml::Element* actEl = t;
    while (actEl && !actEl->HasAttribute("act")) actEl = actEl->GetParentNode();
    const auto [verb, arg] = splitAct(actEl ? actEl->GetAttribute<Rml::String>("act", "") : "");
    const float ratio = dp();
    const Rml::Vector2f mouse(e.GetParameter<float>("mouse_x", 0.f) / ratio, e.GetParameter<float>("mouse_y", 0.f) / ratio);
    auto setTool = [&](const char* prefix) {
        for (Rml::Element* sib = actEl->GetParentNode()->GetFirstChild(); sib; sib = sib->GetNextSibling())
            if (sib->GetAttribute<Rml::String>("act", "").rfind(prefix, 0) == 0) sib->SetClass("on", sib == actEl);
    };

    switch (e.GetId()) {
    case Rml::EventId::Mousedown:
        if (Win* w = winFor(t)) focus(*w);
        st.noteDragChain = st.noteDragIndex = -1; // (a Recorder's or Player's handle sets it again, after this)
        for (Rml::Element* x = t; x; x = x->GetParentNode())
            if (x->HasAttribute("recdrag")) { recDrag_ = true; break; } // the recorder's file icon
        break;

    case Rml::EventId::Click:
        if (verb != "menu" && verb != "newsong") ShowMenu(false); // any other click closes the menu
        if (verb != "instmenu")
            if (Rml::Element* m = doc_->GetElementById("instmenu")) m->SetClass("open", false);
        if (verb != "rackrep")
            if (Rml::Element* m = doc_->GetElementById("rackmenu")) m->SetClass("open", false); // the rack's right-click menu
        for (const char* id : {"prmenu", "mxmenu", "automenu", "kbmenu", "clipsmenu"}) // the windows' menus: the button toggles, any other click closes
            if (Rml::Element* m = doc_->GetElementById(id)) m->SetClass("open", verb == id && !m->IsClassSet("open"));
        if (verb == "songopen") OpenSongDialog();
        else if (verb == "settings") ShowWindow("settings", true);
        else if (verb == "quit") AskQuit(); // as the window's close button: asks to save first
        else if (verb == "songsave") SaveSong();
        else if (verb == "songsaveas") SaveSongDialog();
        else if (verb == "exportwav") ExportWavDialog();
        else if (verb == "about" || verb == "aboutclose") { // the About box: the menu opens it, a click closes it
            ShowMenu(false);
            if (Rml::Element* a = doc_->GetElementById("about")) a->SetClass("open", verb == "about");
            if (verb == "about") setAboutVersion();
        }
        if (verb == "menu") {
            Rml::Element* m = doc_->GetElementById("appmenu");
            ShowMenu(!(m && m->IsClassSet("open")));
        } else if (verb == "newsong") {
            ShowMenu(false);
            Dialog().Ask("New song",
                         Tr("Clear the song, all channels, effects and mixer settings?") +
                             (Unsaved() ? "\n" + Tr("The current song has unsaved changes.") : ""),
                         {{"New song", [] { NewSong(); }, DialogButton::Danger, true}, {"Cancel", nullptr, DialogButton::Cancel}});
        } else if (verb == "sidebar") ToggleSidebar();
        else if (verb == "qzopen") ShowWindow("quantize", true);
        else if (verb == "groovewin") ShowWindow("groove", true);
        else if (verb == "grextract") { // a groove from the pattern's notes, saved as a file (for other patterns)
            Pattern* p = st.pattern();
            Groove g;
            std::string path, err;
            const double base = p && p->groove.on() ? p->groove.base : .25;
            if (!p || p->notes.empty()) st.notify("THE PATTERN HAS NO NOTES");
            else if (!ExtractGroove(p->notes, p->length, base, p->name, g) || !SaveNewGroove(g, path, err)) st.notify(err.empty() ? "NO GROOVE" : err);
            else { ++st.presetRevision; st.notify("GROOVE " + g.name + " SAVED: PICK IT FOR OTHER PATTERNS"); }
        }
        else if (verb == "grcommit") { // the groove into the notes (undoable), then off
            Pattern* p = st.pattern();
            if (!p || !p->groove.on()) st.notify("THE PATTERN HAS NO GROOVE");
            else {
                if (PianoRollView* pv = pianoRoll()) pv->Checkpoint();
                const std::string name = p->groove.name;
                CommitGroove(*p, st.song.grooveAmount);
                st.touch();
                st.notify("GROOVE " + name + " WRITTEN INTO THE NOTES");
            }
        }
        else if (verb == "clip2pl") { // the Audio Clips window: the selected clip onto the playlist, at the playhead
            std::string err;
            const int c = st.clipSel;
            if (c < 0 || !IsClipChannel(c)) st.notify("SELECT AN AUDIO CLIP FIRST (CLICK IT)");
            else if (!SendClipToPlaylist(c, Audio().Position(), err)) st.notify(err);
            else {
                auto smp = Audio().ChannelSample(c);
                st.notify("SENT TO THE PLAYLIST: " + (smp ? smp->name : Audio().ChannelName(c)));
                ShowWindow("playlist", true);
            }
        }
        else if (verb == "clipfade") { // the Audio Clips window: a fade over the waveform's selected range
            std::string err;
            const int c = st.clipSel;
            if (c < 0 || !IsClipChannel(c) || st.clipRangeA < 0) st.notify("SELECT A RANGE FIRST: DRAG ACROSS THE CLIP'S WAVEFORM");
            else if (!FadeClipRange(c, st.clipRangeA, st.clipRangeB, arg == "in", err)) st.notify(err);
            else st.notify(arg == "in" ? "FADED IN" : "FADED OUT");
        }
        else if (verb == "clipnorm") { // the Audio Clips window: the selection (or all of the clip) normalized
            std::string err;
            const int c = st.clipSel;
            if (c < 0 || !IsClipChannel(c)) st.notify("SELECT AN AUDIO CLIP FIRST (CLICK IT)");
            else if (!NormalizeClipRange(c, st.clipRangeA, st.clipRangeB, err)) st.notify(err);
            else st.notify(st.clipRangeA >= 0 ? "SELECTION NORMALIZED" : "CLIP NORMALIZED");
        }
        else if (verb == "clipdelsel") { // the Audio Clips window: the selected range cut out
            std::string err;
            const int c = st.clipSel;
            if (c < 0 || !IsClipChannel(c) || st.clipRangeA < 0) st.notify("SELECT A RANGE FIRST: DRAG ACROSS THE CLIP'S WAVEFORM");
            else if (!DeleteClipRange(c, st.clipRangeA, st.clipRangeB, err)) st.notify(err);
            else { st.clipRangeA = st.clipRangeB = -1; st.notify("SELECTION DELETED"); }
        }
        else if (verb == "prtrim") {
            ShowMenu(false);
            PianoRollView* pv = pianoRoll();
            if (const int n = pv ? pv->Trim() : 0) st.notify(std::to_string(n) + " NOTES MOVED TO THE START");
            else st.notify("NO NOTES IN THE PATTERN");
        }
        else if (verb == "prspread") {
            ShowMenu(false);
            PianoRollView* pv = pianoRoll();
            if (const int n = pv ? pv->Spread() : 0) st.notify(std::to_string(n) + " NOTES SPREAD TO THE END OF THE PATTERN");
            else st.notify("NO NOTES TO SPREAD");
        }
        else if (verb == "pradapt") {
            ShowMenu(false);
            PianoRollView* pv = pianoRoll();
            double step = 0;
            if (const int n = pv ? pv->Adapt(&step) : 0) {
                static const std::pair<double, const char*> names[] = {{2, "1/2"}, {1.5, "1/4 D"}, {1, "1/4"}, {.75, "1/8 D"}, {2. / 3, "1/4 T"}, {.5, "1/8"},
                    {.375, "1/16 D"}, {1. / 3, "1/8 T"}, {.25, "1/16"}, {.1875, "1/32 D"}, {1. / 6, "1/16 T"}, {.125, "1/32"}, {1. / 12, "1/32 T"}, {.0625, "1/64"}};
                std::string g = "AN EXACT FIT";
                for (const auto& [b, nm] : names) if (std::fabs(b - step) < 1e-9) g = std::string(nm);
                st.notify(std::to_string(n) + " NOTES ADAPTED, STEP " + g);
            } else st.notify("NO NOTES TO ADAPT");
        }
        else if (verb == "prkeepsel") {
            ShowMenu(false);
            if (PianoRollView* pv = pianoRoll(); pv && pv->HasSelection()) {
                const int n = pv->KeepSelection();
                st.notify(std::to_string(n) + " NOTES KEPT, MOVED TO THE START");
            } else st.notify("SELECT NOTES FIRST (CTRL+DRAG, SHIFT+CLICK)");
        }
        else if (verb == "autonest") { // automation below the playlist's tracks
            st.autoNested = !st.autoNested;
            if (st.autoNested) ShowWindow("playlist", true);
        }
        else if (verb == "midisave") {
            ShowMenu(false);
            const Pattern* p = st.song.findPattern(st.currentPattern);
            if (!p) st.notify("NO PATTERN IN THE PIANO ROLL");
            else if (p->notes.empty()) st.notify("THE PATTERN HAS NO NOTES");
            else { st.presetDialog = "midisave"; st.presetDir = PresetRoot() + "/midi"; }
        }
        else if (verb == "blocksave") {
            if (!st.song.findPattern(st.currentPattern)) st.notify("NO PATTERN IN THE PIANO ROLL");
            else { st.presetDialog = "blocksave"; st.presetDir = PresetRoot() + "/block"; }
        }
        else if (verb == "metro") Audio().SetMetronome(!Audio().Metronome());
        else if (verb == "addbus") AddSendBus();
        else if (verb == "delbus") {
            if (Audio().Buses() > 0)
                Dialog().Ask("Remove send bus", TrF("Remove BUS {n} and its effects? Sends to it are switched off.", {{"n", std::to_string(Audio().Buses())}}),
                             {{"Remove", [] { RemoveSendBus(); }, DialogButton::Danger, true}, {"Cancel", nullptr, DialogButton::Cancel}});
        }
        else if (verb == "win") ToggleWindow(arg);
        else if (verb == "close") ShowWindow(arg, false);
        else if (verb == "show") ShowWindow(arg, true); // open, or bring to the front (never closes)
        else if (verb == "play") TogglePlay();
        else if (verb == "playstop") { if (Audio().Playing()) Stop(); else Audio().Play(); } // the toolbar's one transport button
        else if (verb == "stop") Stop();
        else if (verb == "rec") ToggleRecord();
        else if (verb == "mode") SetSongMode(arg == "toggle" ? !State().songMode : arg == "song");
        else if (verb == "sfopen") OpenSoundFontDialog();
        else if (verb == "panic") Audio().Panic();
        else if (verb == "ch") StepChannel(arg == "+" ? 1 : -1);
        else if (verb == "oct") SetOctave(st.octave + (arg == "+" ? 1 : -1));
        else if (verb == "kbrec") Audio().LooperCommand(Engine::kLoopRec);
        else if (verb == "kbplay") Audio().LooperCommand(Engine::kLoopPlayStop);
        else if (verb == "kbclear") { Audio().LooperCommand(Engine::kLoopClear); st.notify("RECORDING CLEARED"); }
        else if (verb == "kblen") { st.recLen = std::clamp(st.recLen + (arg == "+" ? 1 : -1), 1, 256); SaveSession(); }
        else if (verb == "kbdump") {
            const std::string pat = st.pattern() ? st.pattern()->name : "";
            if (pat.empty()) st.notify("NO PATTERN");
            else
                Dialog().AskNumber("Dump play history", "The notes you played in the last ... minutes into the pattern " + pat + " (after its notes):", dumpMinutes_, 1, 120,
                                   [this](int m) {
                                       dumpMinutes_ = m;
                                       std::string msg;
                                       if (PianoRollView* pv = pianoRoll()) pv->Checkpoint(); // undoable
                                       DumpPlayHistory(m, msg);
                                       State().notify(msg);
                                       ShowWindow("pianoroll", true);
                                   });
        }
        else if (verb == "kbopt") { // the recorder's options (the ☰ menu's checkboxes)
            bool& o = arg == "first" ? st.recFirst : arg == "auto" ? st.recAuto : arg == "loop" ? st.recLoop : st.recOverdub;
            o = !o;
            SaveSession();
        }
        else if (verb == "kbauto") { // off: the keys stay on the channel selected now (the dropdown changes it)
            SetKeyboardTarget(!st.kbAuto, st.kbAuto ? st.channel : st.kbChannel);
            SaveSession();
        }
        else if (verb == "vel" && !arg.empty()) st.velocity = std::clamp(st.velocity + (arg == "+" ? 5 : -5), 1, 127);
        else if (verb == "hold") {
            hold_ = !hold_;
            if (Rml::Element* m = doc_->GetElementById("kb-hold")) m->SetClass("on", hold_); // the menu item's checkbox
            Audio().Controller(KeyboardChannel(), 64, hold_ ? 127 : 0);
        } else if (verb == "tool") {
            st.playlistTool = arg == "erase" ? EditTool::Erase : arg == "mute" ? EditTool::Mute : EditTool::Draw;
            setTool("tool:");
        } else if (verb == "zoom") {
            if (auto* pl = playlist()) pl->Zoom(arg == "in" ? 1.4f : 1 / 1.4f);
        } else if (verb == "prtool") {
            st.pianoTool = arg == "erase" ? EditTool::Erase : EditTool::Draw;
            setTool("prtool:");
        } else if (verb == "przoom") {
            if (auto* pr = pianoRoll()) pr->Zoom(arg == "in" ? 1.4f : 1 / 1.4f);
        } else if (verb == "prbars") {
            if (Pattern* p = st.pattern()) { p->length = std::clamp(p->length + (arg == "+" ? 4 : -4), 4.0, 256.0); st.touch(); }
        } else if (verb == "quantize") {
            if (auto* pr = pianoRoll()) pr->Quantize();
        } else if (verb == "patclone") clonePattern();
        else if (verb == "patdel") {
            if (const Pattern* p = st.pattern()) {
                int clips = 0;
                for (const Clip& c : st.song.clips) clips += c.patternId == p->id;
                Dialog().Ask("Delete pattern",
                             "Delete pattern \"" + p->name + "\"" + (clips ? " and its " + std::to_string(clips) + " clip" + (clips > 1 ? "s" : "") + " in the playlist" : "") + "?",
                             {{"Delete", [this] { deletePattern(); }, DialogButton::Danger, true}, {"Cancel", nullptr, DialogButton::Cancel}});
            }
        }
        break;

    case Rml::EventId::Dblclick:
        if (verb == "move") {
            Win& w = wins_[arg];
            if (w.maximized) { w.x = w.rx; w.y = w.ry; w.w = w.rw; w.h = w.rh; }
            else { w.rx = w.x; w.ry = w.y; w.rw = w.w; w.rh = w.h; w.x = w.y = 0; w.w = workspace_->GetClientWidth() / ratio; w.h = workspace_->GetClientHeight() / ratio; }
            w.maximized = !w.maximized;
            applyRect(w);
        }
        break;

    case Rml::EventId::Dragstart:
        dragM0_ = mouse;
        if (verb == "move" || verb == "resize") {
            dragWin_ = &wins_[arg];
            drag_ = verb == "move" ? Drag::Move : Drag::Resize;
            dragA_ = verb == "move" ? dragWin_->x : dragWin_->w;
            dragB_ = verb == "move" ? dragWin_->y : dragWin_->h;
        } else if (verb == "tempo") {
            drag_ = Drag::Tempo;
            dragA_ = float(st.song.bpm);
        }
        break;

    case Rml::EventId::Drag: {
        if (recDrag_ || st.noteDragChain >= 0) { // the recording follows the mouse (onto the piano roll)
            const float mx = e.GetParameter<float>("mouse_x", 0.f), my = e.GetParameter<float>("mouse_y", 0.f);
            recX_ = mx;
            recY_ = my;
            if (Rml::Element* g = doc_->GetElementById("dragghost")) {
                Effect* src = st.noteDragChain >= 0 ? Audio().Fx(st.noteDragChain, st.noteDragIndex) : nullptr;
                const auto* rf = dynamic_cast<RecorderFx*>(src);
                const auto* pf = dynamic_cast<PlayerFx*>(src);
                const size_t n = pf ? pf->GetNotes().size() : (rf ? rf->EventCount() : Audio().LooperCount()) / 2;
                g->SetInnerRML(std::to_string(n) + " notes");
                g->SetClass("on", true);
                g->SetProperty("left", std::to_string(int(mx + 14)) + "px");
                g->SetProperty("top", std::to_string(int(my + 8)) + "px");
            }
            break;
        }
        const Rml::Vector2f d = mouse - dragM0_;
        if (drag_ == Drag::Move && dragWin_) {
            const float W = workspace_->GetClientWidth() / ratio, H = workspace_->GetClientHeight() / ratio;
            dragWin_->x = std::clamp(dragA_ + d.x, 40 - dragWin_->w, W - 40);
            dragWin_->y = std::clamp(dragB_ + d.y, 0.f, H - 20);
            dragWin_->maximized = false;
            applyRect(*dragWin_);
        } else if (drag_ == Drag::Resize && dragWin_) {
            dragWin_->w = std::max(dragWin_->minW, dragA_ + d.x);
            dragWin_->h = std::max(dragWin_->minH, dragB_ + d.y);
            applyRect(*dragWin_);
        } else if (drag_ == Drag::Tempo) {
            st.song.bpm = std::clamp(std::round(dragA_ - d.y / 2), 20.f, 400.f);
            if (auto* b = doc_->GetElementById("bpm")) b->SetInnerRML(std::to_string(int(st.song.bpm)));
        }
        break;
    }
    case Rml::EventId::Dragend:
        if (recDrag_) {
            recDrag_ = false;
            if (Rml::Element* g = doc_->GetElementById("dragghost")) g->SetClass("on", false);
            dropRecording();
            break;
        }
        if (st.noteDragChain >= 0) {
            if (Rml::Element* g = doc_->GetElementById("dragghost")) g->SetClass("on", false);
            dropNoteFx();
            break;
        }
        drag_ = Drag::None;
        dragWin_ = nullptr;
        break;

    case Rml::EventId::Mousescroll: {
        const int d = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
        if (verb == "tempo") {
            st.song.bpm = std::clamp(st.song.bpm + d, 20.0, 400.0);
            if (auto* b = doc_->GetElementById("bpm")) b->SetInnerRML(std::to_string(int(st.song.bpm)));
            e.StopPropagation();
        } else if (t->GetId() == "vel") { st.velocity = std::clamp(st.velocity + d * 5, 1, 127); e.StopPropagation(); }
        else if (t->GetId() == "oct" || t->GetId() == "tb-oct") { SetOctave(st.octave + d); e.StopPropagation(); }
        else if (t->GetId() == "kb-len") { st.recLen = std::clamp(st.recLen + d, 1, 256); SaveSession(); e.StopPropagation(); }
        else if (t->GetId() == "ch-num" || t->GetId() == "ch-preset") { StepChannel(-d); e.StopPropagation(); }
        break;
    }

    case Rml::EventId::Change: {
        const std::string id = t->GetId();
        const Rml::String v = e.GetParameter<Rml::String>("value", "");
        if (id == "midi-route") Midi().route = v == "multi" ? MidiIn::Route::Multi : MidiIn::Route::Follow;
        else if (id == "kb-target") { // the instrument the keys play (Auto-switch off)
            if (!kbSync_ && !v.empty()) { SetKeyboardTarget(false, std::atoi(v.c_str())); SaveSession(); }
        }
        else if (id == "pl-snap") st.snap = std::atof(v.c_str());
        else if (id == "pr-snap") st.pianoSnap = std::atof(v.c_str());
        else if (id == "pr-groove") {
            Pattern* p = st.pattern();
            std::string err;
            if (syncingGroove_ || v == "*" || !p) {}
            else if (!AssignGroove(*p, v, err)) st.notify(err);
            else st.notify(p->groove.on() ? "GROOVE " + p->groove.name : "NO GROOVE");
        }
        else if (id == "pl-pat" || id == "pr-pat") {
            if (v == "new") {
                Pattern& p = st.song.addPattern(st.channel);
                st.selectPattern(p.id);
            } else if (!v.empty() && std::atoi(v.c_str()) != st.currentPattern) st.selectPattern(std::atoi(v.c_str()));
        } else if (id == "pr-ch") {
            Pattern* p = st.pattern();
            const int ch = std::atoi(v.c_str());
            if (p && !v.empty() && ch != p->channel) {
                p->channel = std::clamp(ch, 0, kChannels - 1);
                SelectChannel(p->channel);
                st.touch();
            }
        }
        break;
    }
    default: break;
    }
}

} // namespace daw
