#include "ui/InstrumentPanel.h"
#include "ui/SpectralCanvas.h"
#include "ui/DexedView.h"
#include "ui/HarmonicsView.h"
#include "ui/Wt2BarsView.h"
#include "audio/Dx7.h"
#include "NoteNames.h"
#include "AppState.h"
#include "Locale.h"
#include "Presets.h"
#include "Automation.h"
#include "audio/Engine.h"
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <cctype>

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
std::string presetValue(int bank, int prog) { return std::to_string(bank) + ":" + std::to_string(prog); }
const char* const* const kNoteNames = kPitchNames;
std::string noteName(int key) { return std::string(kNoteNames[key % 12]) + std::to_string(key / 12 - 1); }
// attack / release steps, seconds
constexpr float kTimes[] = {0, .001f, .002f, .005f, .01f, .02f, .03f, .05f, .075f, .1f, .15f, .2f, .3f, .5f, .75f, 1, 1.5f, 2, 3, 5};
float stepTime(float v, int dir)
{
    const int n = int(std::size(kTimes));
    int i = 0;
    for (int k = 0; k < n; ++k)
        if (std::fabs(kTimes[k] - v) < std::fabs(kTimes[i] - v)) i = k;
    return kTimes[std::clamp(i + dir, 0, n - 1)];
}
std::string fmtTime(float s)
{
    char b[16];
    if (s < .001f) return "0ms";
    if (s < 1) std::snprintf(b, sizeof b, "%.0fms", s * 1000);
    else std::snprintf(b, sizeof b, "%.1fs", s);
    return b;
}
std::string fmtPct(float f)
{
    char b[16];
    std::snprintf(b, sizeof b, f > 0 && f < .1f ? "%.1f%%" : "%.0f%%", f * 100);
    return b;
}
} // namespace

// One parameter row (slider / choice / toggle) like the effect rows; prefix names the ids and attributes.
static std::string paramRow(const ParamInfo& p, const std::string& prefix, int i)
{
    const std::string si = std::to_string(i);
    std::string rml = "<div class=\"fxp\"><span class=\"fxpn\" id=\"" + prefix + "n" + si + "\" " + prefix + "def=\"" + si +
                      "\" title=\"Double-click: default. Right-click: automate\">" + esc(p.name) + "</span>";
    if (p.kind == ParamInfo::Kind::Choice) {
        rml += "<select class=\"fxsel\" id=\"" + prefix + "s" + si + "\" " + prefix + "=\"" + si + "\">";
        for (size_t k = 0; k < p.choices.size(); ++k) rml += "<option value=\"" + std::to_string(k) + "\">" + esc(p.choices[k]) + "</option>";
        rml += "</select><div class=\"grow\"/>";
    } else if (p.kind == ParamInfo::Kind::Toggle) {
        rml += "<div class=\"btn fxtog\" id=\"" + prefix + "s" + si + "\" " + prefix + "tog=\"" + si + "\">" + esc(p.name) + "</div><div class=\"grow\"/>";
    } else {
        rml += "<input type=\"range\" class=\"fxs\" id=\"" + prefix + "s" + si + "\" " + prefix + "=\"" + si +
               "\" min=\"0\" max=\"1\" step=\"0.0005\" value=\"0\"/><div class=\"fxpv screen\" id=\"" + prefix + "v" + si + "\"/>";
    }
    return rml + "</div>";
}


// FM (Dexed) voice editor: the DX7 voice's own parameters (the 155-byte unpacked voice), by tab.
// off: the byte (an operator field: from that operator's 21 bytes, OP6 first); fmt how it reads.
namespace {
enum DxFmt { FPlain, FPlus1, FSigned7, FTranspose, FBreak, FCoarse, FFine, FSigned50 };
struct DxField {
    int tab; // 1 Algorithm, 2 Operator, 3 LFO, 4 Pitch EG
    const char* head; // a section heading before the row (or nullptr)
    const char* name;
    int off, max;
    DxFmt fmt;
    std::vector<const char*> choices;
    const char* tip;
};
const std::vector<DxField>& dxFields()
{
    static const std::vector<const char*> onOff = {"Off", "On"}, curves = {"-Lin", "-Exp", "+Exp", "+Lin"};
    static const std::vector<DxField> f = {
        {1, nullptr, "Algorithm", 134, 31, FPlus1, {}, "How the 6 operators connect: the ones on the output line are heard, the ones above them modulate them"},
        {1, nullptr, "Feedback", 135, 7, FPlain, {}, "The feedback loop's amount (the yellow line): from a purer tone to buzz and noise"},
        {1, nullptr, "Osc key sync", 136, 1, FPlain, onOff, "On: every note starts the oscillators at the same phase (the same attack every time)"},
        {1, nullptr, "Transpose", 144, 48, FTranspose, {}, "The whole voice up or down, in semitones"},
        {2, nullptr, "Output level", 16, 99, FPlain, {}, "This operator's level: a carrier's loudness, a modulator's brightness (modulation depth)"},
        {2, nullptr, "Mode", 17, 1, FPlain, {"Ratio", "Fixed"}, "Ratio: the frequency follows the note (x Coarse). Fixed: the same frequency on every key"},
        {2, nullptr, "Coarse", 18, 31, FCoarse, {}, "Ratio: the note x 0.5, 1, 2 .. 31. Fixed: 1, 10, 100 or 1000 Hz"},
        {2, nullptr, "Fine", 19, 99, FFine, {}, "Fine frequency: up to almost x2 (the result shown)"},
        {2, nullptr, "Detune", 20, 14, FSigned7, {}, "A slight detune, -7 .. +7 (against another operator: a slow beating)"},
        {2, "Envelope", "Rate 1", 0, 99, FPlain, {}, "Attack speed: from Level 4 to Level 1 (99 = instant)"},
        {2, nullptr, "Level 1", 4, 99, FPlain, {}, "The attack's peak"},
        {2, nullptr, "Rate 2", 1, 99, FPlain, {}, "Speed from Level 1 to Level 2"},
        {2, nullptr, "Level 2", 5, 99, FPlain, {}, "The second level (the first decay)"},
        {2, nullptr, "Rate 3", 2, 99, FPlain, {}, "Speed from Level 2 to Level 3"},
        {2, nullptr, "Level 3", 6, 99, FPlain, {}, "The sustain level: held while the key is down"},
        {2, nullptr, "Rate 4", 3, 99, FPlain, {}, "Release speed: from Level 3 to Level 4 after the key is let go"},
        {2, nullptr, "Level 4", 7, 99, FPlain, {}, "Where the release ends (and a note starts); 0 for silence"},
        {2, "Keyboard and velocity", "Velocity", 15, 7, FPlain, {}, "How much harder playing raises this operator's level (0 = not at all)"},
        {2, nullptr, "Rate scaling", 13, 7, FPlain, {}, "Higher notes run this operator's envelope faster (like a real instrument)"},
        {2, nullptr, "Amp mod sens", 14, 3, FPlain, {}, "How much the LFO's amplitude modulation (LFO tab: AM depth) moves this operator"},
        {2, nullptr, "Break point", 8, 99, FBreak, {}, "The key where level scaling starts: Left / Right depth change the level below / above it"},
        {2, nullptr, "Left depth", 9, 99, FPlain, {}, "Level change below the break point"},
        {2, nullptr, "Left curve", 11, 3, FPlain, curves, "Its direction (- down, + up) and shape (linear / exponential)"},
        {2, nullptr, "Right depth", 10, 99, FPlain, {}, "Level change above the break point"},
        {2, nullptr, "Right curve", 12, 3, FPlain, curves, "Its direction (- down, + up) and shape (linear / exponential)"},
        {3, nullptr, "Wave", 142, 5, FPlain, {"Triangle", "Saw down", "Saw up", "Square", "Sine", "S&H"}, "The LFO's wave"},
        {3, nullptr, "Speed", 137, 99, FPlain, {}, "The LFO's speed"},
        {3, nullptr, "Delay", 138, 99, FPlain, {}, "How long after a note the LFO fades in"},
        {3, nullptr, "Pitch depth", 139, 99, FPlain, {}, "Vibrato depth (also needs Pitch sens)"},
        {3, nullptr, "AM depth", 140, 99, FPlain, {}, "Tremolo / wah depth, on the operators with Amp mod sens"},
        {3, nullptr, "Pitch sens", 143, 7, FPlain, {}, "How strongly the LFO (and the mod wheel) bend the pitch"},
        {3, nullptr, "Key sync", 141, 1, FPlain, onOff, "On: the LFO starts over with every note"},
        {4, nullptr, "Rate 1", 126, 99, FPlain, {}, "Speed from Level 4 to Level 1 at the note's start"},
        {4, nullptr, "Level 1", 130, 99, FSigned50, {}, "Pitch at the end of stage 1 (0 = the note)"},
        {4, nullptr, "Rate 2", 127, 99, FPlain, {}, "Speed to Level 2"},
        {4, nullptr, "Level 2", 131, 99, FSigned50, {}, "Pitch at the end of stage 2"},
        {4, nullptr, "Rate 3", 128, 99, FPlain, {}, "Speed to Level 3"},
        {4, nullptr, "Level 3", 132, 99, FSigned50, {}, "Pitch while the key is held (0 = the note)"},
        {4, nullptr, "Rate 4", 129, 99, FPlain, {}, "Speed back to Level 4 after the key is let go"},
        {4, nullptr, "Level 4", 133, 99, FSigned50, {}, "Where a note starts and the release ends"},
    };
    return f;
}
size_t dxByte(const DxField& f, int op) { return size_t(f.tab == 2 ? (5 - op) * 21 + f.off : f.off); }

std::string dxText(const DxField& f, const std::array<uint8_t, 156>& v, int op)
{
    const int x = v[dxByte(f, op)];
    if (!f.choices.empty()) return f.choices[size_t(std::clamp(x, 0, int(f.choices.size()) - 1))];
    char b[32];
    const int base = (5 - op) * 21;
    switch (f.fmt) {
    case FPlus1: std::snprintf(b, sizeof b, "%d", x + 1); break;
    case FSigned7: std::snprintf(b, sizeof b, "%+d", x - 7); break;
    case FSigned50: std::snprintf(b, sizeof b, "%+d", x - 50); break;
    case FTranspose: std::snprintf(b, sizeof b, "%+d st", x - 24); break;
    case FBreak: { const int m = std::clamp(x + 21, 0, 127); std::snprintf(b, sizeof b, "%s%d", kPitchNames[m % 12], m / 12 - 1); break; }
    case FCoarse:
        if (v[size_t(base + 17)]) std::snprintf(b, sizeof b, "%d Hz", int(std::pow(10, x & 3)));
        else if (x == 0) std::snprintf(b, sizeof b, "x0.5");
        else std::snprintf(b, sizeof b, "x%d", x);
        break;
    case FFine: {
        const int c = v[size_t(base + 18)];
        if (v[size_t(base + 17)]) {
            const double hz = std::pow(10.0, (c & 3) + x / 100.0);
            if (hz >= 1000) std::snprintf(b, sizeof b, "%.2f kHz", hz / 1000); else std::snprintf(b, sizeof b, "%.3g Hz", hz);
        } else std::snprintf(b, sizeof b, "x%.2f", (c ? c : .5) * (1 + x / 100.0));
        break;
    }
    default: std::snprintf(b, sizeof b, "%d", x);
    }
    return b;
}

std::string dxRow(size_t i)
{
    const DxField& f = dxFields()[i];
    const std::string si = std::to_string(i);
    std::string r;
    if (f.head) r += "<div class=\"fmhead\">" + esc(f.head) + "</div>";
    r += "<div class=\"fxp\" title=\"" + esc(f.tip) + "\"><span class=\"fxpn\" id=\"dxvn" + si + "\" dxvdef=\"" + si + "\">" + esc(f.name) + "</span>";
    if (!f.choices.empty()) {
        r += "<select class=\"fxsel\" id=\"dxvs" + si + "\" dxv=\"" + si + "\">";
        for (size_t k = 0; k < f.choices.size(); ++k) r += "<option value=\"" + std::to_string(k) + "\">" + esc(f.choices[k]) + "</option>";
        r += "</select><div class=\"grow\"/>";
    } else
        r += "<input type=\"range\" class=\"fxs\" id=\"dxvs" + si + "\" dxv=\"" + si + "\" min=\"0\" max=\"" + std::to_string(f.max) +
             "\" step=\"1\" value=\"0\"/><div class=\"fxpv screen\" id=\"dxvv" + si + "\"/>";
    return r + "</div>";
}
} // namespace

void InstrumentPanel::Attach(Rml::ElementDocument* doc)
{
    doc_ = doc;
    if (Rml::Element* win = doc->GetElementById("win-instrument"))
        for (auto id : {Rml::EventId::Click, Rml::EventId::Change, Rml::EventId::Mousescroll, Rml::EventId::Dblclick, Rml::EventId::Mousedown})
            win->AddEventListener(id, this);
    // HexWave rows (same look as effect parameters): built once, values refreshed per channel
    std::string rml;
    const auto& ps = HexParams::Params();
    int hexTab = -1;
    for (const HexParams::Row& row : HexParams::Layout()) { // in sections: Osc A, Osc B, Shape mod, LFO, Filter, Amp
        if (row.heading) { // a section: a new tab, except Porta (under Unison, in the Voices tab)
            if (std::string(row.heading) == "Porta") { rml += "<div class=\"fmhead\">" + esc(row.heading) + "</div>"; continue; }
            if (hexTab >= 0) rml += "</div>";
            ++hexTab;
            rml += "<div id=\"hex-t" + std::to_string(hexTab) + "\"" + (hexTab ? " style=\"display: none;\"" : "") + ">";
            continue;
        }
        const size_t i = size_t(row.param);
        const ParamInfo& p = ps[i];
        const std::string si = std::to_string(i);
        rml += "<div class=\"fxp\"><span class=\"fxpn\" id=\"hxn" + si + "\" hxdef=\"" + si + "\" title=\"Double-click: default. Right-click: automate\">" +
               esc(p.name) + "</span>";
        if (p.kind == ParamInfo::Kind::Choice) {
            rml += "<select class=\"fxsel\" id=\"hxs" + si + "\" hx=\"" + si + "\">";
            for (size_t k = 0; k < p.choices.size(); ++k) rml += "<option value=\"" + std::to_string(k) + "\">" + esc(p.choices[k]) + "</option>";
            rml += "</select><div class=\"grow\"/>";
        } else if (p.kind == ParamInfo::Kind::Toggle) {
            rml += "<div class=\"btn fxtog\" id=\"hxs" + si + "\" hxtog=\"" + si + "\">" + esc(p.name) + "</div><div class=\"grow\"/>";
        } else {
            rml += "<input type=\"range\" class=\"fxs\" id=\"hxs" + si + "\" hx=\"" + si +
                   "\" min=\"0\" max=\"1\" step=\"0.0005\" value=\"0\"/><div class=\"fxpv screen\" id=\"hxv" + si + "\"/>";
        }
        rml += "</div>";
    }
    if (hexTab >= 0) rml += "</div>";
    if (Rml::Element* box = doc->GetElementById("hex-params")) box->SetInnerRML(rml);
    hexShown_.assign(ps.size(), std::string("\x01"));

    dx7Banks_ = Dx7Banks(State().root, UserFilesDir() + "/dx7"); // FM (Dexed) voices: shipped and the user's

    // wavetable synth: the two table drop-downs and the rows by section
    wtTables_ = WavetableList(State().root);
    for (const char* id : {"wt-table-a", "wt-table-b"})
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc->GetElementById(id)))
            for (size_t i = 0; i < wtTables_.size(); ++i)
                sel->Add(esc((wtTables_[i].id.rfind("builtin:", 0) == 0 ? "" : "File: ") + wtTables_[i].name), std::to_string(i));
    const auto& wps = WtParams::Params();
    std::string sec[5];
    for (int i = 0; i < WtParams::kCount; ++i)
        sec[i < WtParams::kOscB ? 0 : i < WtParams::kFirstMod ? 1 : i < WtParams::kFirstFilter ? 2 : i < WtParams::kFirstPorta ? 3 : 4] += paramRow(wps[size_t(i)], "wtp", i);
    const char* box[5] = {"wt-osc-a", "wt-osc-b", "wt-mod", "wt-amp", "wt-porta"};
    for (int k = 0; k < 5; ++k)
        if (Rml::Element* e = doc->GetElementById(box[k])) e->SetInnerRML(sec[k]);
    wtShown_.assign(size_t(WtParams::kCount), std::string("\x01"));

    // Dexed: DX7 bank / voice, operator switches, settings
    fillDexedBanks(0);
    std::string dxOps = "<span class=\"label\">Operators</span>";
    for (int op = 0; op < 6; ++op)
        dxOps += "<div class=\"btn sq fmopb\" id=\"dxop" + std::to_string(op) + "\" act=\"dxop:" + std::to_string(op) + "\" title=\"Operator on / off\">" + std::to_string(op + 1) + "</div>";
    if (Rml::Element* box = doc->GetElementById("dexed-ops")) box->SetInnerRML(dxOps);
    std::string dr;
    for (size_t i = 0; i < DexedParams::Params().size(); ++i) dr += paramRow(DexedParams::Params()[i], "dxp", int(i));
    if (Rml::Element* box = doc->GetElementById("dexed-params")) box->SetInnerRML(dr);
    dexedShown_.assign(DexedParams::Params().size(), std::string("\x01"));
    { // the voice editor's rows, by tab
        std::string rows[5];
        for (size_t i = 0; i < dxFields().size(); ++i) rows[dxFields()[i].tab] += dxRow(i);
        const char* box[5] = {nullptr, "dx-rows-algo", "dx-rows-op", "dx-rows-lfo", "dx-rows-pitch"};
        for (int k = 1; k < 5; ++k)
            if (Rml::Element* e = doc->GetElementById(box[k])) e->SetInnerRML(rows[k]);
        dxvShown_.assign(dxFields().size(), std::string("\x01"));
    }

    // String: rows by section
    {
        const auto& sps = StringParams::Params();
        std::string ss[3];
        for (int i = 0; i < StringParams::kCount; ++i)
            ss[i < StringParams::kFirstPlay ? 0 : i < StringParams::kFirstSound ? 1 : 2] += paramRow(sps[size_t(i)], "stp", i);
        const char* sbox[3] = {"string-str", "string-play", "string-sound"};
        for (int k = 0; k < 3; ++k)
            if (Rml::Element* e = doc->GetElementById(sbox[k])) e->SetInnerRML(ss[k]);
        stringShown_.assign(size_t(StringParams::kCount), std::string("\x01"));
    }
    // Guitar: rows by tab (Pick, String, Body + Volume, Play, Chord)
    {
        const auto& gps = GuitarParams::Params();
        std::string gs[5];
        for (int i = 0; i < GuitarParams::kCount; ++i) {
            const int tab = i == GuitarParams::kVolume ? 2 : i < GuitarParams::kFirstString ? 0 : i < GuitarParams::kFirstBody ? 1
                            : i < GuitarParams::kFirstPlay ? 2 : i < GuitarParams::kFirstChord ? 3 : 4;
            gs[tab] += paramRow(gps[size_t(i)], "gtp", i);
        }
        for (int k = 0; k < 5; ++k)
            if (Rml::Element* e = doc->GetElementById("gtr-r" + std::to_string(k))) e->SetInnerRML(gs[k]);
        guitarShown_.assign(size_t(GuitarParams::kCount), std::string("\x01"));
    }
    // Wavetable 2: the table lists, the rows by tab with section headings
    {
        w2Tables_ = WavetableList(State().root);
        w2Tables_.push_back({"Drawn (bars)", "drawn:"}); // (choosing it: the default drawn table)
        for (const char* id : {"w2-table-a", "w2-table-b", "w2-table-c"})
            if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc->GetElementById(id)))
                for (size_t i = 0; i < w2Tables_.size(); ++i) {
                    const std::string& tid = w2Tables_[i].id;
                    sel->Add(esc((tid.rfind("builtin:", 0) == 0 || tid == "drawn:" ? "" : "File: ") + w2Tables_[i].name), std::to_string(i));
                }
        const auto& ps = Wt2Params::Params();
        std::string rs[Wt2Params::kTabs];
        for (const Wt2Params::Row& r : Wt2Params::Layout()) {
            if (r.heading) rs[r.tab] += "<div class=\"fmhead\">" + esc(r.heading) + "</div>";
            else rs[r.tab] += paramRow(ps[size_t(r.param)], "w2p", r.param);
        }
        for (int k = 0; k < Wt2Params::kTabs; ++k)
            if (Rml::Element* e = doc->GetElementById("w2-r" + std::to_string(k))) e->SetInnerRML(rs[k]);
        w2Shown_.assign(size_t(Wt2Params::kCount), std::string("\x01"));
    }
    // Squee: rows by tab with section headings, the banks
    {
        const auto& ps = SqueeParams::Params();
        std::string rs[SqueeParams::kTabs];
        for (const SqueeParams::Row& r : SqueeParams::Layout()) {
            if (r.heading) rs[r.tab] += "<div class=\"fmhead\">" + esc(r.heading) + "</div>";
            else { // shown without its "Osc 1 " / "Env 2 " / "LFO 3 " (the heading says it)
                ParamInfo shown = ps[size_t(r.param)];
                std::string label = shown.name;
                for (const char* pre : {"Osc ", "Env ", "LFO "})
                    if (label.rfind(pre, 0) == 0 && label.size() > 6) { label = label.substr(std::strlen(pre) + 2); label[0] = char(std::toupper(static_cast<unsigned char>(label[0]))); }
                shown.name = label.c_str();
                rs[r.tab] += paramRow(shown, "sqp", r.param);
            }
        }
        for (int k = 0; k < SqueeParams::kTabs; ++k)
            if (Rml::Element* e = doc->GetElementById("sq-r" + std::to_string(k))) e->SetInnerRML(rs[k]);
        sqShown_.assign(size_t(SqueeParams::kCount), std::string("\x01"));
        fillSqueeBanks();
    }
    // One: rows by tab (Osc, Filter, Amp, Mod, Voice, Effects), with section headings
    {
        const auto& ops = OneParams::Params();
        std::string os[OneParams::kTabs];
        for (const OneParams::Row& r : OneParams::Layout()) {
            if (r.heading) os[r.tab] += "<div class=\"fmhead\">" + esc(r.heading) + "</div>";
            else os[r.tab] += paramRow(ops[size_t(r.param)], "onp", r.param);
        }
        for (int k = 0; k < OneParams::kTabs; ++k)
            if (Rml::Element* e = doc->GetElementById("one-r" + std::to_string(k))) e->SetInnerRML(os[k]);
        oneShown_.assign(size_t(OneParams::kCount), std::string("\x01"));
        sy1Banks_ = FindSy1Banks({State().root + "/resources/sy1", UserFilesDir() + "/sy1"});
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc->GetElementById("one-bank"))) {
            for (size_t i = 0; i < sy1Banks_.size(); ++i)
                sel->Add(std::string(kNoTrMark) + esc(sy1Banks_[i].name + " (" + std::to_string(sy1Banks_[i].files.size()) + ")"), std::to_string(i));
            if (sy1Banks_.empty()) sel->Add("(no banks: put folders of .sy1 files in Documents/citrux-files/sy1)", "");
        }
        fillSy1Patches(sy1Banks_.empty() ? -1 : 0);
    }
    // Acid: rows by section
    {
        const auto& aps = AcidParams::Params();
        std::string as[3];
        auto section = [](int i) {
            switch (i) {
            case AcidParams::kWave: case AcidParams::kTuning: case AcidParams::kVolume: return 0;
            case AcidParams::kAccent: case AcidParams::kSlide: return 2;
            default: return 1; // the filter
            }
        };
        as[1] += paramRow(aps[size_t(AcidParams::kFilter)], "acp", AcidParams::kFilter); // the filter's kind first
        for (int i = 0; i < AcidParams::kCount; ++i)
            if (i != AcidParams::kFilter) as[section(i)] += paramRow(aps[size_t(i)], "acp", i);
        const char* abox[3] = {"acid-osc", "acid-filter", "acid-play"};
        for (int k = 0; k < 3; ++k)
            if (Rml::Element* e = doc->GetElementById(abox[k])) e->SetInnerRML(as[k]);
        acidShown_.assign(size_t(AcidParams::kCount), std::string("\x01"));
    }
    // Oldtimer: rows by the panel's sections
    {
        const auto& ops = OldParams::Params();
        std::string os[5];
        for (int i = 0; i < OldParams::kCount; ++i) {
            const int sec = i < OldParams::kFirstOsc ? 0 : i < OldParams::kFirstMixer ? 1 : i < OldParams::kFirstMod ? 2 : i < OldParams::kFirstOut ? 3 : 4;
            os[sec] += paramRow(ops[size_t(i)], "olp", i);
        }
        const char* obox[5] = {"old-ctrl", "old-osc", "old-mixer", "old-mod", "old-out"};
        for (int k = 0; k < 5; ++k)
            if (Rml::Element* e = doc->GetElementById(obox[k])) e->SetInnerRML(os[k]);
        oldShown_.assign(size_t(OldParams::kCount), std::string("\x01"));
    }
    // Noise Generator: rows by section
    {
        const auto& nps = NoiseGenParams::Params();
        std::string ns[3];
        for (int i = 0; i < NoiseGenParams::kCount; ++i)
            ns[i < NoiseGenParams::kFirstFilter ? 0 : i < NoiseGenParams::kFirstEnv ? 1 : 2] += paramRow(nps[size_t(i)], "ngp", i);
        const char* nbox[3] = {"ngen-noise", "ngen-filter", "ngen-env"};
        for (int k = 0; k < 3; ++k)
            if (Rml::Element* e = doc->GetElementById(nbox[k])) e->SetInnerRML(ns[k]);
        ngenShown_.assign(size_t(NoiseGenParams::kCount), std::string("\x01"));
    }
    // Chip: rows by section
    {
        const auto& cps = ChipParams::Params();
        std::string cs[4];
        for (int i = 0; i < ChipParams::kCount; ++i)
            cs[i < ChipParams::kFirstSound ? 0 : i < ChipParams::kFirstMod ? 1 : i < ChipParams::kFirstOut ? 2 : 3] += paramRow(cps[size_t(i)], "chp", i);
        const char* cbox[4] = {"chip-chip", "chip-sound", "chip-mod", "chip-out"};
        for (int k = 0; k < 4; ++k)
            if (Rml::Element* e = doc->GetElementById(cbox[k])) e->SetInnerRML(cs[k]);
        chipShown_.assign(size_t(ChipParams::kCount), std::string("\x01"));
    }

    // Mono: rows by section
    {
        const auto& mps = MonoParams::Params();
        std::string ms[5];
        ms[3] += paramRow(mps[size_t(MonoParams::kFilterMode)], "mnp", MonoParams::kFilterMode); // the filter's kind first
        for (int i = 0; i < MonoParams::kCount; ++i)
            if (i != MonoParams::kFilterMode) ms[MonoParams::Section(i)] += paramRow(mps[size_t(i)], "mnp", i);
        const char* mbox[5] = {"mono-osc", "mono-porta", "mono-amp", "mono-flt", "mono-fx"};
        for (int k = 0; k < 5; ++k)
            if (Rml::Element* e = doc->GetElementById(mbox[k])) e->SetInnerRML(ms[k]);
        monoShown_.assign(size_t(MonoParams::kCount), std::string("\x01"));
    }

    // Drum Synth: the pad picker, the selected pad's rows
    {
        std::string dr;
        { // shown in this order (High pass came later; songs keep the stored order)
            static const int order[] = {DrumPadParams::kModel, DrumPadParams::kKey, DrumPadParams::kLevel, DrumPadParams::kPan, DrumPadParams::kTune,
                                        DrumPadParams::kDecay, DrumPadParams::kTone, DrumPadParams::kSnap, DrumPadParams::kHighPass,
                                        DrumPadParams::kDrive, DrumPadParams::kVelocity, DrumPadParams::kChoke};
            static_assert(sizeof order / sizeof order[0] == DrumPadParams::kCount, "every Drum Synth parameter in the list");
            for (int i : order) dr += paramRow(DrumPadParams::Params()[size_t(i)], "drp", i);
        }
        if (Rml::Element* e = doc->GetElementById("drum-params")) e->SetInnerRML(dr);
        drumShown_.assign(size_t(DrumPadParams::kCount), std::string("\x01"));
    }

    // Granular rows
    {
        std::string gr;
        const auto& gps = GranularParams::Params();
        for (int i = 0; i < GranularParams::kCount; ++i) gr += paramRow(gps[size_t(i)], "grp", i);
        if (Rml::Element* e = doc->GetElementById("gran-params")) e->SetInnerRML(gr);
        granShown_.assign(size_t(GranularParams::kCount), std::string("\x01"));
    }

    // Additive rows (the partials are the bars)
    {
        std::string ar;
        const auto& aps = AdditiveParams::Params();
        for (int i = AdditiveParams::kMorph; i < AdditiveParams::kB1; ++i) ar += paramRow(aps[size_t(i)], "adp", i); // Morph first: under the bars
        for (int i = AdditiveParams::kFirstRow; i < AdditiveParams::kMorph; ++i) ar += paramRow(aps[size_t(i)], "adp", i);
        if (Rml::Element* e = doc->GetElementById("add-params")) e->SetInnerRML(ar);
        addShown_.assign(size_t(AdditiveParams::kCount), std::string("\x01"));
    }
    // Pad rows (the partials are the bars)
    {
        std::string pr;
        const auto& pps = PadParams::Params();
        for (int i = PadParams::kMorph; i < PadParams::kB1; ++i) pr += paramRow(pps[size_t(i)], "pdp", i); // Morph first: under the bars
        for (int i = PadParams::kFirstRow; i < PadParams::kMorph; ++i) pr += paramRow(pps[size_t(i)], "pdp", i);
        if (Rml::Element* e = doc->GetElementById("pad-params")) e->SetInnerRML(pr);
        padShown_.assign(size_t(PadParams::kCount), std::string("\x01"));
    }
    // Spectral rows (the picture: the canvas)
    {
        std::string sr;
        const auto& sps = SpectralParams::Params();
        for (int i = 0; i < SpectralParams::kCount; ++i) sr += paramRow(sps[size_t(i)], "spp", i);
        if (Rml::Element* e = doc->GetElementById("spc-params")) e->SetInnerRML(sr);
        spcShown_.assign(size_t(SpectralParams::kCount), std::string("\x01"));
    }

    // Vocal rows
    {
        std::string vr;
        const auto& vps = VocalParams::Params();
        for (int i = 0; i < VocalParams::kCount; ++i) vr += paramRow(vps[size_t(i)], "vcp", i);
        if (Rml::Element* e = doc->GetElementById("vocal-params")) e->SetInnerRML(vr);
        vocalShown_.assign(size_t(VocalParams::kCount), std::string("\x01"));
    }

    // Drum Sampler: Starting note, then the selected pad's rows
    {
        std::string dr;
        const auto& dps = DrumSamplerParams::PadParams();
        for (size_t i = 0; i < dps.size(); ++i) dr += paramRow(dps[i], "dsp", int(i));
        if (Rml::Element* e = doc->GetElementById("dsamp-params")) e->SetInnerRML(dr);
        dsampShown_.assign(dps.size(), std::string("\x01"));
    }

    // Slicer rows
    {
        std::string sr;
        for (int i = 0; i < SlicerParams::kCount; ++i) sr += paramRow(SlicerParams::Params()[size_t(i)], "slp", i);
        if (Rml::Element* e = doc->GetElementById("slicer-params")) e->SetInnerRML(sr);
        slicerShown_.assign(size_t(SlicerParams::kCount), std::string("\x01"));
    }

    // SoundFont: the file drop-down (resources/soundfonts, then "Choose...") and the envelope rows
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(std::filesystem::path(State().root) / "resources" / "soundfonts", ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        std::string ext = it->path().extension().string();
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".sf2" && it->is_regular_file(ec)) sfFiles_.push_back(it->path().string());
    }
    std::sort(sfFiles_.begin(), sfFiles_.end());
    if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc->GetElementById("inst-sffile"))) {
        syncing_ = true; // filling the list is not a choice
        for (size_t i = 0; i < sfFiles_.size(); ++i) sel->Add(esc(std::filesystem::path(sfFiles_[i]).filename().string()), std::to_string(i));
        sel->Add("Choose...", "choose");
        syncing_ = false;
    }
    std::string sr;
    for (size_t i = 0; i < SfParams::Params().size(); ++i) sr += paramRow(SfParams::Params()[i], "sfp", int(i));
    if (Rml::Element* box = doc->GetElementById("sf-params")) box->SetInnerRML(sr);
    sfShown_.assign(SfParams::Params().size(), std::string("\x01"));
}

void InstrumentPanel::refreshSf(bool sliders)
{
    Engine& eng = Audio();
    const int ch = State().channel;
    syncing_ = true;
    const std::string path = eng.ChannelSoundFont(ch);
    if (path != sfFileShown_) { // the file drop-down shows the channel's file
        sfFileShown_ = path;
        std::string value;
        for (size_t i = 0; i < sfFiles_.size(); ++i)
            if (sfFiles_[i] == path) value = std::to_string(i);
        auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("inst-sffile"));
        if (value.empty() && !path.empty() && sel) { // a file from elsewhere: list it too (before "Choose...")
            sfFiles_.push_back(path);
            value = std::to_string(sfFiles_.size() - 1);
            sel->Add(esc(std::filesystem::path(path).filename().string()), value, sel->GetNumOptions() - 1);
        }
        if (sel) sel->SetValue(value);
    }
    const auto& ps = SfParams::Params();
    for (size_t i = 0; i < ps.size(); ++i) syncRow(ps[i], "sfp", int(i), eng.sf[ch].Get(int(i)), sfShown_[i], sliders);
    syncing_ = false;
}

void InstrumentPanel::fillDexedVoices(int bank)
{
    dexedBank_ = bank;
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("dexed-voice"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    sel->Add("Voice...", "");
    if (bank >= 0 && bank < int(dx7Banks_.size()))
        for (size_t i = 0; i < dx7Banks_[size_t(bank)].voices.size(); ++i) {
            char n[16];
            std::snprintf(n, sizeof n, "%02d ", int(i) + 1);
            sel->Add(n + esc(dx7Banks_[size_t(bank)].voices[i].name), std::to_string(i));
        }
    sel->SetValue("");
    syncing_ = false;
    dexedVoiceShown_ = "\x01";
}

void InstrumentPanel::fillDexedBanks(int select)
{
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("dexed-bank"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    for (size_t i = 0; i < dx7Banks_.size(); ++i) sel->Add(esc(dx7Banks_[i].name), std::to_string(i));
    if (dx7Banks_.empty()) sel->Add("(no banks: put .syx files in resources/dx7 or Documents/citrux-files/dx7)", "");
    select = dx7Banks_.empty() ? -1 : std::clamp(select, 0, int(dx7Banks_.size()) - 1);
    sel->SetValue(select >= 0 ? std::to_string(select) : "");
    syncing_ = false;
    fillDexedVoices(select < 0 ? 0 : select);
}

void InstrumentPanel::loadDexedVoice(int bank, int k)
{
    const int ch = State().channel;
    if (!Audio().IsDexed(ch) || bank < 0 || bank >= int(dx7Banks_.size())) return;
    const auto& vs = dx7Banks_[size_t(bank)].voices;
    if (k < 0 || k >= int(vs.size())) return;
    DexedParams& d = Audio().dexed[ch];
    const uint8_t ops = d.voice[155];
    std::copy(vs[size_t(k)].d.begin(), vs[size_t(k)].d.end(), d.voice.begin());
    d.voice[155] = ops ? ops : 0x3f;
    d.name = vs[size_t(k)].name;
    Audio().SendDexedVoice(ch);
    State().touch();
}

void InstrumentPanel::stepDexed(int dir)
{
    const int n = int(dx7Banks_.size());
    if (n == 0) { State().notify("NO DX7 BANKS: LOAD A .SYX"); return; }
    const DexedParams& d = Audio().dexed[State().channel];
    int b = std::clamp(dexedBank_, 0, n - 1), k = -1;
    const auto& vs = dx7Banks_[size_t(b)].voices;
    for (int i = 0; i < int(vs.size()) && k < 0; ++i)
        if (vs[size_t(i)].name == d.name && std::equal(vs[size_t(i)].d.begin(), vs[size_t(i)].d.end(), d.voice.begin())) k = i;
    int nk = k < 0 ? (dir > 0 ? 0 : int(vs.size()) - 1) : k + dir;
    if (nk < 0 || nk >= int(vs.size())) { // on into the neighbouring bank
        b = ((b + dir) % n + n) % n;
        nk = dir > 0 ? 0 : int(dx7Banks_[size_t(b)].voices.size()) - 1;
    }
    if (b != dexedBank_) fillDexedBanks(b);
    loadDexedVoice(b, nk);
}

void InstrumentPanel::openDexedFile(const std::string& path)
{
    int b = -1;
    for (int i = 0; i < int(dx7Banks_.size()) && b < 0; ++i)
        if (dx7Banks_[size_t(i)].path == path) b = i;
    if (b < 0) {
        Dx7Bank bank;
        std::string err;
        if (!Dx7ReadSyx(path, bank, err)) { State().notify(err); return; }
        dx7Banks_.push_back(std::move(bank));
        b = int(dx7Banks_.size()) - 1;
    }
    fillDexedBanks(b);
    loadDexedVoice(b, 0);
    State().notify("LOADED " + dx7Banks_[size_t(b)].name);
}

void InstrumentPanel::showTab(const std::string& group, int n)
{
    for (int k = 0;; ++k) {
        Rml::Element* body = doc_->GetElementById(group + "-t" + std::to_string(k));
        if (!body) break;
        body->SetProperty("display", k == n ? "block" : "none");
        if (Rml::Element* b = doc_->GetElementById(group + "-tb" + std::to_string(k))) b->SetClass("on", k == n);
    }
}

void InstrumentPanel::showDexedTab()
{
    for (int k = 0; k < 5; ++k)
        if (Rml::Element* e = doc_->GetElementById("dxt" + std::to_string(k))) e->SetProperty("display", k == dexedTab_ ? "block" : "none");
    const char* named[5] = {"dxtb-voice", "dxtb-algo", nullptr, "dxtb-lfo", "dxtb-pitch"};
    for (int k = 0; k < 5; ++k)
        if (named[k])
            if (Rml::Element* b = doc_->GetElementById(named[k])) b->SetClass("on", k == dexedTab_);
    for (int o = 0; o < 6; ++o)
        if (Rml::Element* b = doc_->GetElementById("dxtb-op" + std::to_string(o))) b->SetClass("on", dexedTab_ == 2 && DexedView::op == o);
    dexedOpShown_ = DexedView::op;
}

// the FM voice editor's rows (the operator rows show DexedView::op), the name, the tabs
void InstrumentPanel::refreshDexedVoice(bool sliders)
{
    const DexedParams& d = Audio().dexed[State().channel];
    if (DexedView::clickedOp >= 0) { // an operator clicked in the algorithm picture: its tab
        DexedView::clickedOp = -1;
        dexedTab_ = 2;
        showDexedTab();
    }
    if (dexedOpShown_ != DexedView::op) showDexedTab();
    const int op = std::clamp(DexedView::op, 0, 5);
    const auto& fs = dxFields();
    for (size_t i = 0; i < fs.size(); ++i) {
        const std::string text = dxText(fs[i], d.voice, op);
        if (text == dxvShown_[i] && !sliders) continue;
        dxvShown_[i] = text;
        const std::string si = std::to_string(i), val = std::to_string(int(d.voice[dxByte(fs[i], op)]));
        if (!fs[i].choices.empty()) {
            if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("dxvs" + si))) sel->SetValue(val);
        } else {
            if (Rml::Element* e = doc_->GetElementById("dxvv" + si)) e->SetInnerRML(esc(text));
            if (auto* in = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("dxvs" + si)))
                if (in->GetValue() != val) in->SetValue(val);
        }
    }
    if (Rml::Element* b = doc_->GetElementById("dx-opon")) {
        const bool on = d.voice[155] & (1 << (5 - op));
        b->SetClass("on", on);
        const std::string label = std::string("Operator ") + char('1' + op) + (on ? " on" : " off");
        if (b->GetInnerRML() != label) b->SetInnerRML(label);
    }
    if (d.name != dexedNameShown_)
        if (auto* in = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("dexed-name"))) {
            if (doc_->GetContext() && doc_->GetContext()->GetFocusElement() == in) return; // being typed
            dexedNameShown_ = d.name;
            in->SetValue(d.name);
        }
}

void InstrumentPanel::refreshDexed(bool sliders)
{
    if (!State().dx7Loaded.empty()) { // a .syx chosen in the file dialog or dropped on the window
        const std::string f = State().dx7Loaded;
        State().dx7Loaded.clear();
        openDexedFile(f);
    }
    const DexedParams& d = Audio().dexed[State().channel];
    if (Rml::Element* e = doc_->GetElementById("dexed-cur"))
        if (e->GetInnerRML() != esc(d.name.empty() ? "INIT VOICE" : d.name)) e->SetInnerRML(esc(d.name.empty() ? "INIT VOICE" : d.name));
    syncing_ = true;
    const auto& ps = DexedParams::Params();
    for (size_t i = 0; i < ps.size(); ++i) syncRow(ps[i], "dxp", int(i), d.Get(int(i)), dexedShown_[i], sliders);
    refreshDexedVoice(sliders);
    for (int op = 0; op < 6; ++op) // button k = operator k+1 = bit 5-k
        if (Rml::Element* b = doc_->GetElementById("dxop" + std::to_string(op))) b->SetClass("off", !(d.voice[155] & (1 << (5 - op))));
    char info[160];
    static const char* waves[6] = {"Triangle", "Saw down", "Saw up", "Square", "Sine", "S&H"};
    std::snprintf(info, sizeof info, "%s   ALG %d   FB %d   LFO %s %d   TRANSPOSE %+d", d.name.c_str(), d.voice[134] + 1, d.voice[135],
                  waves[std::min<int>(d.voice[142], 5)], d.voice[137], int(d.voice[144]) - 24);
    if (info != dexedInfoShown_) {
        dexedInfoShown_ = info;
        if (Rml::Element* e = doc_->GetElementById("dexed-info")) e->SetInnerRML(esc(info));
    }
    if (d.name != dexedVoiceShown_) { // the voice drop-down shows the loaded voice when it is in the selected bank
        dexedVoiceShown_ = d.name;
        auto inBank = [&](int b) {
            for (const Dx7Voice& x : dx7Banks_[size_t(b)].voices)
                if (x.name == d.name && std::equal(x.d.begin(), x.d.end(), d.voice.begin())) return true;
            return false;
        };
        const bool picked = dexedBankPicked_;
        dexedBankPicked_ = false;
        if (!picked && (dexedBank_ < 0 || dexedBank_ >= int(dx7Banks_.size()) || !inBank(dexedBank_))) // show the bank the voice is from
            for (int b = 0; b < int(dx7Banks_.size()); ++b)
                if (inBank(b)) {
                    fillDexedVoices(b);
                    dexedVoiceShown_ = d.name;
                    syncing_ = true;
                    if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("dexed-bank"))) sel->SetValue(std::to_string(b));
                    break;
                }
        std::string value;
        if (dexedBank_ >= 0 && dexedBank_ < int(dx7Banks_.size())) {
            const auto& vs = dx7Banks_[size_t(dexedBank_)].voices;
            for (size_t i = 0; i < vs.size() && value.empty(); ++i)
                if (vs[i].name == d.name && std::equal(vs[i].d.begin(), vs[i].d.end(), d.voice.begin())) value = std::to_string(i);
        }
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("dexed-voice"))) sel->SetValue(value);
    }
    syncing_ = false;
}

// Brings one parameter row (made by paramRow) up to date; `shown` remembers the text on screen.
void InstrumentPanel::syncRow(const ParamInfo& p, const std::string& prefix, int i, float v, std::string& shown, bool sliders, const std::string* readout)
{
    const std::string si = std::to_string(i);
    const std::string text = readout ? *readout : FormatParam(p, v);
    bool moveSlider = sliders;
    if (text != shown) {
        shown = text;
        if (p.kind == ParamInfo::Kind::Choice) {
            if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(prefix + "s" + si))) s->SetValue(std::to_string(int(v)));
        } else if (p.kind == ParamInfo::Kind::Toggle) {
            if (Rml::Element* b = doc_->GetElementById(prefix + "s" + si)) b->SetClass("on", v >= .5f);
        } else {
            if (Rml::Element* e = doc_->GetElementById(prefix + "v" + si)) e->SetInnerRML(esc(text));
            moveSlider = true;
        }
    }
    if (moveSlider && (p.kind == ParamInfo::Kind::Linear || p.kind == ParamInfo::Kind::Log))
        if (auto* in = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById(prefix + "s" + si))) {
            char b[32];
            std::snprintf(b, sizeof b, "%.4f", ParamToNorm(p, v));
            if (in->GetValue() != b) in->SetValue(b);
        }
}

void InstrumentPanel::refreshChip(bool sliders)
{
    const ChipParams& m = Audio().chip[State().channel];
    syncing_ = true;
    const auto& ps = ChipParams::Params();
    for (int i = 0; i < ChipParams::kCount; ++i) syncRow(ps[size_t(i)], "chp", i, m.Get(i), chipShown_[size_t(i)], sliders);
    syncing_ = false;
}

void InstrumentPanel::refreshNoise(bool sliders)
{
    const NoiseGenParams& m = Audio().ngen[State().channel];
    syncing_ = true;
    const auto& ps = NoiseGenParams::Params();
    for (int i = 0; i < NoiseGenParams::kCount; ++i) syncRow(ps[size_t(i)], "ngp", i, m.Get(i), ngenShown_[size_t(i)], sliders);
    syncing_ = false;
}

void InstrumentPanel::refreshOld(bool sliders)
{
    const OldParams& m = Audio().old[State().channel];
    syncing_ = true;
    const auto& ps = OldParams::Params();
    for (int i = 0; i < OldParams::kCount; ++i) syncRow(ps[size_t(i)], "olp", i, m.Get(i), oldShown_[size_t(i)], sliders);
    syncing_ = false;
}

void InstrumentPanel::refreshAcid(bool sliders)
{
    const AcidParams& m = Audio().acid[State().channel];
    syncing_ = true;
    const auto& ps = AcidParams::Params();
    for (int i = 0; i < AcidParams::kCount; ++i) syncRow(ps[size_t(i)], "acp", i, m.Get(i), acidShown_[size_t(i)], sliders);
    syncing_ = false;
}

void InstrumentPanel::refreshPad(bool sliders)
{
    const PadParams& m = Audio().pad[State().channel];
    syncing_ = true;
    const auto& ps = PadParams::Params();
    for (int i = PadParams::kFirstRow; i < PadParams::kB1; ++i) syncRow(ps[size_t(i)], "pdp", i, m.Get(i), padShown_[size_t(i)], sliders);
    for (int k = 0; k < 2; ++k) // the A / B buttons
        if (Rml::Element* e = doc_->GetElementById(k ? "pad-setb" : "pad-seta")) e->SetClass("on", HarmonicsView::EditB() == (k == 1));
    syncing_ = false;
}

void InstrumentPanel::refreshGuitar(bool sliders)
{
    const GuitarParams& m = Audio().guitar[State().channel];
    syncing_ = true;
    const auto& ps = GuitarParams::Params();
    for (int i = 0; i < GuitarParams::kCount; ++i) {
        syncRow(ps[size_t(i)], "gtp", i, m.Get(i), guitarShown_[size_t(i)], sliders);
        if (ps[size_t(i)].disabledBy >= 0) // Chord: greyed while the keys choose the chords
            if (Rml::Element* e = doc_->GetElementById("gtps" + std::to_string(i)))
                if (Rml::Element* row = e->GetParentNode()) row->SetClass("dis", m.Get(ps[size_t(i)].disabledBy) != 0);
    }
    syncing_ = false;
    syncPresetHead(3);
}

void InstrumentPanel::refreshWt2(bool sliders)
{
    const Wt2Params& w = Audio().wt2[State().channel];
    syncing_ = true;
    const auto& ps = Wt2Params::Params();
    for (int i = 0; i < Wt2Params::kCount; ++i) {
        syncRow(ps[size_t(i)], "w2p", i, w.Get(i), w2Shown_[size_t(i)], sliders);
        if (ps[size_t(i)].disabledBy >= 0) // greyed while the setting it depends on is on (Poly, LFO sync)
            if (Rml::Element* e = doc_->GetElementById("w2ps" + std::to_string(i)))
                if (Rml::Element* row = e->GetParentNode()) row->SetClass("dis", w.Get(ps[size_t(i)].disabledBy) != 0);
    }
    for (int i : {Wt2Params::kL1Div, Wt2Params::kL2Div, Wt2Params::kStepDiv}) // a division: only when synced (two rows up)
        if (Rml::Element* e = doc_->GetElementById("w2ps" + std::to_string(i)))
            if (Rml::Element* row = e->GetParentNode()) row->SetClass("dis", w.Get(i - 2) == 0);
    static const char* kSel[Wt2Params::kOscs] = {"w2-table-a", "w2-table-b", "w2-table-c"};
    for (int o = 0; o < Wt2Params::kOscs; ++o) {
        if (w.table[o] == w2TableShown_[o]) continue;
        w2TableShown_[o] = w.table[o];
        const bool drawn = w.table[o].rfind("drawn:", 0) == 0;
        std::string value;
        for (size_t i = 0; i < w2Tables_.size(); ++i)
            if (w2Tables_[i].id == w.table[o] || (drawn && w2Tables_[i].id == "drawn:")) value = std::to_string(i);
        if (value.empty() && !w.table[o].empty()) { // a file or a sound from elsewhere (a song, the remote, From audio): list it too
            const bool audio = w.table[o].rfind("audio:", 0) == 0;
            const std::string name = (audio ? "Audio: " : "File: ") + std::filesystem::path(audio ? w.table[o].substr(6) : w.table[o]).stem().string();
            w2Tables_.push_back({name, w.table[o]});
            value = std::to_string(w2Tables_.size() - 1);
            for (const char* id : kSel)
                if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id))) sel->Add(esc(name), value);
        }
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(kSel[o]))) sel->SetValue(value);
        if (Rml::Element* d = doc_->GetElementById("w2-draw-" + std::to_string(o))) d->SetProperty("display", drawn ? "block" : "none");
    }
    for (int o = 0; o < Wt2Params::kOscs; ++o)
        for (int k = 0; k < 2; ++k)
            if (Rml::Element* b = doc_->GetElementById("w2-set" + std::to_string(o) + "-" + std::to_string(k))) b->SetClass("on", Wt2BarsView::EditSet(o) == k);
    syncing_ = false;
    syncPresetHead(1);
}

void InstrumentPanel::refreshOne(bool sliders)
{
    const OneParams& m = Audio().one[State().channel];
    syncing_ = true;
    const auto& ps = OneParams::Params();
    for (const OneParams::Row& r : OneParams::Layout()) {
        if (r.heading) continue;
        const std::string text = m.Text(r.param);
        syncRow(ps[size_t(r.param)], "onp", r.param, m.Get(r.param), oneShown_[size_t(r.param)], sliders, &text);
    }
    // the effect's knobs: named after what they do in this effect (Distortion: amount, tone ...)
    std::string knobs;
    for (int i = 79; i <= 81; ++i) knobs += m.Name(i) + "|";
    if (knobs != oneKnobsShown_) {
        oneKnobsShown_ = knobs;
        for (int i = 79; i <= 81; ++i)
            if (Rml::Element* n = doc_->GetElementById("onpn" + std::to_string(i))) n->SetInnerRML(esc(m.Name(i)));
    }
    if (m.patchFile != sy1FileShown_) { // a patch loaded (here, < >, a file, the remote): its bank and patch in the lists
        sy1FileShown_ = m.patchFile;
        for (size_t b = 0; b < sy1Banks_.size(); ++b) {
            const auto& fs = sy1Banks_[b].files;
            const auto it = std::find(fs.begin(), fs.end(), m.patchFile);
            if (it == fs.end()) continue;
            if (int(b) != sy1Bank_) fillSy1Patches(int(b));
            syncing_ = true;
            if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("one-bank"))) sel->SetValue(std::to_string(b));
            if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("one-patch"))) sel->SetValue(std::to_string(it - fs.begin()));
            syncing_ = false;
            break;
        }
    }
    if (m.patchName != oneNameShown_) {
        oneNameShown_ = m.patchName;
        if (Rml::Element* n = doc_->GetElementById("one-name")) n->SetInnerRML(std::string(kNoTrMark) + esc(m.patchName)); // a patch name: not translated
    }
    syncing_ = false;
}

void InstrumentPanel::refreshSquee(bool sliders)
{
    SqueeParams& q = Audio().squee[State().channel];
    syncing_ = true;
    const auto& ps = SqueeParams::Params();
    for (int i = 0; i < SqueeParams::kCount; ++i) {
        const ParamInfo& p = ps[size_t(i)];
        if (p.kind != ParamInfo::Kind::Linear || i == SqueeParams::kVolume) { syncRow(p, "sqp", i, q.Get(i), sqShown_[size_t(i)], sliders); continue; }
        const std::string text = std::to_string(int(std::lround(q.Get(i)))) + (p.unit[0] ? std::string(" ") + p.unit : ""); // the classic whole numbers
        syncRow(p, "sqp", i, q.Get(i), sqShown_[size_t(i)], sliders, &text);
    }
    const std::string sel = q.bankFile + "|" + std::to_string(q.program);
    if (sel != sqSelShown_) { // a program loaded (here, < >, a file, the remote, a song): its bank and number in the lists
        sqSelShown_ = sel;
        int b = -1;
        for (size_t k = 0; k < squeeBanks_.size(); ++k)
            if (squeeBanks_[k] == q.bankFile) b = int(k);
        if (b < 0 && !q.bankFile.empty()) { fillSqueeBanks(); for (size_t k = 0; k < squeeBanks_.size(); ++k) if (squeeBanks_[k] == q.bankFile) b = int(k); }
        if (b != squeeBank_) fillSqueePrograms(b);
        syncing_ = true;
        if (auto* s1 = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("sq-bank"))) s1->SetValue(b < 0 ? "" : std::to_string(b));
        if (auto* s2 = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("sq-patch"))) s2->SetValue(q.program >= 0 && q.program < int(squeeProgs_.size()) ? std::to_string(q.program) : "");
    }
    if (q.patchName != sqNameShown_) {
        sqNameShown_ = q.patchName;
        if (Rml::Element* n = doc_->GetElementById("sq-name")) n->SetInnerRML(std::string(kNoTrMark) + esc(q.patchName)); // a program name: not translated
    }
    syncing_ = false;
}

void InstrumentPanel::fillSqueeBanks()
{
    namespace fs = std::filesystem;
    squeeBanks_.clear();
    std::error_code ec;
    for (const std::string& dir : {State().root + "/resources/squee", UserFilesDir() + "/squee"})
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            std::string ext = it->path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (ext == ".syx" && it->is_regular_file(ec)) squeeBanks_.push_back(it->path().string());
        }
    std::sort(squeeBanks_.begin(), squeeBanks_.end());
    std::vector<std::string> ok; // only files that hold programs of this kind (a folder may have other synths' dumps)
    for (const std::string& f : squeeBanks_) {
        std::vector<SqueeProgram> progs;
        std::string err;
        if (ReadSqueeBank(f, progs, err)) ok.push_back(f);
    }
    squeeBanks_ = std::move(ok);
    for (int c = 0; c < kChannels; ++c) // a bank a song or the remote loaded from elsewhere: listed too
        if (Audio().IsSquee(c)) {
            const std::string& f = Audio().squee[c].bankFile;
            if (!f.empty() && std::find(squeeBanks_.begin(), squeeBanks_.end(), f) == squeeBanks_.end()) squeeBanks_.push_back(f);
        }
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("sq-bank"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    for (size_t i = 0; i < squeeBanks_.size(); ++i) {
        const std::string name = fs::path(squeeBanks_[i]).stem().string(); // (sorted by path: a folder's banks together)
        sel->Add(std::string(kNoTrMark) + esc(name), std::to_string(i));
    }
    sel->Add(squeeBanks_.empty() ? "(no banks: put .syx files in Documents/citrux-files/squee)" : "(choose a bank)", "");
    sel->SetValue("");
    syncing_ = false;
    squeeBank_ = -2; // (the programs listed again)
    sqSelShown_ = "\x01";
}

void InstrumentPanel::fillSqueePrograms(int bank)
{
    squeeBank_ = bank;
    squeeProgs_.clear();
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("sq-patch"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    if (bank >= 0 && bank < int(squeeBanks_.size())) {
        std::vector<SqueeProgram> progs;
        std::string err;
        ReadSqueeBank(squeeBanks_[size_t(bank)], progs, err);
        for (size_t k = 0; k < progs.size(); ++k) {
            squeeProgs_.push_back(progs[k].name);
            sel->Add(std::string(kNoTrMark) + esc(std::to_string(k + 1) + "  " + progs[k].name), std::to_string(k));
        }
    }
    sel->Add("(choose a program)", "");
    sel->SetValue("");
    syncing_ = false;
}

void InstrumentPanel::stepSquee(int dir)
{
    AppState& st = State();
    SqueeParams& q = Audio().squee[st.channel];
    if (q.bankFile.empty()) {
        if (squeeBanks_.empty()) { st.notify("LOAD A .SYX FIRST: < AND > STEP THROUGH ITS PROGRAMS"); return; }
        std::string err;
        if (!q.LoadProgram(squeeBanks_[dir > 0 ? 0 : squeeBanks_.size() - 1], 0, err)) st.notify(err);
        else st.touch();
        return;
    }
    std::vector<SqueeProgram> progs;
    std::string err, file = q.bankFile;
    if (!ReadSqueeBank(file, progs, err)) { st.notify(err); return; }
    int k = q.program + dir;
    if (k < 0 || k >= int(progs.size())) { // on into the neighbouring bank (the listed ones), else around this one
        const auto it = std::find(squeeBanks_.begin(), squeeBanks_.end(), file);
        if (it != squeeBanks_.end() && squeeBanks_.size() > 1) {
            const int n = int(squeeBanks_.size()), b = int(it - squeeBanks_.begin());
            file = squeeBanks_[size_t(((b + dir) % n + n) % n)];
            if (!ReadSqueeBank(file, progs, err)) { st.notify(err); return; }
        }
        k = dir > 0 ? 0 : int(progs.size()) - 1;
    }
    if (!q.LoadProgram(file, k, err)) st.notify(err);
    else st.touch();
}

void InstrumentPanel::fillSy1Patches(int bank)
{
    sy1Bank_ = bank;
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("one-patch"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    if (bank >= 0 && bank < int(sy1Banks_.size())) {
        const auto& files = sy1Banks_[size_t(bank)].files;
        for (size_t k = 0; k < files.size(); ++k)
            sel->Add(std::string(kNoTrMark) + esc(std::to_string(k + 1) + "  " + Sy1PatchName(files[k])), std::to_string(k));
        sel->Add("(choose a patch)", "");
        sel->SetValue(""); // listed; the loaded patch stays until one is chosen
    }
    syncing_ = false;
}

namespace {
const char* phPrefix(int w) { static const char* k[] = {"mono", "w2", "hex", "gtr", "wt"}; return k[w]; }
const char* phKind(int w) { static const char* k[] = {"mono", "wavetable2", "hexwave", "guitar", "wavetable"}; return k[w]; }
const char* phLabel(int w) { static const char* k[] = {"Mono", "Wavetable 2", "HexWave", "Guitar", "Effect"}; return k[w]; }
int phOf(int ch) // the preset header of the channel's synth, -1: none
{
    const Engine& eng = Audio();
    return eng.IsMono(ch) ? 0 : eng.IsWt2(ch) ? 1 : eng.IsHexSynth(ch) ? 2 : eng.IsGuitar(ch) ? 3 : eng.IsWavetable(ch) ? 4 : -1;
}
} // namespace

void InstrumentPanel::fillPresetBanks(int w)
{
    PresetHead& h = ph_[w];
    h.banks = FindPresetBanks(phKind(w));
    h.revision = State().presetRevision;
    h.fileShown = "\x01";
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(std::string(phPrefix(w)) + "-pbank"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    for (size_t i = 0; i < h.banks.size(); ++i) {
        const std::string name = h.banks[i].name.empty() ? std::string(phLabel(w)) : h.banks[i].name;
        sel->Add(std::string(kNoTrMark) + esc(name + " (" + std::to_string(h.banks[i].files.size()) + ")"), std::to_string(i));
    }
    if (h.banks.empty()) sel->Add("(no presets yet: Save preset... puts one here)", "");
    syncing_ = false;
    fillPresetPatches(w, h.banks.empty() ? -1 : 0);
}

void InstrumentPanel::fillPresetPatches(int w, int bank)
{
    PresetHead& h = ph_[w];
    h.bank = bank;
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(std::string(phPrefix(w)) + "-ppatch"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    if (bank >= 0 && bank < int(h.banks.size())) {
        const auto& files = h.banks[size_t(bank)].files;
        for (size_t k = 0; k < files.size(); ++k)
            sel->Add(std::string(kNoTrMark) + esc(std::to_string(k + 1) + "  " + std::filesystem::path(files[k]).stem().string()), std::to_string(k));
        if (auto* b = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(std::string(phPrefix(w)) + "-pbank"))) b->SetValue(std::to_string(bank));
    }
    sel->Add("(choose a preset)", "");
    sel->SetValue(""); // listed; the loaded preset stays until one is chosen
    syncing_ = false;
}

void InstrumentPanel::syncPresetHead(int w)
{
    PresetHead& h = ph_[w];
    if (h.revision != State().presetRevision) fillPresetBanks(w); // first time, or a preset saved
    std::string* file = nullptr;
    const std::string* name = PresetNameOf(State().channel, &file);
    if (!name) return;
    if (*file != h.fileShown) { // a preset loaded (here, the menu, the browser, the remote): its bank and place in the lists
        h.fileShown = *file;
        for (size_t b = 0; b < h.banks.size(); ++b) {
            const auto& fs = h.banks[b].files;
            const auto it = std::find(fs.begin(), fs.end(), *file);
            if (it == fs.end()) continue;
            if (int(b) != h.bank) fillPresetPatches(w, int(b));
            syncing_ = true;
            if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(std::string(phPrefix(w)) + "-ppatch"))) sel->SetValue(std::to_string(it - fs.begin()));
            syncing_ = false;
            break;
        }
    }
    if (*name != h.nameShown) {
        h.nameShown = *name;
        if (Rml::Element* n = doc_->GetElementById(std::string(phPrefix(w)) + "-pname")) n->SetInnerRML(std::string(kNoTrMark) + esc(*name));
    }
}

void InstrumentPanel::stepPreset(int dir)
{
    AppState& st = State();
    std::string* file = nullptr;
    if (!PresetNameOf(st.channel, &file)) return;
    const int w = phOf(st.channel);
    if (w < 0) return;
    PresetHead& h = ph_[w];
    if (h.revision != st.presetRevision) fillPresetBanks(w);
    if (h.banks.empty()) { st.notify("NO PRESETS YET"); return; }
    int b = -1, at = -1;
    for (size_t i = 0; i < h.banks.size() && b < 0; ++i) {
        const auto& fs = h.banks[i].files;
        if (const auto it = std::find(fs.begin(), fs.end(), *file); it != fs.end()) { b = int(i); at = int(it - fs.begin()); }
    }
    if (b < 0) { b = std::clamp(h.bank, 0, int(h.banks.size()) - 1); at = dir > 0 ? -1 : 0; } // not from a bank: from the listed one's start / end
    const auto& fs = h.banks[size_t(b)].files;
    const int n = int(fs.size());
    std::string err;
    if (!LoadInstrumentPreset(st.channel, fs[size_t(((at + dir) % n + n) % n)], err)) st.notify(err);
}

void InstrumentPanel::stepSy1(int dir)
{
    AppState& st = State();
    OneParams& op = Audio().one[st.channel];
    namespace fs = std::filesystem;
    if (op.patchFile.empty()) { st.notify("LOAD A .SY1 PATCH FIRST: < AND > STEP THROUGH ITS FOLDER"); return; }
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& f : fs::directory_iterator(fs::path(op.patchFile).parent_path(), ec)) {
        std::string ext = f.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (ext == ".sy1" && f.is_regular_file(ec)) files.push_back(f.path().string());
    }
    if (files.empty()) { st.notify("NO .SY1 PATCHES NEXT TO IT"); return; }
    std::sort(files.begin(), files.end());
    const auto it = std::find(files.begin(), files.end(), op.patchFile);
    const int n = int(files.size());
    const int at = it == files.end() ? (dir > 0 ? -1 : 0) : int(it - files.begin());
    const std::string next = files[size_t(((at + dir) % n + n) % n)];
    std::string err;
    if (!op.LoadSy1(next, err)) st.notify(err);
    else st.touch();
}

void InstrumentPanel::refreshString(bool sliders)
{
    const StringParams& m = Audio().strings[State().channel];
    syncing_ = true;
    const auto& ps = StringParams::Params();
    for (int i = 0; i < StringParams::kCount; ++i) {
        syncRow(ps[size_t(i)], "stp", i, m.Get(i), stringShown_[size_t(i)], sliders);
        if (ps[size_t(i)].disabledBy >= 0) // free-running LFO rate: greyed while synced to the tempo
            if (Rml::Element* e = doc_->GetElementById("mnps" + std::to_string(i)))
                if (Rml::Element* row = e->GetParentNode()) row->SetClass("dis", m.Get(ps[size_t(i)].disabledBy) != 0);
    }
    syncing_ = false;
}

void InstrumentPanel::refreshMono(bool sliders)
{
    const MonoParams& m = Audio().mono[State().channel];
    syncing_ = true;
    const auto& ps = MonoParams::Params();
    for (int i = 0; i < MonoParams::kCount; ++i) {
        syncRow(ps[size_t(i)], "mnp", i, m.Get(i), monoShown_[size_t(i)], sliders);
        if (ps[size_t(i)].disabledBy >= 0) // free-running LFO rate: greyed while synced to the tempo
            if (Rml::Element* e = doc_->GetElementById("mnps" + std::to_string(i)))
                if (Rml::Element* row = e->GetParentNode()) row->SetClass("dis", m.Get(ps[size_t(i)].disabledBy) != 0);
    }
    syncing_ = false;
    syncPresetHead(0);
}

void InstrumentPanel::refreshDrum(bool sliders)
{
    const int ch = State().channel;
    const DrumKit& kit = Audio().drum[ch];
    const int sel = std::clamp(kit.selected, 0, DrumKit::kPads - 1);
    if (sel != drumShownPad_) { // another pad: every row from its values
        drumShownPad_ = sel;
        drumShown_.assign(size_t(DrumPadParams::kCount), std::string("\x01"));
        sliders = true;
    }
    std::string sig = std::to_string(sel);
    for (int p = 0; p < DrumKit::kPads; ++p)
        sig += "|" + kit.PadName(p) + "," + std::to_string(int(kit.Get(p, DrumPadParams::kKey))) + "," + std::to_string(int(kit.Get(p, DrumPadParams::kModel)));
    if (sig != drumSig_) { // the pad list: number, name, key
        drumSig_ = sig;
        if (auto* box = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("drum-padsel"))) {
            syncing_ = true;
            box->RemoveAll();
            for (int i = 0; i < DrumKit::kPads; ++i) {
                const int key = DrumPadParams::KeyOf(kit.Get(i, DrumPadParams::kKey));
                const char* model = DrumPadParams::Params()[DrumPadParams::kModel].choices[size_t(kit.Get(i, DrumPadParams::kModel))];
                box->Add(esc(std::to_string(i + 1) + " · " + kit.PadName(i) + "  (" + (key < 0 ? std::string("no key") : std::to_string(key)) + ", " + model + ")"),
                         std::to_string(i));
            }
            box->SetValue(std::to_string(sel));
            syncing_ = false;
        }
    }
    syncing_ = true;
    const auto& ps = DrumPadParams::Params();
    for (int i = 0; i < DrumPadParams::kCount; ++i) syncRow(ps[size_t(i)], "drp", i, kit.Get(sel, i), drumShown_[size_t(i)], sliders);
    syncing_ = false;
}

// the window's row i -> the parameter: 0 Starting note, 1.. the selected pad's
static int dsampIndex(int i) { return i == 0 ? DrumSamplerParams::kStart : DrumSamplerParams::Index(std::clamp(State().drumPad, 0, 15), i - 1); }

void InstrumentPanel::refreshDSamp(bool sliders)
{
    Engine& eng = Audio();
    const int ch = State().channel;
    const int pad = std::clamp(State().drumPad, 0, DrumSamplerParams::kPads - 1);
    if (pad != dsampShownPad_) { // another pad: every row from its values
        dsampShownPad_ = pad;
        dsampShown_.assign(DrumSamplerParams::PadParams().size(), std::string("\x01"));
        sliders = true;
    }
    syncing_ = true;
    const auto& ps = DrumSamplerParams::PadParams();
    for (int i = 0; i < int(ps.size()); ++i) syncRow(ps[size_t(i)], "dsp", i, eng.dsamp[ch].Get(dsampIndex(i)), dsampShown_[size_t(i)], sliders);
    syncing_ = false;
    auto pads = eng.DrumPads(ch);
    const auto& smp = pads ? pads->pad[pad] : nullptr;
    char b[256];
    std::snprintf(b, sizeof b, "%d  %s  %s", pad + 1, noteName(eng.dsamp[ch].StartKey() + pad).c_str(), smp ? smp->name.c_str() : "(empty)");
    if (Rml::Element* e = doc_->GetElementById("dsamp-name"))
        if (e->GetInnerRML() != esc(b)) e->SetInnerRML(esc(b));
}

void InstrumentPanel::refreshGranular(bool sliders)
{
    Engine& eng = Audio();
    const int ch = State().channel;
    syncing_ = true;
    const auto& ps = GranularParams::Params();
    for (int i = 0; i < GranularParams::kCount; ++i) syncRow(ps[size_t(i)], "grp", i, eng.gran[ch].Get(i), granShown_[size_t(i)], sliders);
    syncing_ = false;
    auto smp = eng.GranularSample(ch);
    char b[256];
    if (smp) std::snprintf(b, sizeof b, "%s   %.2f s  %s", smp->name.c_str(), smp->Seconds(), smp->channels == 2 ? "stereo" : "mono");
    else std::snprintf(b, sizeof b, "no sample");
    const std::string shown = (smp ? std::string(kNoTrMark) : std::string()) + esc(b);
    if (Rml::Element* e = doc_->GetElementById("gran-name"))
        if (e->GetInnerRML() != shown) e->SetInnerRML(shown);
}

void InstrumentPanel::refreshAdditive(bool sliders)
{
    Engine& eng = Audio();
    const int ch = State().channel;
    syncing_ = true;
    const auto& ps = AdditiveParams::Params();
    for (int i = AdditiveParams::kFirstRow; i < AdditiveParams::kB1; ++i) syncRow(ps[size_t(i)], "adp", i, eng.additive[ch].Get(i), addShown_[size_t(i)], sliders);
    for (int k = 0; k < 2; ++k) // the A / B buttons
        if (Rml::Element* e = doc_->GetElementById(k ? "add-setb" : "add-seta")) e->SetClass("on", HarmonicsView::EditB() == (k == 1));
    syncing_ = false;
}

void InstrumentPanel::refreshSpectral(bool sliders)
{
    Engine& eng = Audio();
    const int ch = State().channel;
    syncing_ = true;
    const auto& ps = SpectralParams::Params();
    for (int i = 0; i < SpectralParams::kCount; ++i) syncRow(ps[size_t(i)], "spp", i, eng.spectral[ch].Get(i), spcShown_[size_t(i)], sliders);
    syncing_ = false;
    // the paint tool shown as pressed
    for (int k = 0; k < 5; ++k)
        if (Rml::Element* b = doc_->GetElementById("spct" + std::to_string(k))) b->SetClass("on", SpectralCanvas::Settings().tool == k);
}

void InstrumentPanel::refreshVocal(bool sliders)
{
    Engine& eng = Audio();
    const int ch = State().channel;
    syncing_ = true;
    const auto& ps = VocalParams::Params();
    for (int i = 0; i < VocalParams::kCount; ++i) syncRow(ps[size_t(i)], "vcp", i, eng.vocal[ch].Get(i), vocalShown_[size_t(i)], sliders);
    // the voices found (read again when the window shows another channel), the one in use
    const std::string cur = eng.VocalVoice(ch);
    if (sliders || vocalSig_.empty() || vocalSig_.rfind(cur + "|", 0) != 0) { // (another voice: next frame, not in its own event)
        const auto files = VocalVoiceFiles();
        std::string sig = cur + "|";
        for (const auto& f : files) sig += f + "|";
        if (sig != vocalSig_) {
            vocalSig_ = sig;
            if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("vocal-voice"))) {
                sel->RemoveAll();
                bool found = cur.empty();
                if (cur.empty()) sel->Add(files.empty() ? "(none found)" : "(none)", "");
                for (const auto& f : files) { sel->Add(std::filesystem::path(f).filename().string(), f); found |= f == cur; }
                if (!found) sel->Add(std::filesystem::path(cur).filename().string() + " (elsewhere)", cur);
                sel->SetValue(cur);
            }
            std::string hint;
            if (files.empty() && cur.empty())
                hint = "No MBROLA voices found. Download one (e.g. us1 from github.com/numediart/MBROLA-voices, the file in data/us1) into Documents/citrux-files/voices, then pick it here.";
            if (Rml::Element* h = doc_->GetElementById("vocal-hint")) { // only when there is nothing to pick
                h->SetInnerRML(esc(hint));
                h->SetProperty("display", hint.empty() ? "none" : "block");
            }
        }
    }
    syncing_ = false;
}

void InstrumentPanel::refreshSlicer(bool sliders)
{
    Engine& eng = Audio();
    const int ch = State().channel;
    syncing_ = true;
    const auto& ps = SlicerParams::Params();
    for (int i = 0; i < SlicerParams::kCount; ++i) {
        syncRow(ps[size_t(i)], "slp", i, eng.slicer[ch].Get(i), slicerShown_[size_t(i)], sliders);
        if (i == SlicerParams::kSensitivity) // only for transient slicing
            if (Rml::Element* e = doc_->GetElementById("slps" + std::to_string(i)))
                if (Rml::Element* row = e->GetParentNode()) row->SetClass("dis", eng.slicer[ch].Get(SlicerParams::kSliceMode) != 0);
    }
    auto set = eng.Slices(ch);
    const std::string name = set && set->sample ? set->sample->name + "   " + std::to_string(set->starts.size()) + " slices" : std::string("no loop");
    if (Rml::Element* e = doc_->GetElementById("slc-name"))
        if (e->GetInnerRML() != name) e->SetInnerRML(name);
    const bool rev = set && State().slicerSel >= 0 && State().slicerSel < int(set->reverse.size()) && set->reverse[size_t(State().slicerSel)];
    if (Rml::Element* b = doc_->GetElementById("slc-rev")) b->SetClass("on", rev);
    syncing_ = false;
}

void InstrumentPanel::refreshWt(bool sliders)
{
    const WtParams& w = Audio().wt[State().channel];
    syncing_ = true;
    const auto& ps = WtParams::Params();
    for (int i = 0; i < WtParams::kCount; ++i) {
        syncRow(ps[size_t(i)], "wtp", i, w.Get(i), wtShown_[size_t(i)], sliders);
        if (ps[size_t(i)].disabledBy >= 0) // Legato / Porta time: greyed while Poly is on
            if (Rml::Element* e = doc_->GetElementById("wtps" + std::to_string(i)))
                if (Rml::Element* row = e->GetParentNode()) row->SetClass("dis", w.Get(ps[size_t(i)].disabledBy) != 0);
    }
    for (int o = 0; o < 2; ++o) // the table drop-downs show the loaded tables
        if (w.table[o] != wtTableShown_[o]) {
            wtTableShown_[o] = w.table[o];
            std::string value;
            for (size_t i = 0; i < wtTables_.size(); ++i)
                if (wtTables_[i].id == w.table[o]) value = std::to_string(i);
            if (value.empty() && !w.table[o].empty()) { // a file from elsewhere (a song, the remote): list it too
                const std::string name = std::filesystem::path(w.table[o]).stem().string();
                wtTables_.push_back({name, w.table[o]});
                value = std::to_string(wtTables_.size() - 1);
                for (const char* id : {"wt-table-a", "wt-table-b"})
                    if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(id))) sel->Add(esc("File: " + name), value);
            }
            if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById(o ? "wt-table-b" : "wt-table-a"))) sel->SetValue(value);
        }
    syncing_ = false;
    syncPresetHead(4);
}

void InstrumentPanel::refreshHex(bool sliders)
{
    const HexParams& hp = Audio().hex[State().channel];
    const auto& ps = HexParams::Params();
    syncing_ = true;
    for (size_t i = 0; i < ps.size(); ++i) {
        const ParamInfo& p = ps[i];
        const std::string si = std::to_string(i);
        const float v = hp.Get(int(i));
        const std::string text = FormatParam(p, v);
        if (text != hexShown_[i]) {
            hexShown_[i] = text;
            if (p.kind == ParamInfo::Kind::Choice) {
                if (auto* s = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("hxs" + si))) s->SetValue(std::to_string(int(v)));
            } else if (p.kind == ParamInfo::Kind::Toggle) {
                if (Rml::Element* b = doc_->GetElementById("hxs" + si)) b->SetClass("on", v >= .5f);
            } else {
                if (Rml::Element* e = doc_->GetElementById("hxv" + si)) e->SetInnerRML(esc(text));
                sliders = true;
            }
        }
        if (sliders && (p.kind == ParamInfo::Kind::Linear || p.kind == ParamInfo::Kind::Log))
            if (auto* in = dynamic_cast<Rml::ElementFormControlInput*>(doc_->GetElementById("hxs" + si))) {
                char b[32];
                std::snprintf(b, sizeof b, "%.4f", ParamToNorm(p, v));
                if (in->GetValue() != b) in->SetValue(b);
            }
        if (p.disabledBy >= 0) // Legato / Porta time: greyed while Poly is on
            if (Rml::Element* e = doc_->GetElementById("hxs" + si))
                if (Rml::Element* row = e->GetParentNode()) row->SetClass("dis", hp.Get(p.disabledBy) != 0);
    }
    syncing_ = false;
    syncPresetHead(2);
}

void InstrumentPanel::fillPresets(int ch)
{
    auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("inst-preset"));
    if (!sel) return;
    syncing_ = true;
    sel->RemoveAll();
    char b[96];
    for (const Preset& p : Audio().Presets(ch)) {
        std::snprintf(b, sizeof b, "%03d:%03d %s", p.bank, p.program, p.name.c_str());
        sel->Add(esc(b), presetValue(p.bank, p.program));
    }
    presetValue_.clear();
    syncing_ = false;
}

void InstrumentPanel::Update()
{
    Engine& eng = Audio();
    AppState& st = State();
    const int ch = st.channel;
    // preset files: load / save from the menu or the browser
    if (st.fileKind == "instload" || st.fileKind == "instsave") {
        const std::string kind = st.fileKind, path = st.filePath;
        st.fileKind.clear();
        std::string err;
        if (kind == "instsave") {
            if (SaveInstrumentPreset(ch, path, err)) { ++st.presetRevision; st.notify("SAVED " + std::filesystem::path(path).stem().string()); }
            else st.notify(err);
        } else if (LoadInstrumentPreset(ch, path, err)) {
            hexChannel_ = wtChannel_ = dexedChannel_ = -1; // rows and sliders from the new values
            wtTableShown_[0] = wtTableShown_[1] = dexedVoiceShown_ = "\x01";
            st.openInstrument = true;
            st.notify("LOADED " + std::filesystem::path(path).stem().string());
        } else st.notify(err);
    }
    const std::string synthKind = InstrumentKind(ch);
    const bool smpMenu = synthKind.empty() && eng.IsSampler(ch) && !IsClipChannel(ch); // the Sampler: its sample's edits
    if (Rml::Element* b = doc_->GetElementById("inst-menu-btn")) {
        const bool off = synthKind.empty() && !smpMenu;
        if (b->IsClassSet("off") != off) {
            b->SetClass("off", off);
            if (Rml::Element* m = doc_->GetElementById("instmenu")) m->SetClass("open", false);
        }
    }
    if (Rml::Element* m = doc_->GetElementById("instmenu")) { // presets for the synths, sample edits for the Sampler
        Rml::ElementList items;
        m->GetElementsByClassName(items, "ipset");
        for (Rml::Element* e : items) e->SetProperty("display", smpMenu ? "none" : "block");
        items.clear();
        m->GetElementsByClassName(items, "ipsmp");
        const bool hasSmp = smpMenu && eng.ChannelSample(ch);
        const bool range = hasSmp && st.smpRangeCh == ch && st.smpRangeA >= 0;
        for (Rml::Element* e : items) {
            e->SetProperty("display", smpMenu ? "block" : "none");
            e->SetClass("dis", e->GetId() == "mi-smpnorm" ? !hasSmp : !range);
        }
    }
    const bool sfOn = eng.HasSoundFont(ch) && !eng.IsSampler(ch) && !eng.IsSynth(ch);
    { // the preset list is the channel's SoundFont's
        const std::string key = std::to_string(ch) + "|" + eng.ChannelSoundFont(ch) + "|" + std::to_string(st.sfRevision);
        if (key != presetsFor_) { presetsFor_ = key; fillPresets(ch); }
    }
    if (sfOn) refreshSf(ch != sfChannel_ || st.sfRevision != lastSfRev_);
    sfChannel_ = sfOn ? ch : -1;
    lastSfRev_ = st.sfRevision;

    const bool smp = eng.IsSampler(ch), hx = eng.IsHexSynth(ch), wtOn = eng.IsWavetable(ch), dxOn = eng.IsDexed(ch), mnOn = eng.IsMono(ch);
    if (mnOn) refreshMono(ch != monoChannel_);
    monoChannel_ = mnOn ? ch : -1;
    const bool stOn = eng.IsString(ch);
    if (stOn) refreshString(ch != stringChannel_);
    stringChannel_ = stOn ? ch : -1;
    const bool pdOn = eng.IsPad(ch);
    if (pdOn) refreshPad(ch != padChannel_);
    padChannel_ = pdOn ? ch : -1;
    const bool gtOn = eng.IsGuitar(ch);
    if (gtOn) refreshGuitar(ch != guitarChannel_);
    guitarChannel_ = gtOn ? ch : -1;
    const bool w2On = eng.IsWt2(ch);
    if (w2On) refreshWt2(ch != w2Channel_);
    w2Channel_ = w2On ? ch : -1;
    const bool sqOn = eng.IsSquee(ch);
    if (sqOn) refreshSquee(ch != squeeChannel_);
    squeeChannel_ = sqOn ? ch : -1;
    const bool onOn = eng.IsOne(ch);
    if (onOn) refreshOne(ch != oneChannel_);
    oneChannel_ = onOn ? ch : -1;
    const bool acOn = eng.IsAcid(ch);
    if (acOn) refreshAcid(ch != acidChannel_);
    acidChannel_ = acOn ? ch : -1;
    const bool olOn = eng.IsOldtimer(ch);
    if (olOn) refreshOld(ch != oldChannel_);
    oldChannel_ = olOn ? ch : -1;
    const bool ngOn = eng.IsNoiseGen(ch);
    if (ngOn) refreshNoise(ch != ngenChannel_);
    ngenChannel_ = ngOn ? ch : -1;
    const bool cpOn = eng.IsChip(ch);
    if (cpOn) refreshChip(ch != chipChannel_);
    chipChannel_ = cpOn ? ch : -1;
    { // automated parameters: their names in green (checked when the lanes or the channel change)
        std::string asig = std::to_string(ch) + "|" + std::to_string(st.songRevision) + "|" + std::to_string(eng.FxRevision());
        if (asig != autoSig_) {
            autoSig_ = asig;
            static const std::pair<const char*, const char*> kRows[] = {{"mnp", "mono"}, {"wtp", "wt"}, {"hx", "hex"}, {"dxp", "fm"}, {"sfp", "sfenv"}, {"slp", "slicer"}, {"stp", "string"}, {"acp", "acid"}, {"olp", "oldtimer"}, {"ngp", "noise"}, {"chp", "chip"}, {"vcp", "vocal"}, {"grp", "granular"}, {"adp", "additive"}, {"spp", "spectral"}, {"gtp", "guitar"}, {"pdp", "pad"}, {"onp", "one"}, {"w2p", "wt2"}, {"sqp", "squee"}};
            static const int kCounts[] = {MonoParams::kCount, WtParams::kCount, HexParams::kCount, DexedParams::kCount, SfParams::kCount, SlicerParams::kCount, StringParams::kCount, AcidParams::kCount, OldParams::kCount, NoiseGenParams::kCount, ChipParams::kCount, VocalParams::kCount, GranularParams::kCount, AdditiveParams::kCount, SpectralParams::kCount, GuitarParams::kCount, PadParams::kCount, OneParams::kCount, Wt2Params::kCount, SqueeParams::kCount};
            static_assert(std::size(kRows) == std::size(kCounts), "a count for every instrument's rows");
            for (size_t r = 0; r < std::size(kRows); ++r)
                for (int i = 0; i < kCounts[r]; ++i)
                    if (Rml::Element* n = doc_->GetElementById(std::string(kRows[r].first) + "n" + std::to_string(i))) {
                        const std::string target = std::string(kRows[r].second) + ":" + AutoChainToken(ch) + ":" + std::to_string(i);
                        n->SetClass("auto", IsAutomated(target));
                        n->SetClass("mod", IsModulated(target)); // a modulator moves it
                    }
        }
    }
    const bool drOn = eng.IsDrumSynth(ch);
    if (drOn) { // the selected pad's automated rows in green
        const int sel = std::clamp(eng.drum[ch].selected, 0, DrumKit::kPads - 1);
        const std::string dsig = std::to_string(ch) + "|" + std::to_string(sel) + "|" + std::to_string(st.songRevision);
        if (dsig != drumAutoSig_) {
            drumAutoSig_ = dsig;
            for (int i = 0; i < DrumPadParams::kCount; ++i)
                if (Rml::Element* n = doc_->GetElementById("drpn" + std::to_string(i)))
                    n->SetClass("auto", IsAutomated("drums:" + AutoChainToken(ch) + ":" + std::to_string(sel * DrumPadParams::kCount + i)));
        }
    }
    const bool grOn = eng.IsGranular(ch);
    if (grOn) refreshGranular(ch != granChannel_);
    granChannel_ = grOn ? ch : -1;
    const bool adOn = eng.IsAdditive(ch);
    if (adOn) refreshAdditive(ch != addChannel_);
    addChannel_ = adOn ? ch : -1;
    const bool spOn = eng.IsSpectral(ch);
    if (spOn) refreshSpectral(ch != spcChannel_);
    spcChannel_ = spOn ? ch : -1;
    const bool vcOn = eng.IsVocal(ch);
    if (vcOn) refreshVocal(ch != vocalChannel_);
    vocalChannel_ = vcOn ? ch : -1;
    const bool dsOn = eng.IsDrumSampler(ch);
    if (dsOn) refreshDSamp(ch != dsampChannel_);
    dsampChannel_ = dsOn ? ch : -1;
    if (drOn) refreshDrum(ch != drumChannel_);
    drumChannel_ = drOn ? ch : -1;
    const bool slOn = eng.IsSlicer(ch);
    if (slOn) refreshSlicer(ch != slicerChannel_);
    slicerChannel_ = slOn ? ch : -1;
    if (dxOn) refreshDexed(ch != dexedChannel_);
    dexedChannel_ = dxOn ? ch : -1;
    if (wtOn) refreshWt(ch != wtChannel_);
    wtChannel_ = wtOn ? ch : -1;
    if (hx) refreshHex(ch != hexChannel_);
    hexChannel_ = hx ? ch : -1;
    auto sample = eng.ChannelSample(ch);
    const SamplerParams& p = eng.sampler[ch];
    char b[200];
    std::snprintf(b, sizeof b, "%d|%d%d%d%d%d|%p|%d|%d%d%d%d|%g|%g|%g|%g|%g|%d|%s", ch, int(smp), int(hx), int(wtOn), int(dxOn), int(sfOn), (const void*)sample.get(), st.sfRevision, p.root.load(),
                  int(p.oneShot.load()), int(p.reverse.load()), int(p.loop.load()), p.attack.load(), p.release.load(), p.start.load(), p.end.load(), p.fadeOut.load(),
                  int(p.clip.load()), eng.ChannelName(ch).c_str());
    if (sig_ != b) {
        sig_ = b;
        auto set = [&](const char* id, const std::string& v) { if (auto* e = doc_->GetElementById(id)) e->SetInnerRML(esc(v)); };
        auto show = [&](const char* id, bool on) { // shown: the stylesheet's display (a forced flex drops a button's text)
            if (auto* e = doc_->GetElementById(id)) on ? e->RemoveProperty("display") : (void)e->SetProperty("display", "none");
        };
        if (IsClipChannel(ch)) std::snprintf(b, sizeof b, "Audio clip - %s", sample ? sample->name.c_str() : "(empty)");
        else std::snprintf(b, sizeof b, "Instrument - CH %02d %s", ch + 1, eng.ChannelName(ch).c_str());
        set("inst-title", b);
        show("inst-sf", sfOn);
        show("inst-dexed", dxOn);
        show("inst-wt", wtOn);
        show("inst-smp", smp);
        show("inst-hex", hx);
        show("inst-mono", mnOn);
        show("inst-string", eng.IsString(ch));
        show("inst-guitar", eng.IsGuitar(ch));
        show("inst-pad", eng.IsPad(ch));
        show("inst-one", eng.IsOne(ch));
        show("inst-wt2", eng.IsWt2(ch));
        show("inst-squee", eng.IsSquee(ch));
        show("inst-acid", eng.IsAcid(ch));
        show("inst-oldtimer", eng.IsOldtimer(ch));
        show("inst-noise", eng.IsNoiseGen(ch));
        show("inst-chip", eng.IsChip(ch));
        show("inst-empty", eng.IsEmptyChannel(ch));
        show("inst-slicer", eng.IsSlicer(ch));
        show("inst-drum", eng.IsDrumSynth(ch));
        show("inst-dsamp", eng.IsDrumSampler(ch));
        show("inst-vocal", eng.IsVocal(ch));
        show("inst-granular", eng.IsGranular(ch));
        show("inst-additive", eng.IsAdditive(ch));
        show("inst-spectral", eng.IsSpectral(ch));
        if (sample) {
            std::snprintf(b, sizeof b, "%s   %.2f s  %s  %d kHz", sample->name.c_str(), sample->Seconds(), sample->channels == 2 ? "stereo" : "mono",
                          (sample->rate + 500) / 1000);
            set("inst-smpname", std::string(kNoTrMark) + b); // a file name: not translated
        } else set("inst-smpname", "no sample: Choose... or click one in the browser's Samples tab");
        set("smp-root", noteName(p.root));
        // a Audio Clip: fade in / fade out instead of root, 1-shot, attack, release
        const bool clip = p.clip.load();
        show("smp-root-c", !clip);
        show("smp-oneshot", !clip);
        show("smp-loop", !clip);
        show("smp-attack-c", !clip);
        show("smp-release-c", !clip);
        show("smp-fadein-c", clip);
        show("smp-fadeout-c", clip);
        set("smp-fadein", fmtTime(p.attack));
        set("smp-fadeout", fmtTime(p.fadeOut));
        set("smp-attack", fmtTime(p.attack));
        set("smp-release", fmtTime(p.release));
        set("smp-start", fmtPct(p.start));
        set("smp-end", fmtPct(p.end));
        if (auto* e = doc_->GetElementById("smp-oneshot")) e->SetClass("on", p.oneShot.load());
        if (auto* e = doc_->GetElementById("smp-reverse")) e->SetClass("on", p.reverse.load());
        if (auto* e = doc_->GetElementById("smp-loop")) e->SetClass("on", p.loop.load());
    }
    // the preset drop-down follows the channel
    const std::string v = presetValue(eng.ChannelBank(ch), eng.ChannelProgram(ch));
    if (v != presetValue_) {
        presetValue_ = v;
        if (auto* sel = dynamic_cast<Rml::ElementFormControlSelect*>(doc_->GetElementById("inst-preset"))) {
            syncing_ = true;
            sel->SetValue(v);
            syncing_ = false;
        }
    }
}

void InstrumentPanel::stepParam(const std::string& name, int dir, bool fine)
{
    SamplerParams& p = Audio().sampler[State().channel];
    const float pct = fine ? .001f : .01f;
    if (name == "root") p.root = std::clamp(p.root + dir, 0, 127);
    else if (name == "attack") p.attack = stepTime(p.attack, dir);
    else if (name == "release") p.release = stepTime(p.release, dir);
    else if (name == "fadeout") p.fadeOut = stepTime(p.fadeOut, dir);
    else if (name == "start") p.start = std::clamp(p.start + dir * pct, 0.f, p.end - .001f);
    else if (name == "end") p.end = std::clamp(p.end + dir * pct, p.start + .001f, 1.f);
    if (name == "start" || name == "end") SyncClipPattern(State().channel); // an audio clip follows its trim
    if (IsClipChannel(State().channel)) State().touch(); // its playlist clips show the fades
}

void InstrumentPanel::ProcessEvent(Rml::Event& e)
{
    Engine& eng = Audio();
    AppState& st = State();
    const int ch = st.channel;
    Rml::Element* t = e.GetTargetElement();
    if (e.GetId() == Rml::EventId::Mousedown) { // right-click a parameter's name: automate it
        if (e.GetParameter<int>("button", 0) != 1) return;
        for (Rml::Element* x = t; x; x = x->GetParentNode())
            if (x->HasAttribute("drpdef") && eng.IsDrumSynth(ch)) { // a Drum Synth row: the selected pad's parameter
                const int flat = std::clamp(eng.drum[ch].selected, 0, DrumKit::kPads - 1) * DrumPadParams::kCount + x->GetAttribute<int>("drpdef", 0);
                if (!DrumPadParams::Automatable(flat)) { st.notify("MODEL, KEY AND CHOKE ARE NOT AUTOMATED"); return; }
                const std::string target = "drums:" + AutoChainToken(ch) + ":" + std::to_string(flat);
                if (AddAutomationLane(target)) { st.openAutomation = true; st.notify("AUTOMATION: " + DescribeAutoTarget(target).label); }
                return;
            }
        static const std::pair<const char*, const char*> kRows[] = {{"mnpdef", "mono"}, {"wtpdef", "wt"}, {"hxdef", "hex"}, {"dxpdef", "fm"}, {"sfpdef", "sfenv"}, {"slpdef", "slicer"}, {"stpdef", "string"}, {"acpdef", "acid"}, {"olpdef", "oldtimer"}, {"ngpdef", "noise"}, {"chpdef", "chip"}, {"vcpdef", "vocal"}, {"grpdef", "granular"}, {"adpdef", "additive"}, {"sppdef", "spectral"}, {"gtpdef", "guitar"}, {"pdpdef", "pad"}, {"onpdef", "one"}, {"w2pdef", "wt2"}, {"sqpdef", "squee"}};
        for (Rml::Element* x = t; x; x = x->GetParentNode())
            for (const auto& [attr, token] : kRows)
                if (x->HasAttribute(attr)) {
                    const std::string target = std::string(token) + ":" + AutoChainToken(ch) + ":" + std::to_string(x->GetAttribute<int>(attr, 0));
                    if (AddAutomationLane(target)) { st.openAutomation = true; st.notify("AUTOMATION: " + DescribeAutoTarget(target).label); }
                    return;
                }
        return;
    }
    if (e.GetId() == Rml::EventId::Change && (t->GetId() == "spc-size" || t->GetId() == "spc-soft" || t->GetId() == "spc-strength")) { // Spectral: the brush
        const int v = std::atoi(e.GetParameter<Rml::String>("value", "0").c_str());
        SpectralCanvas::Tools& tl = SpectralCanvas::Settings();
        if (t->GetId() == "spc-size") tl.size = std::clamp(v, 1, 64);
        else if (t->GetId() == "spc-soft") tl.softness = std::clamp(v, 0, 2);
        else tl.strength = std::clamp(v, 1, 100);
        return;
    }
    if (e.GetId() == Rml::EventId::Change && t->GetId() == "inst-sffile") {
        // only a choice on a shown SoundFont channel (the list also reports a value when it is filled)
        if (syncing_ || sfChannel_ != ch || !eng.HasSoundFont(ch)) return;
        const std::string v = e.GetParameter<Rml::String>("value", "");
        if (v == "choose") { sfFileShown_ = "\x01"; st.chooseSoundFont = true; return; } // back to the file until one is chosen
        const size_t k = size_t(std::atoi(v.c_str()));
        if (!v.empty() && k < sfFiles_.size() && sfFiles_[k] != eng.ChannelSoundFont(ch)) {
            st.pendingSf = sfFiles_[k]; // loaded at the next frame (after "LOADING" is shown)
        }
        return;
    }
    const bool sfOn = eng.HasSoundFont(ch) && !eng.IsSampler(ch) && !eng.IsSynth(ch);
    if (sfOn && e.GetId() == Rml::EventId::Change && t->HasAttribute("sfp")) {
        if (syncing_) return;
        const int i = t->GetAttribute<int>("sfp", -1);
        if (i < 0 || i >= SfParams::kCount) return;
        const ParamInfo& p = SfParams::Params()[size_t(i)];
        const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
        eng.sf[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
        if (i != SfParams::kEnvelope) eng.sf[ch].Set(SfParams::kEnvelope, 1); // moving a stage turns the envelope on
        refreshSf(false);
        return;
    }
    if (sfOn && e.GetId() == Rml::EventId::Dblclick) {
        Rml::Element* d = t;
        while (d && !d->HasAttribute("sfpdef")) d = d->GetParentNode();
        if (d) {
            const int i = d->GetAttribute<int>("sfpdef", -1);
            if (i >= 0 && i < SfParams::kCount) eng.sf[ch].Set(i, SfParams::Params()[size_t(i)].def);
            refreshSf(true);
            return;
        }
    }
    if (sfOn && e.GetId() == Rml::EventId::Mousescroll) {
        Rml::Element* s = t;
        while (s && !s->HasAttribute("sfp")) s = s->GetParentNode();
        if (s) {
            const int i = s->GetAttribute<int>("sfp", -1);
            if (i < 0 || i >= SfParams::kCount) return;
            const ParamInfo& p = SfParams::Params()[size_t(i)];
            const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
            eng.sf[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.sf[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
            if (i != SfParams::kEnvelope) eng.sf[ch].Set(SfParams::kEnvelope, 1);
            refreshSf(true);
            e.StopPropagation();
            return;
        }
    }
    if (sfOn && e.GetId() == Rml::EventId::Click)
        if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("sfptog")) x = x->GetParentNode(); return x; }()) {
            const int i = g->GetAttribute<int>("sfptog", -1);
            if (i >= 0 && i < SfParams::kCount) eng.sf[ch].Set(i, eng.sf[ch].Get(i) >= .5f ? 0.f : 1.f);
            refreshSf(true);
            st.touch();
            return;
        }
    if (eng.IsDexed(ch)) { // the FM voice editor
        DexedParams& d = eng.dexed[ch];
        const int op = std::clamp(DexedView::op, 0, 5);
        auto setByte = [&](size_t i, int v) {
            const DxField& f = dxFields()[i];
            d.voice[dxByte(f, op)] = uint8_t(std::clamp(v, 0, f.max));
            eng.SendDexedVoice(ch);
            st.touch();
            refreshDexedVoice(false);
        };
        auto fieldOf = [&](const char* attr) -> Rml::Element* { Rml::Element* x = t; while (x && !x->HasAttribute(attr)) x = x->GetParentNode(); return x; };
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("dxv")) {
            if (syncing_) return;
            const size_t i = size_t(t->GetAttribute<int>("dxv", -1));
            if (i < dxFields().size()) setByte(i, std::atoi(e.GetParameter<Rml::String>("value", "0").c_str()));
            return;
        }
        if (e.GetId() == Rml::EventId::Mousescroll)
            if (Rml::Element* s = fieldOf("dxv")) {
                const size_t i = size_t(s->GetAttribute<int>("dxv", -1));
                if (i < dxFields().size()) setByte(i, d.voice[dxByte(dxFields()[i], op)] + (e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1));
                refreshDexedVoice(true);
                e.StopPropagation();
                return;
            }
        if (e.GetId() == Rml::EventId::Dblclick)
            if (Rml::Element* n = fieldOf("dxvdef")) { // the INIT VOICE's value
                const size_t i = size_t(n->GetAttribute<int>("dxvdef", -1));
                if (i < dxFields().size()) setByte(i, DexedParams::InitVoice()[dxByte(dxFields()[i], op)]);
                refreshDexedVoice(true);
                return;
            }
        if (e.GetId() == Rml::EventId::Change && t->GetId() == "dexed-name") { // the voice's name (10 characters)
            std::string n = e.GetParameter<Rml::String>("value", "");
            for (int k = 0; k < 10; ++k) {
                char c = k < int(n.size()) ? n[size_t(k)] : ' ';
                if (c < 32 || c > 126) c = ' ';
                d.voice[size_t(145 + k)] = uint8_t(c);
            }
            n = n.substr(0, 10);
            while (!n.empty() && n.back() == ' ') n.pop_back();
            d.name = n.empty() ? "(no name)" : n;
            dexedNameShown_ = d.name;
            st.touch();
            return;
        }
    }
    if (e.GetId() == Rml::EventId::Change && t->GetId() == "dexed-bank") {
        if (syncing_) return;
        fillDexedVoices(std::atoi(e.GetParameter<Rml::String>("value", "0").c_str()));
        dexedBankPicked_ = true; // its voices listed; the loaded voice stays until one is chosen
        return;
    }
    if (e.GetId() == Rml::EventId::Change && t->GetId() == "dexed-voice") {
        if (syncing_ || !eng.IsDexed(ch)) return;
        const std::string v = e.GetParameter<Rml::String>("value", "");
        if (v.empty() || dexedBank_ < 0 || dexedBank_ >= int(dx7Banks_.size())) return;
        loadDexedVoice(dexedBank_, std::atoi(v.c_str()));
        return;
    }
    if (e.GetId() == Rml::EventId::Change && t->HasAttribute("dxp")) {
        if (syncing_ || !eng.IsDexed(ch)) return;
        const int i = t->GetAttribute<int>("dxp", -1);
        if (i < 0 || i >= DexedParams::kCount) return;
        const ParamInfo& p = DexedParams::Params()[size_t(i)];
        const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
        eng.dexed[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
        refreshDexed(false);
        return;
    }
    if (e.GetId() == Rml::EventId::Dblclick && eng.IsDexed(ch)) {
        Rml::Element* d = t;
        while (d && !d->HasAttribute("dxpdef")) d = d->GetParentNode();
        if (d) {
            const int i = d->GetAttribute<int>("dxpdef", -1);
            if (i >= 0 && i < DexedParams::kCount) eng.dexed[ch].Set(i, DexedParams::Params()[size_t(i)].def);
            refreshDexed(true);
        }
        return;
    }
    if (e.GetId() == Rml::EventId::Mousescroll && eng.IsDexed(ch)) {
        Rml::Element* s = t;
        while (s && !s->HasAttribute("dxp")) s = s->GetParentNode();
        if (!s) return;
        const int i = s->GetAttribute<int>("dxp", -1);
        if (i < 0 || i >= DexedParams::kCount) return;
        const ParamInfo& p = DexedParams::Params()[size_t(i)];
        const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
        if (p.kind == ParamInfo::Kind::Linear || p.kind == ParamInfo::Kind::Log)
            eng.dexed[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.dexed[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
        else eng.dexed[ch].Set(i, eng.dexed[ch].Get(i) + float(dir));
        refreshDexed(true);
        e.StopPropagation();
        return;
    }
    if (eng.IsSlicer(ch)) { // Slicer rows
        auto reslices = [](int i) { return i == SlicerParams::kSliceMode || i == SlicerParams::kSensitivity || i == SlicerParams::kBeats; };
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("slp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("slp", -1);
            if (i < 0 || i >= SlicerParams::kCount) return;
            const ParamInfo& p = SlicerParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            eng.slicer[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            if (reslices(i)) Reslice(ch);
            refreshSlicer(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("slpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("slpdef", -1);
                if (i >= 0 && i < SlicerParams::kCount) { eng.slicer[ch].Set(i, SlicerParams::Params()[size_t(i)].def); if (reslices(i)) Reslice(ch); }
                refreshSlicer(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("slp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("slp", -1);
                if (i < 0 || i >= SlicerParams::kCount) return;
                const ParamInfo& p = SlicerParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) eng.slicer[ch].Set(i, eng.slicer[ch].Get(i) + float(dir));
                else eng.slicer[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.slicer[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                if (reslices(i)) Reslice(ch);
                refreshSlicer(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click) {
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("slptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("slptog", -1);
                if (i >= 0 && i < SlicerParams::kCount) eng.slicer[ch].Set(i, eng.slicer[ch].Get(i) >= .5f ? 0.f : 1.f);
                refreshSlicer(true);
                return;
            }
            Rml::Element* a = t;
            while (a && !a->HasAttribute("act")) a = a->GetParentNode();
            const std::string act = a ? a->GetAttribute<Rml::String>("act", "") : "";
            if (act == "slc:rev") { ToggleSliceReverse(ch, st.slicerSel); refreshSlicer(false); return; }
            if (act == "slc:dump") {
                const int n = DumpSlices(ch);
                if (n) { st.notify("DUMPED " + std::to_string(n) + " SLICES"); st.openPianoRoll = true; }
                return;
            }
        }
    }
    if (eng.IsDrumSampler(ch)) { // Drum Sampler: Starting note and the selected pad's rows (the pads are the view)
        DrumSamplerParams& dp = eng.dsamp[ch];
        const int nRows = int(DrumSamplerParams::PadParams().size());
        auto rowOf = [&](const char* attr) {
            Rml::Element* x = t;
            while (x && !x->HasAttribute(attr)) x = x->GetParentNode();
            return x ? x->GetAttribute<int>(attr, -1) : -1;
        };
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("dsp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("dsp", -1);
            if (i < 0 || i >= nRows) return;
            const ParamInfo& p = DrumSamplerParams::PadParams()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            dp.Set(dsampIndex(i), p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            st.touch();
            refreshDSamp(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            if (const int i = rowOf("dspdef"); i >= 0 && i < nRows) {
                dp.Set(dsampIndex(i), DrumSamplerParams::PadParams()[size_t(i)].def);
                st.touch();
                refreshDSamp(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            if (const int i = rowOf("dsp"); i >= 0 && i < nRows) {
                const ParamInfo& p = DrumSamplerParams::PadParams()[size_t(i)];
                const float cur = dp.Get(dsampIndex(i));
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                dp.Set(dsampIndex(i), p.kind == ParamInfo::Kind::Choice ? cur + float(dir) : ParamFromNorm(p, ParamToNorm(p, cur) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                st.touch();
                refreshDSamp(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click) {
            Rml::Element* a = t;
            while (a && !a->HasAttribute("act")) a = a->GetParentNode();
            if (a && a->GetAttribute<Rml::String>("act", "") == "dsamp:clear") { LoadDrumPad(ch, st.drumPad, ""); refreshDSamp(true); return; }
        }
    }
    if (eng.IsDrumSynth(ch)) { // Drum Synth: pads (mousedown plays), the selected pad's rows
        DrumKit& kit = eng.drum[ch];
        const int sel = std::clamp(kit.selected, 0, DrumKit::kPads - 1);
        auto set = [&](int i, float v) {
            if (i == DrumPadParams::kModel && int(v) != int(kit.Get(sel, i))) // another model: its usual decay
                kit.Set(sel, DrumPadParams::kDecay, DrumPadParams::DefaultDecay(int(v)));
            kit.Set(sel, i, v);
            st.touch();
        };
        if (e.GetId() == Rml::EventId::Change && t->GetId() == "drum-padsel") {
            if (syncing_) return;
            const std::string v = e.GetParameter<Rml::String>("value", "");
            if (!v.empty()) kit.selected = std::clamp(std::atoi(v.c_str()), 0, DrumKit::kPads - 1);
            refreshDrum(true);
            return;
        }
        if (e.GetId() == Rml::EventId::Mousedown && e.GetParameter<int>("button", 0) == 0 && t->HasAttribute("dplay")) { // hear the pad
            drumHeld_ = DrumPadParams::KeyOf(kit.Get(sel, DrumPadParams::kKey));
            if (drumHeld_ >= 0) eng.NoteOn(ch, drumHeld_, st.velocity);
            else st.notify("THE PAD HAS NO KEY");
            return;
        }
        if ((e.GetId() == Rml::EventId::Mouseup || e.GetId() == Rml::EventId::Mouseout) && drumHeld_ >= 0) {
            eng.NoteOff(ch, drumHeld_);
            drumHeld_ = -1;
        }
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("drp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("drp", -1);
            if (i < 0 || i >= DrumPadParams::kCount) return;
            const ParamInfo& p = DrumPadParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshDrum(i == DrumPadParams::kModel);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("drpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("drpdef", -1);
                if (i == DrumPadParams::kDecay) set(i, DrumPadParams::DefaultDecay(int(kit.Get(sel, DrumPadParams::kModel))));
                else if (i >= 0 && i < DrumPadParams::kCount) set(i, DrumPadParams::Params()[size_t(i)].def);
                refreshDrum(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("drp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("drp", -1);
                if (i < 0 || i >= DrumPadParams::kCount) return;
                const ParamInfo& p = DrumPadParams::Params()[size_t(i)];
                const float cur = kit.Get(sel, i);
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                set(i, p.kind == ParamInfo::Kind::Choice ? cur + float(dir) : ParamFromNorm(p, ParamToNorm(p, cur) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshDrum(true);
                e.StopPropagation();
                return;
            }
        }
    }
    if (eng.IsString(ch)) { // String rows
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("stp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("stp", -1);
            if (i < 0 || i >= StringParams::kCount) return;
            const ParamInfo& p = StringParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            eng.strings[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshString(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("stpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("stpdef", -1);
                if (i >= 0 && i < StringParams::kCount) eng.strings[ch].Set(i, StringParams::Params()[size_t(i)].def);
                refreshString(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("stp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("stp", -1);
                if (i < 0 || i >= StringParams::kCount) return;
                const ParamInfo& p = StringParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) eng.strings[ch].Set(i, eng.strings[ch].Get(i) + float(dir));
                else eng.strings[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.strings[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshString(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("stptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("stptog", -1);
                if (i >= 0 && i < StringParams::kCount) eng.strings[ch].Set(i, eng.strings[ch].Get(i) >= .5f ? 0.f : 1.f);
                refreshString(true);
                return;
            }
    }
    if (eng.IsWt2(ch)) { // Wavetable 2: the table lists, its rows
        Wt2Params& w = eng.wt2[ch];
        if (e.GetId() == Rml::EventId::Change && (t->GetId() == "w2-table-a" || t->GetId() == "w2-table-b" || t->GetId() == "w2-table-c")) {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            const size_t k = size_t(std::atoi(v.c_str()));
            if (syncing_ || v.empty() || k >= w2Tables_.size()) return;
            const int o = t->GetId().back() - 'a';
            std::string id = w2Tables_[k].id;
            if (id == "drawn:") id = w.table[o].rfind("drawn:", 0) == 0 ? w.table[o] : DefaultDrawnTableId();
            std::string err;
            if (!AssignWt2Table(ch, o, id, err)) st.notify(err);
            return;
        }
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("w2p")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("w2p", -1);
            if (i < 0 || i >= Wt2Params::kCount) return;
            const ParamInfo& p = Wt2Params::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            w.Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshWt2(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("w2pdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("w2pdef", -1);
                if (i >= 0 && i < Wt2Params::kCount) w.Set(i, Wt2Params::Params()[size_t(i)].def);
                refreshWt2(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("w2p")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("w2p", -1);
                if (i < 0 || i >= Wt2Params::kCount) return;
                const ParamInfo& p = Wt2Params::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) w.Set(i, w.Get(i) + float(dir));
                else {
                    const float step = e.GetParameter<int>("shift_key", 0) ? .002f : .01f;
                    w.Set(i, ParamFromNorm(p, ParamToNorm(p, w.Get(i)) + dir * step));
                }
                refreshWt2(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("w2ptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("w2ptog", -1);
                if (i >= 0 && i < Wt2Params::kCount) w.Set(i, w.Get(i) >= .5f ? 0.f : 1.f);
                refreshWt2(true);
                return;
            }
    }
    if (eng.IsSquee(ch)) { // Squee: the bank and program lists, its rows (whole steps: the classic numbers)
        SqueeParams& q = eng.squee[ch];
        if (e.GetId() == Rml::EventId::Change && t->GetId() == "sq-bank") { // its programs listed (loaded when one is chosen)
            const std::string v = e.GetParameter<Rml::String>("value", "");
            if (!syncing_ && !v.empty()) fillSqueePrograms(std::atoi(v.c_str()));
            return;
        }
        if (e.GetId() == Rml::EventId::Change && t->GetId() == "sq-patch") {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            if (syncing_ || v.empty() || squeeBank_ < 0 || squeeBank_ >= int(squeeBanks_.size())) return;
            std::string err;
            if (!q.LoadProgram(squeeBanks_[size_t(squeeBank_)], std::atoi(v.c_str()), err)) st.notify(err);
            else st.touch();
            return;
        }
        auto edited = [&] { q.program = -1; }; // (an edited program: no longer the bank's)
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("sqp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("sqp", -1);
            if (i < 0 || i >= SqueeParams::kCount) return;
            const ParamInfo& p = SqueeParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            q.Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            if (SqueeParams::IsPatch(i)) edited();
            refreshSquee(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("sqpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("sqpdef", -1);
                if (i >= 0 && i < SqueeParams::kCount) { q.Set(i, SqueeParams::Params()[size_t(i)].def); if (SqueeParams::IsPatch(i)) edited(); }
                refreshSquee(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("sqp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("sqp", -1);
                if (i < 0 || i >= SqueeParams::kCount) return;
                const ParamInfo& p = SqueeParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                const float step = e.GetParameter<int>("shift_key", 0) || p.max - p.min <= 31 ? 1.f : 2.f; // Shift: one at a time
                q.Set(i, q.Get(i) + float(dir) * step);
                if (SqueeParams::IsPatch(i)) edited();
                refreshSquee(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("sqptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("sqptog", -1);
                if (i >= 0 && i < SqueeParams::kCount) { q.Set(i, q.Get(i) >= .5f ? 0.f : 1.f); if (SqueeParams::IsPatch(i)) edited(); }
                refreshSquee(true);
                return;
            }
    }
    if (e.GetId() == Rml::EventId::Change && phOf(ch) >= 0) { // the preset header's lists
        const int w = phOf(ch);
        const std::string pf = phPrefix(w);
        if (t->GetId() == pf + "-pbank") { // its presets listed (loaded when one is chosen)
            if (!syncing_) fillPresetPatches(w, std::atoi(e.GetParameter<Rml::String>("value", "-1").c_str()));
            return;
        }
        if (t->GetId() == pf + "-ppatch") {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            const PresetHead& h = ph_[w];
            if (syncing_ || v.empty() || h.bank < 0 || h.bank >= int(h.banks.size())) return;
            const auto& files = h.banks[size_t(h.bank)].files;
            const size_t k = size_t(std::atoi(v.c_str()));
            std::string err;
            if (k < files.size() && !LoadInstrumentPreset(ch, files[k], err)) st.notify(err);
            return;
        }
    }
    if (eng.IsOne(ch)) { // One rows (whole steps: its values are integers)
        OneParams& op = eng.one[ch];
        if (e.GetId() == Rml::EventId::Change && t->GetId() == "one-bank") { // its patches listed (loaded when one is chosen)
            if (!syncing_) fillSy1Patches(std::atoi(e.GetParameter<Rml::String>("value", "-1").c_str()));
            return;
        }
        if (e.GetId() == Rml::EventId::Change && t->GetId() == "one-patch") {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            if (syncing_ || v.empty() || sy1Bank_ < 0 || sy1Bank_ >= int(sy1Banks_.size())) return;
            const auto& files = sy1Banks_[size_t(sy1Bank_)].files;
            const size_t k = size_t(std::atoi(v.c_str()));
            if (k >= files.size()) return;
            std::string err;
            if (!op.LoadSy1(files[k], err)) st.notify(err);
            else st.touch();
            return;
        }
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("onp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("onp", -1);
            if (i < 0 || i >= OneParams::kCount) return;
            const ParamInfo& p = OneParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            op.Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshOne(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("onpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("onpdef", -1);
                if (i >= 0 && i < OneParams::kCount) op.Set(i, OneParams::Params()[size_t(i)].def);
                refreshOne(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("onp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("onp", -1);
                if (i < 0 || i >= OneParams::kCount) return;
                const ParamInfo& p = OneParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                const float step = e.GetParameter<int>("shift_key", 0) || p.max - p.min <= 24 ? 1.f : 2.f; // Shift: one at a time
                op.Set(i, op.Get(i) + float(dir) * step);
                refreshOne(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("onptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("onptog", -1);
                if (i >= 0 && i < OneParams::kCount) op.Set(i, op.Get(i) >= .5f ? 0.f : 1.f);
                refreshOne(true);
                return;
            }
    }
    if (eng.IsGuitar(ch)) { // Guitar rows
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("gtp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("gtp", -1);
            if (i < 0 || i >= GuitarParams::kCount) return;
            const ParamInfo& p = GuitarParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            eng.guitar[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshGuitar(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("gtpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("gtpdef", -1);
                if (i >= 0 && i < GuitarParams::kCount) eng.guitar[ch].Set(i, GuitarParams::Params()[size_t(i)].def);
                refreshGuitar(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("gtp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("gtp", -1);
                if (i < 0 || i >= GuitarParams::kCount) return;
                const ParamInfo& p = GuitarParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) eng.guitar[ch].Set(i, eng.guitar[ch].Get(i) + float(dir));
                else eng.guitar[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.guitar[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshGuitar(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("gtptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("gtptog", -1);
                if (i >= 0 && i < GuitarParams::kCount) eng.guitar[ch].Set(i, eng.guitar[ch].Get(i) >= .5f ? 0.f : 1.f);
                refreshGuitar(true);
                return;
            }
    }
    if (eng.IsPad(ch)) { // Pad rows
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("pdp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("pdp", -1);
            if (i < 0 || i >= PadParams::kCount) return;
            const ParamInfo& p = PadParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            eng.pad[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshPad(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("pdpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("pdpdef", -1);
                if (i >= 0 && i < PadParams::kCount) eng.pad[ch].Set(i, PadParams::Params()[size_t(i)].def);
                refreshPad(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("pdp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("pdp", -1);
                if (i < 0 || i >= PadParams::kCount) return;
                const ParamInfo& p = PadParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) eng.pad[ch].Set(i, eng.pad[ch].Get(i) + float(dir));
                else eng.pad[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.pad[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshPad(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("pdptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("pdptog", -1);
                if (i >= 0 && i < PadParams::kCount) eng.pad[ch].Set(i, eng.pad[ch].Get(i) >= .5f ? 0.f : 1.f);
                refreshPad(true);
                return;
            }
    }
    if (eng.IsAcid(ch)) { // Acid rows
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("acp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("acp", -1);
            if (i < 0 || i >= AcidParams::kCount) return;
            const ParamInfo& p = AcidParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            eng.acid[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshAcid(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("acpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("acpdef", -1);
                if (i >= 0 && i < AcidParams::kCount) eng.acid[ch].Set(i, AcidParams::Params()[size_t(i)].def);
                refreshAcid(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("acp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("acp", -1);
                if (i < 0 || i >= AcidParams::kCount) return;
                const ParamInfo& p = AcidParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) eng.acid[ch].Set(i, eng.acid[ch].Get(i) + float(dir));
                else eng.acid[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.acid[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshAcid(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("acptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("acptog", -1);
                if (i >= 0 && i < AcidParams::kCount) eng.acid[ch].Set(i, eng.acid[ch].Get(i) >= .5f ? 0.f : 1.f);
                refreshAcid(true);
                return;
            }
    }
    if (eng.IsOldtimer(ch)) { // Oldtimer rows
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("olp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("olp", -1);
            if (i < 0 || i >= OldParams::kCount) return;
            const ParamInfo& p = OldParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            eng.old[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshOld(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("olpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("olpdef", -1);
                if (i >= 0 && i < OldParams::kCount) eng.old[ch].Set(i, OldParams::Params()[size_t(i)].def);
                refreshOld(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("olp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("olp", -1);
                if (i < 0 || i >= OldParams::kCount) return;
                const ParamInfo& p = OldParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) eng.old[ch].Set(i, eng.old[ch].Get(i) + float(dir));
                else eng.old[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.old[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshOld(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("olptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("olptog", -1);
                if (i >= 0 && i < OldParams::kCount) eng.old[ch].Set(i, eng.old[ch].Get(i) >= .5f ? 0.f : 1.f);
                refreshOld(true);
                return;
            }
    }
    if (eng.IsNoiseGen(ch)) { // Noise Generator rows
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("ngp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("ngp", -1);
            if (i < 0 || i >= NoiseGenParams::kCount) return;
            const ParamInfo& p = NoiseGenParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            eng.ngen[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshNoise(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("ngpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("ngpdef", -1);
                if (i >= 0 && i < NoiseGenParams::kCount) eng.ngen[ch].Set(i, NoiseGenParams::Params()[size_t(i)].def);
                refreshNoise(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("ngp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("ngp", -1);
                if (i < 0 || i >= NoiseGenParams::kCount) return;
                const ParamInfo& p = NoiseGenParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) eng.ngen[ch].Set(i, eng.ngen[ch].Get(i) + float(dir));
                else eng.ngen[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.ngen[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshNoise(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("ngptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("ngptog", -1);
                if (i >= 0 && i < NoiseGenParams::kCount) eng.ngen[ch].Set(i, eng.ngen[ch].Get(i) >= .5f ? 0.f : 1.f);
                refreshNoise(true);
                return;
            }
    }
    if (eng.IsVocal(ch)) { // Vocal: the voice, the rows
        if (e.GetId() == Rml::EventId::Change && t->GetId() == "vocal-voice") {
            if (syncing_) return;
            SetVocalVoiceFile(ch, e.GetParameter<Rml::String>("value", ""));
            return;
        }
        VocalParams& vp = eng.vocal[ch];
        auto up = [&](const char* attr) { Rml::Element* x = t; while (x && !x->HasAttribute(attr)) x = x->GetParentNode(); return x; };
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("vcp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("vcp", -1);
            if (i < 0 || i >= VocalParams::kCount) return;
            const ParamInfo& p = VocalParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            vp.Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            st.touch();
            refreshVocal(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick)
            if (Rml::Element* d = up("vcpdef")) {
                const int i = d->GetAttribute<int>("vcpdef", -1);
                if (i >= 0 && i < VocalParams::kCount) vp.Set(i, VocalParams::Params()[size_t(i)].def);
                refreshVocal(true);
                return;
            }
        if (e.GetId() == Rml::EventId::Mousescroll)
            if (Rml::Element* sl = up("vcp")) {
                const int i = sl->GetAttribute<int>("vcp", -1);
                if (i < 0 || i >= VocalParams::kCount) return;
                const ParamInfo& p = VocalParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) vp.Set(i, vp.Get(i) + float(dir));
                else vp.Set(i, ParamFromNorm(p, ParamToNorm(p, vp.Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshVocal(true);
                e.StopPropagation();
                return;
            }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = up("vcptog")) {
                const int i = g->GetAttribute<int>("vcptog", -1);
                if (i >= 0 && i < VocalParams::kCount) vp.Set(i, vp.Get(i) >= .5f ? 0.f : 1.f);
                refreshVocal(true);
                return;
            }
    }
    if (eng.IsGranular(ch)) { // Granular rows
        GranularParams& vp = eng.gran[ch];
        auto up = [&](const char* attr) { Rml::Element* x = t; while (x && !x->HasAttribute(attr)) x = x->GetParentNode(); return x; };
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("grp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("grp", -1);
            if (i < 0 || i >= GranularParams::kCount) return;
            const ParamInfo& p = GranularParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            vp.Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            st.touch();
            refreshGranular(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick)
            if (Rml::Element* d = up("grpdef")) {
                const int i = d->GetAttribute<int>("grpdef", -1);
                if (i >= 0 && i < GranularParams::kCount) vp.Set(i, GranularParams::Params()[size_t(i)].def);
                refreshGranular(true);
                return;
            }
        if (e.GetId() == Rml::EventId::Mousescroll)
            if (Rml::Element* sl = up("grp")) {
                const int i = sl->GetAttribute<int>("grp", -1);
                if (i < 0 || i >= GranularParams::kCount) return;
                const ParamInfo& p = GranularParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) vp.Set(i, vp.Get(i) + float(dir));
                else vp.Set(i, ParamFromNorm(p, ParamToNorm(p, vp.Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshGranular(true);
                e.StopPropagation();
                return;
            }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = up("grptog")) {
                const int i = g->GetAttribute<int>("grptog", -1);
                if (i >= 0 && i < GranularParams::kCount) vp.Set(i, vp.Get(i) >= .5f ? 0.f : 1.f);
                refreshGranular(true);
                return;
            }
    }
    if (eng.IsAdditive(ch)) { // Additive rows
        AdditiveParams& vp = eng.additive[ch];
        auto up = [&](const char* attr) { Rml::Element* x = t; while (x && !x->HasAttribute(attr)) x = x->GetParentNode(); return x; };
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("adp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("adp", -1);
            if (i < 0 || i >= AdditiveParams::kCount) return;
            const ParamInfo& p = AdditiveParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            vp.Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            st.touch();
            refreshAdditive(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick)
            if (Rml::Element* d = up("adpdef")) {
                const int i = d->GetAttribute<int>("adpdef", -1);
                if (i >= 0 && i < AdditiveParams::kCount) vp.Set(i, AdditiveParams::Params()[size_t(i)].def);
                refreshAdditive(true);
                return;
            }
        if (e.GetId() == Rml::EventId::Mousescroll)
            if (Rml::Element* sl = up("adp")) {
                const int i = sl->GetAttribute<int>("adp", -1);
                if (i < 0 || i >= AdditiveParams::kCount) return;
                const ParamInfo& p = AdditiveParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) vp.Set(i, vp.Get(i) + float(dir));
                else vp.Set(i, ParamFromNorm(p, ParamToNorm(p, vp.Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshAdditive(true);
                e.StopPropagation();
                return;
            }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = up("adptog")) {
                const int i = g->GetAttribute<int>("adptog", -1);
                if (i >= 0 && i < AdditiveParams::kCount) vp.Set(i, vp.Get(i) >= .5f ? 0.f : 1.f);
                refreshAdditive(true);
                return;
            }
    }
    if (eng.IsSpectral(ch)) { // Spectral rows
        SpectralParams& vp = eng.spectral[ch];
        auto up = [&](const char* attr) { Rml::Element* x = t; while (x && !x->HasAttribute(attr)) x = x->GetParentNode(); return x; };
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("spp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("spp", -1);
            if (i < 0 || i >= SpectralParams::kCount) return;
            const ParamInfo& p = SpectralParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            vp.Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            st.touch();
            refreshSpectral(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick)
            if (Rml::Element* d = up("sppdef")) {
                const int i = d->GetAttribute<int>("sppdef", -1);
                if (i >= 0 && i < SpectralParams::kCount) vp.Set(i, SpectralParams::Params()[size_t(i)].def);
                refreshSpectral(true);
                return;
            }
        if (e.GetId() == Rml::EventId::Mousescroll)
            if (Rml::Element* sl = up("spp")) {
                const int i = sl->GetAttribute<int>("spp", -1);
                if (i < 0 || i >= SpectralParams::kCount) return;
                const ParamInfo& p = SpectralParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) vp.Set(i, vp.Get(i) + float(dir));
                else vp.Set(i, ParamFromNorm(p, ParamToNorm(p, vp.Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshSpectral(true);
                e.StopPropagation();
                return;
            }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = up("spptog")) {
                const int i = g->GetAttribute<int>("spptog", -1);
                if (i >= 0 && i < SpectralParams::kCount) vp.Set(i, vp.Get(i) >= .5f ? 0.f : 1.f);
                refreshSpectral(true);
                return;
            }
    }
    if (eng.IsChip(ch)) { // Chip rows
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("chp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("chp", -1);
            if (i < 0 || i >= ChipParams::kCount) return;
            const ParamInfo& p = ChipParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            eng.chip[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshChip(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("chpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("chpdef", -1);
                if (i >= 0 && i < ChipParams::kCount) eng.chip[ch].Set(i, ChipParams::Params()[size_t(i)].def);
                refreshChip(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("chp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("chp", -1);
                if (i < 0 || i >= ChipParams::kCount) return;
                const ParamInfo& p = ChipParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) eng.chip[ch].Set(i, eng.chip[ch].Get(i) + float(dir));
                else eng.chip[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.chip[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshChip(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("chptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("chptog", -1);
                if (i >= 0 && i < ChipParams::kCount) eng.chip[ch].Set(i, eng.chip[ch].Get(i) >= .5f ? 0.f : 1.f);
                refreshChip(true);
                return;
            }
    }
    if (eng.IsMono(ch)) { // Mono rows
        if (e.GetId() == Rml::EventId::Change && t->HasAttribute("mnp")) {
            if (syncing_) return;
            const int i = t->GetAttribute<int>("mnp", -1);
            if (i < 0 || i >= MonoParams::kCount) return;
            const ParamInfo& p = MonoParams::Params()[size_t(i)];
            const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
            eng.mono[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
            refreshMono(false);
            return;
        }
        if (e.GetId() == Rml::EventId::Dblclick) {
            Rml::Element* d = t;
            while (d && !d->HasAttribute("mnpdef")) d = d->GetParentNode();
            if (d) {
                const int i = d->GetAttribute<int>("mnpdef", -1);
                if (i >= 0 && i < MonoParams::kCount) eng.mono[ch].Set(i, MonoParams::Params()[size_t(i)].def);
                refreshMono(true);
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Mousescroll) {
            Rml::Element* s = t;
            while (s && !s->HasAttribute("mnp")) s = s->GetParentNode();
            if (s) {
                const int i = s->GetAttribute<int>("mnp", -1);
                if (i < 0 || i >= MonoParams::kCount) return;
                const ParamInfo& p = MonoParams::Params()[size_t(i)];
                const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
                if (p.kind == ParamInfo::Kind::Choice) eng.mono[ch].Set(i, eng.mono[ch].Get(i) + float(dir));
                else eng.mono[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.mono[ch].Get(i)) + dir * (e.GetParameter<int>("shift_key", 0) ? .002f : .01f)));
                refreshMono(true);
                e.StopPropagation();
                return;
            }
        }
        if (e.GetId() == Rml::EventId::Click)
            if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("mnptog")) x = x->GetParentNode(); return x; }()) {
                const int i = g->GetAttribute<int>("mnptog", -1);
                if (i >= 0 && i < MonoParams::kCount) eng.mono[ch].Set(i, eng.mono[ch].Get(i) >= .5f ? 0.f : 1.f);
                refreshMono(true);
                return;
            }
    }
    if (e.GetId() == Rml::EventId::Change && (t->GetId() == "wt-table-a" || t->GetId() == "wt-table-b")) {
        if (syncing_ || !eng.IsWavetable(ch)) return;
        const std::string v = e.GetParameter<Rml::String>("value", "");
        const size_t k = size_t(std::atoi(v.c_str()));
        if (v.empty() || k >= wtTables_.size()) return;
        std::string err;
        if (!AssignWavetable(ch, t->GetId() == "wt-table-b" ? 1 : 0, wtTables_[k].id, err)) st.notify(err);
        st.touch();
        return;
    }
    if (e.GetId() == Rml::EventId::Change && t->HasAttribute("wtp")) {
        if (syncing_ || !eng.IsWavetable(ch)) return;
        const int i = t->GetAttribute<int>("wtp", -1);
        if (i < 0 || i >= WtParams::kCount) return;
        const ParamInfo& p = WtParams::Params()[size_t(i)];
        const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
        eng.wt[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
        refreshWt(false);
        return;
    }
    if (e.GetId() == Rml::EventId::Click && eng.IsWavetable(ch))
        if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("wtptog")) x = x->GetParentNode(); return x; }()) {
            const int i = g->GetAttribute<int>("wtptog", -1);
            if (i >= 0 && i < WtParams::kCount) eng.wt[ch].Set(i, eng.wt[ch].Get(i) >= .5f ? 0.f : 1.f);
            refreshWt(true);
            st.touch();
            return;
        }
    if (e.GetId() == Rml::EventId::Dblclick && eng.IsWavetable(ch)) {
        Rml::Element* d = t;
        while (d && !d->HasAttribute("wtpdef")) d = d->GetParentNode();
        if (d) {
            const int i = d->GetAttribute<int>("wtpdef", -1);
            if (i >= 0 && i < WtParams::kCount) eng.wt[ch].Set(i, WtParams::Params()[size_t(i)].def);
            refreshWt(true);
        }
        return;
    }
    if (e.GetId() == Rml::EventId::Mousescroll && eng.IsWavetable(ch)) {
        Rml::Element* s = t;
        while (s && !s->HasAttribute("wtp")) s = s->GetParentNode();
        if (!s) return;
        const int i = s->GetAttribute<int>("wtp", -1);
        if (i < 0 || i >= WtParams::kCount) return;
        const ParamInfo& p = WtParams::Params()[size_t(i)];
        const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
        if (p.kind == ParamInfo::Kind::Choice) eng.wt[ch].Set(i, eng.wt[ch].Get(i) + float(dir));
        else {
            const float step = e.GetParameter<int>("shift_key", 0) ? .002f : .01f;
            eng.wt[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.wt[ch].Get(i)) + dir * step));
        }
        refreshWt(true);
        e.StopPropagation();
        return;
    }
    if (e.GetId() == Rml::EventId::Change && t->HasAttribute("hx")) { // HexWave slider / choice
        if (syncing_ || !eng.IsHexSynth(ch)) return;
        const int i = t->GetAttribute<int>("hx", -1);
        const auto& ps = HexParams::Params();
        if (i < 0 || i >= int(ps.size())) return;
        const float raw = float(std::atof(e.GetParameter<Rml::String>("value", "0").c_str()));
        const ParamInfo& p = ps[size_t(i)];
        eng.hex[ch].Set(i, p.kind == ParamInfo::Kind::Choice ? raw : ParamFromNorm(p, raw));
        refreshHex(i == HexParams::kWave); // a wave preset moves the shape sliders
        return;
    }
    if (e.GetId() == Rml::EventId::Dblclick) {
        Rml::Element* d = t;
        while (d && !d->HasAttribute("hxdef")) d = d->GetParentNode();
        if (d && eng.IsHexSynth(ch)) {
            const int i = d->GetAttribute<int>("hxdef", -1);
            if (i >= 0 && i < HexParams::kCount) { eng.hex[ch].Set(i, HexParams::Params()[size_t(i)].def); refreshHex(true); }
        }
        return;
    }
    if (e.GetId() == Rml::EventId::Change) {
        if (t->GetId() == "inst-preset" && !syncing_) {
            const std::string v = e.GetParameter<Rml::String>("value", "");
            int bank = 0, prog = 0;
            if (std::sscanf(v.c_str(), "%d:%d", &bank, &prog) == 2) {
                presetValue_ = v;
                AssignPreset(ch, bank, prog);
            }
        }
        return;
    }
    if (e.GetId() == Rml::EventId::Mousescroll && eng.IsHexSynth(ch)) {
        Rml::Element* s = t;
        while (s && !s->HasAttribute("hx")) s = s->GetParentNode();
        if (!s) return;
        const int i = s->GetAttribute<int>("hx", -1);
        const auto& ps = HexParams::Params();
        if (i < 0 || i >= int(ps.size())) return;
        const ParamInfo& p = ps[size_t(i)];
        const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
        if (p.kind == ParamInfo::Kind::Choice) eng.hex[ch].Set(i, eng.hex[ch].Get(i) + dir);
        else {
            const float step = e.GetParameter<int>("shift_key", 0) ? .002f : .01f;
            eng.hex[ch].Set(i, ParamFromNorm(p, ParamToNorm(p, eng.hex[ch].Get(i)) + dir * step));
        }
        refreshHex(true);
        e.StopPropagation();
        return;
    }
    if (e.GetId() == Rml::EventId::Mousescroll) {
        if (!t->HasAttribute("sv") || !eng.IsSampler(ch)) return;
        const int dir = e.GetParameter<float>("wheel_delta_y", 0.f) < 0 ? 1 : -1;
        stepParam(t->GetAttribute<Rml::String>("sv", ""), dir, e.GetParameter<int>("shift_key", 0) != 0);
        e.StopPropagation();
        return;
    }
    if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("hxtog")) x = x->GetParentNode(); return x; }();
        g && eng.IsHexSynth(ch)) {
        const int i = g->GetAttribute<int>("hxtog", -1);
        eng.hex[ch].Set(i, eng.hex[ch].Get(i) >= .5f ? 0.f : 1.f);
        refreshHex(true);
        return;
    }
    if (Rml::Element* g = [&] { Rml::Element* x = t; while (x && !x->HasAttribute("dxptog")) x = x->GetParentNode(); return x; }();
        g && eng.IsDexed(ch)) { // Dexed on / off settings
        const int i = g->GetAttribute<int>("dxptog", -1);
        if (i >= 0 && i < DexedParams::kCount) eng.dexed[ch].Set(i, eng.dexed[ch].Get(i) >= .5f ? 0.f : 1.f);
        refreshDexed(true);
        return;
    }
    Rml::Element* a = t;
    while (a && !a->HasAttribute("act")) a = a->GetParentNode();
    if (!a) return;
    const std::string act = a->GetAttribute<Rml::String>("act", "");
    const size_t colon = act.find(':');
    const std::string verb = act.substr(0, colon), rest = colon == std::string::npos ? "" : act.substr(colon + 1);
    if (verb == "dxrandom") { // a random DX7 voice (same as the presets menu's Randomize)
        if (!eng.IsDexed(ch)) return;
        RandomizeInstrument(ch);
        dexedChannel_ = -1; // rows and the voice info from the new values
        dexedVoiceShown_ = "\x01";
        return;
    }
    if (verb == "itab") { // an instrument's tabs: itab:<group>:<n> shows <group>-t<n>, lights <group>-tb<n>
        const size_t c2 = rest.find(':');
        if (c2 != std::string::npos) showTab(rest.substr(0, c2), std::atoi(rest.c_str() + c2 + 1));
        return;
    }
    if (verb == "dxtab") { // the FM editor's tabs: voice, algo, op:N, lfo, pitch
        if (rest.rfind("op:", 0) == 0) { DexedView::op = std::clamp(std::atoi(rest.c_str() + 3), 0, 5); dexedTab_ = 2; }
        else dexedTab_ = rest == "algo" ? 1 : rest == "lfo" ? 3 : rest == "pitch" ? 4 : 0;
        showDexedTab();
        refreshDexedVoice(true);
        return;
    }
    if (verb == "dxopon") { // the edited operator on / off
        if (!eng.IsDexed(ch)) return;
        eng.dexed[ch].voice[155] ^= uint8_t(1 << (5 - std::clamp(DexedView::op, 0, 5)));
        eng.SendDexedVoice(ch);
        st.touch();
        return;
    }
    if (verb == "dxsave") { // the voice into Documents/citrux-files/dx7/My voices.syx
        if (!eng.IsDexed(ch)) return;
        MakeUserFilesDir();
        std::array<uint8_t, 155> u{};
        std::copy(eng.dexed[ch].voice.begin(), eng.dexed[ch].voice.begin() + 155, u.begin());
        std::string path, err;
        if (!Dx7SaveVoice(UserFilesDir() + "/dx7", u, path, err)) { st.notify(err); return; }
        dx7Banks_ = Dx7Banks(State().root, UserFilesDir() + "/dx7");
        int mine = 0;
        for (size_t i = 0; i < dx7Banks_.size(); ++i)
            if (dx7Banks_[i].path == path) mine = int(i);
        fillDexedBanks(mine);
        st.notify("VOICE SAVED IN DX7/MY VOICES.SYX");
        return;
    }
    if (verb == "dxop") { // operator on / off (bit 5 - k = operator k+1)
        if (!eng.IsDexed(ch)) return;
        const int op = std::clamp(std::atoi(rest.c_str()), 0, 5);
        eng.dexed[ch].voice[155] ^= uint8_t(1 << (5 - op));
        eng.SendDexedVoice(ch);
        st.touch();
        return;
    }
    if (verb == "spcshape") { // Spectral: a starting picture
        if (!eng.IsSpectral(ch)) return;
        SpectralCanvas::PushUndo(ch);
        eng.spectral[ch].SetShape(rest);
        spcChannel_ = -1; // (Loop, Tone / Noise may have changed)
        st.touch();
        return;
    }
    if (verb == "spc") { // Spectral: load a picture, undo, redo
        if (!eng.IsSpectral(ch)) return;
        if (rest == "load") st.chooseSpectralPicture = true;
        else if (rest == "undo" && !SpectralCanvas::Undo(ch)) st.notify("NOTHING TO UNDO");
        else if (rest == "redo" && !SpectralCanvas::Redo(ch)) st.notify("NOTHING TO REDO");
        return;
    }
    if (verb == "spctool") { // Spectral: the paint tool
        SpectralCanvas::Settings().tool = std::clamp(std::atoi(rest.c_str()), 0, 4);
        spcChannel_ = -1;
        return;
    }
    if (verb == "w2" || verb == "w2set" || verb == "w2copy" || verb == "w2shape") { // Wavetable 2's tables
        if (!eng.IsWt2(ch)) return;
        const size_t c2 = rest.find(':');
        const std::string what = verb == "w2" ? rest.substr(0, c2) : "";
        const int o = std::clamp(std::atoi((verb == "w2" ? (c2 == std::string::npos ? "0" : rest.c_str() + c2 + 1) : rest.c_str())), 0, Wt2Params::kOscs - 1);
        if (what == "load") st.chooseWt2 = o;                         // a .wav table
        else if (what == "audio") st.chooseWt2 = Wt2Params::kOscs + o; // any sound to make one from
        else if (what == "draw") {
            Wt2Params& w = eng.wt2[ch];
            if (w.table[o].rfind("drawn:", 0) != 0) {
                std::string err;
                if (!AssignWt2Table(ch, o, DefaultDrawnTableId(), err)) st.notify(err);
            }
        } else if (verb == "w2set") Wt2BarsView::EditSet(o) = c2 != std::string::npos && std::atoi(rest.c_str() + c2 + 1) ? 1 : 0;
        else if (verb == "w2copy") Wt2BarsView::Edit(o, [](std::vector<int>* s, int ed) { s[1 - ed] = s[ed]; });
        else if (verb == "w2shape" && c2 != std::string::npos) {
            static std::string shape;
            shape = rest.substr(c2 + 1);
            Wt2BarsView::Edit(o, [](std::vector<int>* s, int ed) {
                for (int h = 1; h <= kDrawnHarmonics; ++h) {
                    int v = 0;
                    if (shape == "saw") v = int(std::lround(100.0 / h));
                    else if (shape == "square") v = h % 2 ? int(std::lround(100.0 / h)) : 0;
                    else if (shape == "sine") v = h == 1 ? 100 : 0;
                    s[ed][size_t(h - 1)] = v;
                }
            });
        }
        refreshWt2(true);
        return;
    }
    if (verb == "dexed") { // FM: a DX7 .syx (a file dialog), the previous / next voice
        if (!eng.IsDexed(ch)) return;
        if (rest == "load") st.chooseDx7Syx = true;
        else if (rest == "prev" || rest == "next") stepDexed(rest == "next" ? 1 : -1);
        return;
    }
    if (verb == "squee") { // Squee: a .syx (a file dialog), the previous / next program
        if (!eng.IsSquee(ch)) return;
        if (rest == "load") st.chooseSqueeBank = 1;
        else if (rest == "prev" || rest == "next") stepSquee(rest == "next" ? 1 : -1);
        return;
    }
    if (verb == "ph") { // the preset header (Mono, Wavetable 2): the previous / next in the bank, load / save (a file dialog)
        std::string* file = nullptr;
        if (!PresetNameOf(ch, &file)) return;
        if (rest == "prev" || rest == "next") stepPreset(rest == "next" ? 1 : -1);
        else if (rest == "random") {
            RandomizeInstrument(ch);
            hexChannel_ = wtChannel_ = -1; // rows and sliders from the new values
            wtTableShown_[0] = wtTableShown_[1] = "\x01";
        } else if (rest == "load" || rest == "save") {
            const int w = phOf(ch);
            const PresetHead& h = ph_[w];
            st.presetDialog = rest == "load" ? "instload" : "instsave";
            st.presetDir = h.bank >= 0 && h.bank < int(h.banks.size()) && !h.banks[size_t(h.bank)].name.empty()
                               ? InstrumentPresetDir(phKind(w)) + "/" + h.banks[size_t(h.bank)].name : InstrumentPresetDir(phKind(w));
        }
        return;
    }
    if (verb == "one") { // One: .sy1 patches (load / save: a file dialog), the previous / next in the folder
        if (!eng.IsOne(ch)) return;
        if (rest == "load") st.chooseSy1 = 1;
        else if (rest == "save") st.chooseSy1 = 2;
        else if (rest == "prev" || rest == "next") stepSy1(rest == "next" ? 1 : -1);
        return;
    }
    if (verb == "padshape") { // Pad: the partials from a shape
        if (!eng.IsPad(ch)) return;
        eng.pad[ch].SetShape(rest.c_str(), HarmonicsView::EditB());
        st.touch();
        return;
    }
    if (verb == "addshape") { // Additive: the partials from a shape
        if (!eng.IsAdditive(ch)) return;
        eng.additive[ch].SetShape(rest.c_str(), HarmonicsView::EditB());
        st.touch();
        return;
    }
    if (verb == "addset") { // Additive, Pad: the bars edit set A or B
        HarmonicsView::EditB() = rest == "b";
        if (eng.IsAdditive(ch)) refreshAdditive(false);
        if (eng.IsPad(ch)) refreshPad(false);
        return;
    }
    if (verb == "addcopy") { // Additive, Pad: the set edited copied into the other one
        const bool b = HarmonicsView::EditB();
        for (int i = 0; i < AdditiveParams::kPartials; ++i) {
            if (eng.IsAdditive(ch)) eng.additive[ch].Set((b ? AdditiveParams::kH1 : AdditiveParams::kB1) + i, eng.additive[ch].Get((b ? AdditiveParams::kB1 : AdditiveParams::kH1) + i));
            if (eng.IsPad(ch)) eng.pad[ch].Set((b ? PadParams::kH1 : PadParams::kB1) + i, eng.pad[ch].Get((b ? PadParams::kB1 : PadParams::kH1) + i));
        }
        st.touch();
        return;
    }
    if (verb == "instmenu") { // the presets menu (HexWave, FM, wavetable)
        const bool any = !InstrumentKind(ch).empty() || (eng.IsSampler(ch) && !IsClipChannel(ch));
        if (Rml::Element* m = doc_->GetElementById("instmenu")) m->SetClass("open", !m->IsClassSet("open") && any);
        return;
    }
    if (verb == "wt") { // wt:load:<osc>: a file dialog for that oscillator's table
        if (rest.rfind("load:", 0) == 0 && eng.IsWavetable(ch)) st.chooseWavetable = std::atoi(rest.c_str() + 5) ? 1 : 0;
        return;
    }
    if (verb == "ip") {
        if (Rml::Element* m = doc_->GetElementById("instmenu")) m->SetClass("open", false);
        const std::string kind = InstrumentKind(ch);
        if (kind.empty() && eng.IsSampler(ch) && !IsClipChannel(ch)) { // the Sampler: edits of its sample (the waveform's selected range)
            std::string err;
            const bool range = st.smpRangeCh == ch && st.smpRangeA >= 0;
            const float a = range ? st.smpRangeA : -1, b = range ? st.smpRangeB : -1;
            if (rest != "normalize" && !range) { st.notify("SELECT A RANGE FIRST: DRAG ACROSS THE WAVEFORM"); return; }
            if (rest == "fadein" || rest == "fadeout") {
                if (FadeClipRange(ch, a, b, rest == "fadein", err)) st.notify(rest == "fadein" ? "FADED IN" : "FADED OUT");
                else st.notify(err);
            } else if (rest == "normalize") {
                if (NormalizeClipRange(ch, a, b, err)) st.notify(range ? "SELECTION NORMALIZED" : "SAMPLE NORMALIZED");
                else st.notify(err);
            } else if (rest == "delsel") {
                if (DeleteClipRange(ch, a, b, err)) { st.smpRangeA = st.smpRangeB = -1; st.notify("SELECTION DELETED"); }
                else st.notify(err);
            }
            return;
        }
        if (kind.empty()) return;
        if (rest == "load" || rest == "save") {
            st.presetDialog = rest == "load" ? "instload" : "instsave";
            st.presetDir = InstrumentPresetDir(kind);
            return;
        }
        if (rest == "random") RandomizeInstrument(ch);
        else if (rest == "reset") ResetInstrument(ch);
        hexChannel_ = wtChannel_ = dexedChannel_ = -1; // rows and sliders from the new values
        stringChannel_ = acidChannel_ = oldChannel_ = ngenChannel_ = chipChannel_ = granChannel_ = addChannel_ = spcChannel_ = -1;
        wtTableShown_[0] = wtTableShown_[1] = dexedVoiceShown_ = "\x01";
        return;
    }
    if (verb == "inst") {
        if (rest == "choose") st.chooseSample = true;
    } else if (verb == "smp") { // smp:<param>[:+|-]
        if (!eng.IsSampler(ch)) return;
        const size_t c2 = rest.find(':');
        const std::string name = rest.substr(0, c2);
        SamplerParams& p = eng.sampler[ch];
        if (name == "oneshot") p.oneShot = !p.oneShot.load();
        else if (name == "reverse") p.reverse = !p.reverse.load();
        else if (name == "loop") { p.loop = !p.loop.load(); st.touch(); }
        else if (c2 != std::string::npos) stepParam(name, rest.substr(c2 + 1) == "+" ? 1 : -1, false);
    }
}

} // namespace daw
