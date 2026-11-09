#include "ui/BrowserPanel.h"
#include "AppState.h"
#include "audio/Engine.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <algorithm>
#include <cctype>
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
    RescanFiles();
}

void BrowserPanel::RescanFiles()
{
    files_.clear();
    std::error_code ec;
    const fs::path dir = fs::path(State().root) / "resources" / "soundfonts";
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const std::string ext = lower(it->path().extension().string());
        if (it->is_regular_file(ec) && ext == ".sf2") files_.push_back(it->path().string());
    }
    // keep the current main SoundFont listed even if it lives elsewhere
    const std::string& cur = Audio().SoundFontPath();
    if (!cur.empty() && std::find(files_.begin(), files_.end(), cur) == files_.end()) files_.push_back(cur);
    std::sort(files_.begin(), files_.end());

    samples_.clear();
    const fs::path sdir = fs::path(State().root) / "resources" / "samples";
    for (auto it = fs::recursive_directory_iterator(sdir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec) || lower(it->path().extension().string()) != ".wav") continue;
        std::string dir = fs::relative(it->path().parent_path(), sdir, ec).generic_string();
        if (dir.empty() || dir == ".") dir = "/";
        samples_.push_back({it->path().string(), dir, it->path().filename().string()});
    }
    std::sort(samples_.begin(), samples_.end(), [](const SampleFile& a, const SampleFile& b) {
        return a.dir != b.dir ? a.dir < b.dir : lower(a.name) < lower(b.name);
    });
}

void BrowserPanel::Update()
{
    const AppState& st = State();
    auto smp = Audio().ChannelSample(st.channel);
    const std::string instrument = smp ? smp->path : std::to_string(Audio().ChannelBank(st.channel) * 128 + Audio().ChannelProgram(st.channel));
    if (st.sfRevision != lastSfRev_) {
        lastSfRev_ = st.sfRevision;
        openBanks_.clear();
        openBanks_.insert(Audio().ChannelBank(st.channel));
        RescanFiles();
        lastChannel_ = -1;
    }
    if (st.channel != lastChannel_ || instrument != lastInstrument_) {
        if (st.channel != lastChannel_) openBanks_.insert(Audio().ChannelBank(st.channel));
        if (smp) // open the folder of the channel's sample
            for (const SampleFile& f : samples_)
                if (f.path == smp->path) openDirs_.insert(f.dir);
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
    char d[64];
    if (tab_ == "samples") {
        auto s = eng.ChannelSample(st.channel);
        set("i-hdr", "CHANNEL SAMPLE");
        set("i-l2", "Len");
        set("i-l3", "Fmt");
        set("i-file", s ? fileName(s->path) : "- (SoundFont channel)");
        if (s) std::snprintf(d, sizeof d, "%.3f s", s->Seconds());
        set("i-size", s ? d : "-");
        if (s) std::snprintf(d, sizeof d, "%dk %s", (s->rate + 500) / 1000, s->channels == 2 ? "ST" : "M");
        set("i-presets", s ? d : "-");
    } else {
        const std::string& path = eng.SoundFontPath();
        std::error_code ec;
        set("i-hdr", "MAIN SOUNDFONT");
        set("i-l2", "Size");
        set("i-l3", "Pres");
        set("i-file", path.empty() ? "-" : fileName(path));
        set("i-size", path.empty() ? "-" : sizeStr(fs::file_size(path, ec)));
        set("i-presets", std::to_string(eng.Presets().size()));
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
    int row = 0;
    char buf[64];

    if (tab_ == "presets") {
        const auto& ps = eng.Presets();
        const int curBank = eng.ChannelBank(st.channel), curProg = eng.ChannelProgram(st.channel);
        for (size_t i = 0; i < ps.size();) {
            const int bank = ps[i].bank;
            size_t j = i;
            int matches = 0;
            for (; j < ps.size() && ps[j].bank == bank; ++j)
                if (q.empty() || lower(ps[j].name).find(q) != std::string::npos) ++matches;
            if (matches) {
                const bool open = !q.empty() || openBanks_.count(bank);
                std::snprintf(buf, sizeof buf, "%s %03d", bank == 128 ? "Drums" : "Bank", bank);
                rml += "<div class=\"row cat\" bank=\"" + std::to_string(bank) + "\"><span class=\"tw\">" + (open ? "▾" : "▸") +
                       "</span><div class=\"ic ic-cat" + (open ? " open" : "") + "\"/><span class=\"nm\">" + buf +
                       "</span><span class=\"mt\">" + std::to_string(matches) + "</span></div>";
                if (open)
                    for (size_t k = i; k < j; ++k) {
                        const Preset& p = ps[k];
                        if (!q.empty() && lower(p.name).find(q) == std::string::npos) continue;
                        const bool cur = p.bank == curBank && p.program == curProg;
                        std::snprintf(buf, sizeof buf, "%03d", p.program);
                        rml += std::string("<div class=\"row") + (cur ? " cur sel" : "") + "\" pb=\"" + std::to_string(p.bank) + "\" pp=\"" +
                               std::to_string(p.program) + "\"><span class=\"tw\"/><div class=\"ic " + (bank == 128 ? "ic-preset" : "ic-plugin") +
                               "\"/><span class=\"pn\">" + buf + "</span><span class=\"nm\">" + esc(p.name) + "</span></div>";
                        ++row;
                    }
            }
            i = j;
        }
        if (ps.empty()) rml = "<div class=\"row empty\"><span class=\"tw\"/><span class=\"nm\">no SoundFont loaded</span></div>";
    } else if (tab_ == "samples") {
        auto smp = eng.ChannelSample(st.channel);
        const std::string cur = smp ? smp->path : std::string();
        for (size_t i = 0; i < samples_.size();) {
            const std::string& dir = samples_[i].dir;
            size_t j = i;
            int matches = 0;
            for (; j < samples_.size() && samples_[j].dir == dir; ++j)
                if (q.empty() || lower(samples_[j].name).find(q) != std::string::npos) ++matches;
            if (matches) {
                const bool open = !q.empty() || openDirs_.count(dir);
                rml += "<div class=\"row cat\" folder=\"" + esc(dir) + "\"><span class=\"tw\">" + (open ? "▾" : "▸") +
                       "</span><div class=\"ic ic-cat" + (open ? " open" : "") + "\"/><span class=\"nm\">" + esc(dir) +
                       "</span><span class=\"mt\">" + std::to_string(matches) + "</span></div>";
                if (open)
                    for (size_t k = i; k < j; ++k) {
                        const SampleFile& f = samples_[k];
                        if (!q.empty() && lower(f.name).find(q) == std::string::npos) continue;
                        const bool isCur = f.path == cur;
                        std::error_code ec;
                        rml += std::string("<div class=\"row") + (isCur ? " cur sel" : "") + "\" smp=\"" + esc(f.path) + "\" title=\"" +
                               esc(f.path) + "\"><span class=\"tw\"/><div class=\"ic ic-wav" + (isCur ? " cur" : "") +
                               "\"/><span class=\"nm\">" + esc(f.name) + "</span><span class=\"mt\">" + sizeStr(fs::file_size(f.path, ec)) +
                               "</span></div>";
                    }
            }
            i = j;
        }
        if (samples_.empty()) rml += "<div class=\"row empty\"><span class=\"tw\"/><span class=\"nm\">no .wav in resources/samples</span></div>";
    } else {
        const std::string& cur = eng.SoundFontPath();
        rml += "<div class=\"row cat\" act=\"sfopen\"><span class=\"tw\">+</span><div class=\"ic ic-cat\"/><span class=\"nm\">Open file...</span></div>";
        for (const std::string& f : files_) {
            if (!q.empty() && lower(fileName(f)).find(q) == std::string::npos) continue;
            std::error_code ec;
            const bool isCur = f == cur;
            rml += std::string("<div class=\"row") + (isCur ? " cur sel" : "") + "\" sf=\"" + esc(f) + "\" title=\"" + esc(f) +
                   "\"><span class=\"tw\"/><div class=\"ic ic-sf2" + (isCur ? " cur" : "") + "\"/><span class=\"nm\">" + esc(fileName(f)) +
                   "</span><span class=\"mt\">" + sizeStr(fs::file_size(f, ec)) + "</span></div>";
        }
        if (files_.empty()) rml += "<div class=\"row empty\"><span class=\"tw\"/><span class=\"nm\">no .sf2 in resources/soundfonts</span></div>";
    }
    tree_->SetInnerRML(rml);
}

void BrowserPanel::SetTab(const std::string& tab)
{
    tab_ = tab == "files" || tab == "samples" ? tab : "presets";
    if (Rml::Element* tabs = doc_->GetElementById("tabs"))
        for (int i = 0; i < tabs->GetNumChildren(); ++i) {
            Rml::Element* b = tabs->GetChild(i);
            b->SetClass("on", b->GetAttribute<Rml::String>("f", "") == tab_);
        }
    if (auto* el = doc_->GetElementById("browser-title"))
        el->SetInnerRML(tab_ == "presets" ? "Browser - Presets" : tab_ == "samples" ? "Browser - Samples" : "Browser - SoundFonts");
    if (tab_ != "presets") RescanFiles();
    render();
    updateInfo();
}

void BrowserPanel::ProcessEvent(Rml::Event& e)
{
    Rml::Element* t = e.GetTargetElement();
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        Rml::Element* row = t;
        while (row && row != tree_ && !row->IsClassSet("row")) row = row->GetParentNode();
        if (!row || row == tree_) return;
        if (row->HasAttribute("bank")) {
            const int bank = row->GetAttribute<int>("bank", 0);
            if (openBanks_.count(bank)) openBanks_.erase(bank); else openBanks_.insert(bank);
            render();
        } else if (row->HasAttribute("folder")) {
            const std::string dir = row->GetAttribute<Rml::String>("folder", "");
            if (openDirs_.count(dir)) openDirs_.erase(dir); else openDirs_.insert(dir);
            render();
        } else if (row->HasAttribute("smp")) {
            AssignSample(State().channel, row->GetAttribute<Rml::String>("smp", ""));
        } else if (row->HasAttribute("pb")) {
            AssignPreset(State().channel, row->GetAttribute<int>("pb", 0), row->GetAttribute<int>("pp", 0));
        } else if (row->HasAttribute("sf")) {
            const std::string path = row->GetAttribute<Rml::String>("sf", "");
            if (path != Audio().SoundFontPath()) State().pendingSf = path;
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
        if (t->GetId() == "collapse-all") { openBanks_.clear(); openDirs_.clear(); render(); break; }
        if (t->HasAttribute("f")) SetTab(t->GetAttribute<Rml::String>("f", "presets"));
        break;
    default: break;
    }
}

} // namespace daw
