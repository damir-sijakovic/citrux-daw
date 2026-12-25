#include "ui/BrowserPanel.h"
#include "AppState.h"
#include "Locale.h"
#include "ui/DrumPadsView.h"
#include "ui/PlayerView.h"
#include "ui/NvgView.h"
#include "Presets.h"
#include "audio/Engine.h"
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <algorithm>
#include <functional>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>

namespace daw {

namespace fs = std::filesystem;

namespace {
std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}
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
std::string fileName(const std::string& p) { return fs::path(p).filename().string(); }
std::string sizeStr(uintmax_t b)
{
    char s[32];
    if (b >= (1u << 20)) std::snprintf(s, sizeof s, "%.1f MB", b / 1048576.0);
    else std::snprintf(s, sizeof s, "%.0f KB", b / 1024.0);
    return s;
}
} // namespace

void BrowserPanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    tree_ = doc->GetElementById("tree");
    for (auto id : {Rml::EventId::Mousedown, Rml::EventId::Click, Rml::EventId::Change})
        doc->GetElementById("browser")->AddEventListener(id, this);
    doc->AddEventListener(Rml::EventId::Mousemove, this); // dragging a preset out of the browser
    doc->AddEventListener(Rml::EventId::Mouseup, this);
    std::error_code ec;
    for (const char* d : {"instrument/hexwave", "instrument/fm", "instrument/wavetable", "instrument/mono", "instrument/drumsynth", "effect", "midi", "block", "groove"})
        fs::create_directories(fs::path(PresetRoot()) / d, ec);
    for (const char* d : {"instrument", "effect", "midi", "block", "groove"}) openPresetDirs_.insert(d);
    RescanFiles();
    scanPresets();
}

// resources/presets as a tree: instrument, effect, midi first, then folders before files, by name
void BrowserPanel::scanPresets()
{
    presets_.clear();
    std::error_code ec;
    // the shipped presets, then the user's (~/Documents/citrux-files/presets) under "my presets"
    const fs::path user = fs::path(UserFilesDir()) / "presets";
    const bool hasUser = fs::is_directory(user, ec);
    if (hasUser) presets_.push_back({user.string(), "my presets", "my presets", true, 0});
    for (const auto& [root, prefix] : {std::pair<fs::path, std::string>{PresetRoot(), ""}, {user, "my presets/"}}) {
        if (!prefix.empty() && !hasUser) continue;
        for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const bool dir = it->is_directory(ec);
            const std::string ext = lower(it->path().extension().string());
            if (!dir && ext != ".preset" && ext != ".mid" && ext != ".midi" && ext != ".block" && ext != ".groove") continue;
            const std::string rel = prefix + fs::relative(it->path(), root, ec).generic_string();
            presets_.push_back({it->path().string(), rel, it->path().filename().string(), dir, it.depth() + (prefix.empty() ? 0 : 1)});
        }
        ec.clear();
    }
    auto rank = [](const std::string& rel) {
        const std::string top = rel.substr(0, rel.find('/'));
        return top == "instrument" ? 0 : top == "effect" ? 1 : top == "midi" ? 2 : top == "block" ? 3 : top == "groove" ? 4 : top == "my presets" ? 6 : 5;
    };
    // sort by path, folders before files at each level
    std::sort(presets_.begin(), presets_.end(), [&](const PresetFile& a, const PresetFile& b) {
        if (rank(a.rel) != rank(b.rel)) return rank(a.rel) < rank(b.rel);
        const auto pa = fs::path(a.rel), pb = fs::path(b.rel);
        auto ia = pa.begin(), ib = pb.begin();
        for (; ia != pa.end() && ib != pb.end(); ++ia, ++ib) {
            if (*ia == *ib) continue;
            const bool aLast = std::next(ia) == pa.end(), bLast = std::next(ib) == pb.end();
            const bool aDir = !aLast || a.dir, bDir = !bLast || b.dir;
            if (aDir != bDir) return aDir;
            return lower(ia->string()) < lower(ib->string());
        }
        return ia == pa.end() && ib != pb.end();
    });
}

void BrowserPanel::RescanFiles()
{
    samples_.clear();
    std::error_code ec;
    // the shipped samples, then the user's (~/Documents/citrux-files/samples) as "my samples/..."
    for (const auto& [sdir, prefix] : {std::pair<fs::path, std::string>{fs::path(State().root) / "resources" / "samples", ""},
                                       {fs::path(UserFilesDir()) / "samples", "my samples"}}) {
        for (auto it = fs::recursive_directory_iterator(sdir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const std::string ext = lower(it->path().extension().string());
            if (!it->is_regular_file(ec) || (ext != ".wav" && ext != ".flac" && ext != ".ogg")) continue;
            std::string dir = fs::relative(it->path().parent_path(), sdir, ec).generic_string();
            if (dir.empty() || dir == ".") dir = prefix.empty() ? "/" : prefix;
            else if (!prefix.empty()) dir = prefix + "/" + dir;
            samples_.push_back({it->path().string(), dir, it->path().filename().string()});
        }
        ec.clear();
    }
    std::sort(samples_.begin(), samples_.end(), [](const SampleFile& a, const SampleFile& b) {
        return a.dir != b.dir ? a.dir < b.dir : lower(a.name) < lower(b.name);
    });
}

void BrowserPanel::Update()
{
    const AppState& st = State();
    if (auto* b = doc_->GetElementById("smp-play")) { // play / stop, only on the Samples tab
        const bool on = Audio().Previewing();
        if (on != shownPreview_) {
            shownPreview_ = on;
            b->SetClass("on", on);
            if (auto* icon = b->GetFirstChild()) { icon->SetAttribute("kind", on ? "stop" : "play"); if (auto* v = dynamic_cast<NvgView*>(icon)) v->MarkDirty(); }
        }
        const bool want = tab_ == "samples";
        if (int(want) != shownPlayTab_) {
            shownPlayTab_ = int(want);
            if (want) b->RemoveProperty("display");
            else b->SetProperty("display", "none");
        }
    }
    auto smp = Audio().ChannelSample(st.channel);
    const std::string instrument = smp ? smp->path : Audio().ChannelName(st.channel);
    if (st.sfRevision != lastSfRev_) { lastSfRev_ = st.sfRevision; lastChannel_ = -1; }
    if (st.presetRevision != lastPresetRev_) { // a preset was saved: list it, show its folder
        lastPresetRev_ = st.presetRevision;
        scanPresets();
        if (!st.filePath.empty())
            for (fs::path d = fs::relative(fs::path(st.filePath).parent_path(), PresetRoot()); !d.empty() && d != "."; d = d.parent_path())
                openPresetDirs_.insert(d.generic_string());
        if (tab_ == "presets") render();
    }
    if (st.channel != lastChannel_ || instrument != lastInstrument_) {
        if (smp) // open the folder of the channel's sample
            for (const SampleFile& f : samples_)
                if (f.path == smp->path && f.dir != "/")
                    for (fs::path d = f.dir; !d.empty(); d = d.parent_path()) openDirs_.insert(d.generic_string());
        lastChannel_ = st.channel;
        lastInstrument_ = instrument;
        render();
        updateInfo();
    }
}

void BrowserPanel::updateInfo()
{
    Engine& eng = Audio();
    const AppState& st = State();
    auto set = [&](const char* id, const std::string& v) { if (auto* e = doc_->GetElementById(id)) e->SetInnerRML(esc(v)); };
    auto setName = [&](const char* id, const std::string& v) { if (auto* e = doc_->GetElementById(id)) e->SetInnerRML(NoTr(esc(v))); }; // a file name: not translated
    char d[64];
    if (tab_ == "samples") {
        auto s = eng.ChannelSample(st.channel);
        set("i-l2", "Len");
        set("i-l3", "Fmt");
        if (!picked_.empty() && pickedRate_ > 0) { // the selected sample (click), not loaded anywhere yet
            set("i-hdr", "SAMPLE");
            setName("i-file", fileName(picked_));
            std::snprintf(d, sizeof d, "%.3f s", double(pickedFrames_) / pickedRate_);
            set("i-size", d);
            std::snprintf(d, sizeof d, "%dk %s", (pickedRate_ + 500) / 1000, pickedChannels_ == 2 ? "ST" : "M");
            set("i-presets", d);
        } else {
            set("i-hdr", "CHANNEL SAMPLE");
            setName("i-file", s ? fileName(s->path) : "- (SoundFont channel)");
            if (s) std::snprintf(d, sizeof d, "%.3f s", s->Seconds());
            set("i-size", s ? d : "-");
            if (s) std::snprintf(d, sizeof d, "%dk %s", (s->rate + 500) / 1000, s->channels == 2 ? "ST" : "M");
            set("i-presets", s ? d : "-");
        }
    } else { // the selected channel's instrument
        const std::string path = eng.ChannelSoundFont(st.channel);
        std::error_code ec;
        set("i-hdr", "CHANNEL INSTRUMENT");
        set("i-l2", "Size");
        set("i-l3", "Pres");
        setName("i-file", !path.empty() ? fileName(path) : eng.ChannelName(st.channel));
        set("i-size", path.empty() ? "-" : sizeStr(fs::file_size(path, ec)));
        set("i-presets", path.empty() ? "-" : std::to_string(eng.Presets(st.channel).size()));
    }
    std::snprintf(d, sizeof d, "CH %02d", st.channel + 1);
    set("i-dest", d);
}

void BrowserPanel::render()
{
    if (!tree_) return;
    Engine& eng = Audio();
    const AppState& st = State();
    const std::string q = lower(query_);
    std::string rml;
    rml.reserve(64 * 1024);

    if (tab_ == "presets") { // resources/presets: drag a file onto the Instrument / Effects window or the piano roll
        auto visible = [&](const PresetFile& f) { // its folders are open (a search shows every match)
            if (!q.empty()) return true;
            for (fs::path d = fs::path(f.rel).parent_path(); !d.empty(); d = d.parent_path())
                if (!openPresetDirs_.count(d.generic_string())) return false;
            return true;
        };
        auto matches = [&](const PresetFile& f) { // a folder matches when a file under it does
            if (q.empty()) return true;
            if (!f.dir) return lower(f.name).find(q) != std::string::npos;
            for (const PresetFile& g : presets_)
                if (!g.dir && g.rel.rfind(f.rel + "/", 0) == 0 && lower(g.name).find(q) != std::string::npos) return true;
            return false;
        };
        for (const PresetFile& f : presets_) {
            if (!visible(f) || !matches(f)) continue;
            const std::string pad = "<span class=\"ind\" style=\"width: " + std::to_string(f.depth * 10) + "dp;\"/>";
            if (f.dir) {
                const bool open = !q.empty() || openPresetDirs_.count(f.rel);
                int n = 0;
                for (const PresetFile& g : presets_) n += !g.dir && g.rel.rfind(f.rel + "/", 0) == 0;
                rml += "<div class=\"row cat\" pdir=\"" + esc(f.rel) + "\">" + pad + "<span class=\"tw\">" + (open ? "▾" : "▸") +
                       "</span><div class=\"ic ic-cat" + (open ? " open" : "") + "\"/><span class=\"nm\">" +
                       NoTr(esc(f.rel == "instrument/wavetable" ? std::string("effect") : f.name)) + // (the plain Wavetable synth is now called Effect)
                       "</span><span class=\"mt\">" + std::to_string(n) + "</span></div>";
            } else {
                const std::string top = lower(fs::path(f.path).extension().string()) == ".groove" ? "groove" : f.rel.substr(0, f.rel.find('/')); // (the user's grooves too)
                const char* icon = top == "midi" || top == "groove" ? "ic-preset" : top == "effect" ? "ic-plugin" : top == "block" ? "ic-cat" : "ic-wav";
                rml += "<div class=\"row\" pfile=\"" + esc(f.path) + "\" pkind=\"" + esc(top) + "\" title=\"Drag onto the " +
                       (top == "midi" || top == "groove" ? "piano roll" : top == "effect" ? "Effects window" : top == "block" ? "playlist" : "Instrument window") + "\">" + pad +
                       "<span class=\"tw\"/><div class=\"ic " + icon + "\"/><span class=\"nm\">" + NoTr(esc(fs::path(f.name).stem().string())) + "</span></div>";
            }
        }
        if (presets_.empty()) rml = "<div class=\"row empty\"><span class=\"tw\"/><span class=\"nm\">resources/presets is empty</span></div>";
    } else if (tab_ == "samples") {
        auto smp = eng.ChannelSample(st.channel);
        const std::string cur = smp ? smp->path : std::string();
        // a tree: each folder by its own name, indented under its parent; its subfolders, then its files
        auto hit = [&](const SampleFile& f) { return q.empty() || lower(f.name).find(q) != std::string::npos; };
        auto under = [](const std::string& dir, const std::string& folder) { // dir is folder or inside it
            return dir == folder || dir.rfind(folder + "/", 0) == 0;
        };
        std::set<std::string> folders; // every folder and its parents ("/" = files at the top)
        for (const SampleFile& f : samples_)
            if (f.dir != "/")
                for (fs::path d = f.dir; !d.empty(); d = d.parent_path()) folders.insert(d.generic_string());
        auto fileRow = [&](const SampleFile& f, int depth) {
            const bool isCur = f.path == cur, isSel = picked_.empty() ? isCur : f.path == picked_;
            std::error_code ec;
            rml += std::string("<div class=\"row") + (isCur ? " cur" : "") + (isSel ? " sel" : "") + "\" smp=\"" + esc(f.path) + "\" title=\"" +
                   esc(f.path) + "\"><span class=\"ind\" style=\"width: " + std::to_string(depth * 10) + "dp;\"/><span class=\"tw\"/><div class=\"ic ic-wav" + (isCur ? " cur" : "") +
                   "\"/><span class=\"nm\">" + NoTr(esc(f.name)) + "</span><span class=\"mt\">" + sizeStr(fs::file_size(f.path, ec)) + "</span></div>";
        };
        std::function<void(const std::string&, int)> folder = [&](const std::string& dir, int depth) {
            int n = 0;
            for (const SampleFile& f : samples_) n += under(f.dir, dir) && hit(f);
            if (!n) return;
            const bool open = !q.empty() || openDirs_.count(dir);
            rml += "<div class=\"row cat\" folder=\"" + esc(dir) + "\"><span class=\"ind\" style=\"width: " + std::to_string(depth * 10) +
                   "dp;\"/><span class=\"tw\">" + (open ? "▾" : "▸") + "</span><div class=\"ic ic-cat" + (open ? " open" : "") +
                   "\"/><span class=\"nm\">" + NoTr(esc(fs::path(dir).filename().string())) + "</span><span class=\"mt\">" + std::to_string(n) + "</span></div>";
            if (!open) return;
            for (const std::string& sub : folders)
                if (fs::path(sub).parent_path().generic_string() == dir) folder(sub, depth + 1);
            for (const SampleFile& f : samples_)
                if (f.dir == dir && hit(f)) fileRow(f, depth + 1);
        };
        for (const std::string& top : folders)
            if (fs::path(top).parent_path().empty()) folder(top, 0);
        for (const SampleFile& f : samples_)
            if (f.dir == "/" && hit(f)) fileRow(f, 0);
        if (samples_.empty()) rml += "<div class=\"row empty\"><span class=\"tw\"/><span class=\"nm\">no .wav in resources/samples</span></div>";
    }
    tree_->SetInnerRML(rml);
}

void BrowserPanel::SetTab(const std::string& tab)
{
    tab_ = tab == "samples" ? tab : "presets";
    if (Rml::Element* tabs = doc_->GetElementById("tabs"))
        for (int i = 0; i < tabs->GetNumChildren(); ++i) {
            Rml::Element* b = tabs->GetChild(i);
            b->SetClass("on", b->GetAttribute<Rml::String>("f", "") == tab_);
        }
    if (auto* el = doc_->GetElementById("browser-title"))
        el->SetInnerRML(tab_ == "samples" ? "Browser - Samples" : "Browser - Presets");
    if (tab_ == "samples") RescanFiles();
    else scanPresets();
    render();
    updateInfo();
}

void BrowserPanel::ProcessEvent(Rml::Event& e)
{
    Rml::Element* t = e.GetTargetElement();
    switch (e.GetId()) {
    case Rml::EventId::Mousemove:
        if (!dragPath_.empty()) {
            const float x = e.GetParameter<float>("mouse_x", 0.f), y = e.GetParameter<float>("mouse_y", 0.f);
            if (!dragging_ && std::abs(x - dragX_) + std::abs(y - dragY_) > 5) {
                dragging_ = true;
                if (Rml::Element* g = doc_->GetElementById("dragghost")) {
                    g->SetInnerRML(esc(fs::path(dragPath_).stem().string()));
                    g->SetClass("on", true);
                }
            }
            if (dragging_)
                if (Rml::Element* g = doc_->GetElementById("dragghost")) {
                    g->SetProperty("left", std::to_string(int(x + 14)) + "px");
                    g->SetProperty("top", std::to_string(int(y + 8)) + "px");
                }
        }
        break;
    case Rml::EventId::Mouseup:
        State().dropX = e.GetParameter<float>("mouse_x", 0.f); // a block lands where it was dropped
        State().dropY = e.GetParameter<float>("mouse_y", 0.f);
        if (dragging_) drop(t);
        else if (!pendingPick_.empty()) pick(pendingPick_); // a click selects; loading is a drag onto a channel
        pendingPick_.clear();
        endDrag();
        break;
    case Rml::EventId::Mousedown: {
        Rml::Element* row = t;
        while (row && row != tree_ && !row->IsClassSet("row")) row = row->GetParentNode();
        if (!row || row == tree_) return;
        if (row->HasAttribute("pdir")) {
            const std::string dir = row->GetAttribute<Rml::String>("pdir", "");
            if (openPresetDirs_.count(dir)) openPresetDirs_.erase(dir); else openPresetDirs_.insert(dir);
            render();
        } else if (row->HasAttribute("pfile")) { // the start of a drag
            endDrag();
            dragPath_ = row->GetAttribute<Rml::String>("pfile", "");
            dragKind_ = row->GetAttribute<Rml::String>("pkind", "");
            dragX_ = e.GetParameter<float>("mouse_x", 0.f);
            dragY_ = e.GetParameter<float>("mouse_y", 0.f);
            e.StopPropagation();
        } else if (row->HasAttribute("folder")) {
            const std::string dir = row->GetAttribute<Rml::String>("folder", "");
            if (openDirs_.count(dir)) openDirs_.erase(dir); else openDirs_.insert(dir);
            render();
        } else if (row->HasAttribute("smp")) {
            // double-click = hear it (the play button / PANIC stops it). Counted here: the first click
            // selects the sample, which rebuilds the list, so the two clicks never land on the same element
            const std::string path = row->GetAttribute<Rml::String>("smp", "");
            const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (path == lastSamplePress_ && now - lastPressTime_ < .4) {
                std::string err;
                if (!Audio().PlayPreview(path, err)) State().notify(err);
                else State().notify("PREVIEW " + fs::path(path).stem().string());
                lastSamplePress_.clear();
            } else {
                lastSamplePress_ = path;
                lastPressTime_ = now;
                // a click (no drag) selects it on release (the play button plays it); a drag onto a channel
                // or the Instrument window loads it there, onto the playlist makes an Audio Clip
                endDrag();
                dragPath_ = path;
                dragKind_ = "sample";
                dragX_ = e.GetParameter<float>("mouse_x", 0.f);
                dragY_ = e.GetParameter<float>("mouse_y", 0.f);
                pendingPick_ = path;
            }
        }
        break;
    }
    case Rml::EventId::Change:
        if (t->GetId() == "search") {
            query_ = e.GetParameter<Rml::String>("value", "");
            render();
        }
        break;
    case Rml::EventId::Click:
        if (t->GetId() == "collapse-all") { openDirs_.clear(); openPresetDirs_.clear(); render(); break; }
        for (Rml::Element* x = t; x; x = x->GetParentNode())
            if (x->GetId() == "smp-play") { togglePreview(); return; }
        if (t->HasAttribute("f")) SetTab(t->GetAttribute<Rml::String>("f", "presets"));
        break;
    default: break;
    }
}

void BrowserPanel::pick(const std::string& path)
{
    picked_ = path;
    std::string err;
    if (auto s = LoadWav(path, err)) { pickedFrames_ = int(s->frames); pickedRate_ = s->rate; pickedChannels_ = s->channels; }
    else { pickedFrames_ = pickedRate_ = pickedChannels_ = 0; State().notify(err); }
    render();
    updateInfo();
}

// the play button: the selected sample (none selected: the channel's), or stop what plays
void BrowserPanel::togglePreview()
{
    Engine& eng = Audio();
    if (eng.Previewing()) { eng.StopPreview(); return; }
    std::string path = picked_;
    if (path.empty())
        if (auto s = eng.ChannelSample(State().channel)) path = s->path;
    if (path.empty()) { State().notify("CLICK A SAMPLE FIRST"); return; }
    std::string err;
    if (!eng.PlayPreview(path, err)) State().notify(err);
}

void BrowserPanel::endDrag()
{
    dragPath_.clear();
    dragging_ = false;
    if (Rml::Element* g = doc_->GetElementById("dragghost")) g->SetClass("on", false);
}

// A preset dropped: an instrument preset on the Instrument window, an effect preset on the
// Effects window, a MIDI file on the piano roll (or on a Player effect: its notes). Each loads into the selected channel / pattern.
void BrowserPanel::drop(Rml::Element* target)
{
    std::string win;
    for (Rml::Element* x = target; x; x = x->GetParentNode())
        if (x->IsClassSet("win")) { win = x->GetId(); break; }
    AppState& st = State();
    if (dragKind_ == "midi") // a MIDI file on a Player (Effects window): its notes
        if (PlayerView* pv = PlayerViewAt(target)) {
            std::string err;
            if (!LoadPlayerMidi(*pv->Target(), dragPath_, err)) st.notify(err);
            else { st.touch(); st.notify("PLAYER: " + fs::path(dragPath_).stem().string()); }
            return;
        }
    if (dragKind_ == "sample" && (win == "win-instrument" || win == "win-channels")) {
        // a sample on the Instrument window: into the selected channel; on a Channel rack row: into that
        // channel (a Sampler, or a Slicer slices it, an Audio Clip keeps its settings)
        int ch = win == "win-instrument" ? st.channel : -1;
        for (Rml::Element* x = target; x && ch < 0; x = x->GetParentNode())
            if (x->IsClassSet("crow")) ch = std::atoi(x->GetId().c_str() + 4); // "crow<n>"
        if (ch < 0 || ch >= kChannels) { st.notify("DROP SAMPLES ON A CHANNEL, THE INSTRUMENT WINDOW OR THE PLAYLIST"); return; }
        UseChannel(ch);
        if (win == "win-instrument" && Audio().IsDrumSampler(ch)) // a Drum Sampler: onto the pad under the mouse
            if (const int pad = DrumPadsView::PadAtWindow(target, st.dropX, st.dropY); pad >= 0) st.drumPad = pad;
        if (AssignSample(ch, dragPath_)) {
            st.selectChannel(ch);
            st.touch();
            st.notify("SAMPLE: " + fs::path(dragPath_).filename().string() + " -> CH " + std::to_string(ch + 1));
        }
        return;
    }
    const std::string want = dragKind_ == "midi" || dragKind_ == "groove" ? "win-pianoroll" : dragKind_ == "effect" ? "win-effects"
                             : dragKind_ == "block" || dragKind_ == "sample" ? "win-playlist" : "win-instrument";
    if (win != want) {
        st.notify(dragKind_ == "midi" ? "DROP MIDI ON THE PIANO ROLL" : dragKind_ == "groove" ? "DROP GROOVES ON THE PIANO ROLL" : dragKind_ == "effect" ? "DROP EFFECT PRESETS ON THE EFFECTS WINDOW"
                  : dragKind_ == "block" ? "DROP BLOCKS ON THE PLAYLIST" : dragKind_ == "sample" ? "DROP SAMPLES ON THE PLAYLIST, A CHANNEL OR THE INSTRUMENT WINDOW"
                  : "DROP INSTRUMENT PRESETS ON THE INSTRUMENT WINDOW");
        return;
    }
    st.fileKind = dragKind_ == "midi" ? "midi" : dragKind_ == "groove" ? "grooveload" : dragKind_ == "effect" ? "fxload" : dragKind_ == "block" ? "block" : dragKind_ == "sample" ? "clipsample" : "instload";
    st.filePath = dragPath_;
}

} // namespace daw
