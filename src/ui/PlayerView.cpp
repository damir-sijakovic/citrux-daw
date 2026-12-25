#include "ui/PlayerView.h"
#include "AppState.h"
#include "Presets.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr float kPad = 6, kBarH = 22, kKeysW = 20, kFoot = 14;
// the top row's buttons: CLEAR, QUANTIZE, the drag handle (onto the piano roll)
constexpr float kBtnW[3] = {64, 72, 140};
const char* const kBtnLabel[3] = {"CLEAR", "QUANTIZE", "DRAG TO PIANO ROLL"};
float btnX(int i) { float x = kPad; for (int j = 0; j < i; ++j) x += kBtnW[j] + 4; return x; }
int btnAt(float x, float y)
{
    if (y < kPad || y >= kPad + kBarH) return -1;
    for (int i = 0; i < 3; ++i)
        if (x >= btnX(i) && x < btnX(i) + kBtnW[i]) return i;
    return -1;
}
constexpr double kSnap = .25; // 1/16
bool black(int key) { const int s = key % 12; return s == 1 || s == 3 || s == 6 || s == 8 || s == 10; }
}

bool LoadPlayerMidi(PlayerFx& fx, const std::string& path, std::string& error)
{
    std::vector<MidiNote> mn;
    if (!ReadMidiNotes(path, mn, error)) return false;
    std::vector<PlayerFx::Note> notes;
    for (const MidiNote& n : mn) notes.push_back({n.start, n.length, n.key, n.vel});
    fx.SetNotes(std::move(notes));
    return true;
}

int RecordingToPlayer(PlayerFx& fx, const std::vector<RecorderFx::RecNote>& ev, double quantize)
{
    std::vector<PlayerFx::Note> notes;
    double startAt[128];
    int velAt[128] = {};
    std::fill(std::begin(startAt), std::end(startAt), -1.0);
    for (const auto& n : ev) {
        if (n.on) { startAt[n.key] = n.beat; velAt[n.key] = n.vel; continue; }
        if (startAt[n.key] < 0) continue;
        const double s = quantize > 0 ? std::round(startAt[n.key] / quantize) * quantize : startAt[n.key];
        notes.push_back({s, std::max(1.0 / 64, n.beat - startAt[n.key]), n.key, std::max(1, velAt[n.key])});
        startAt[n.key] = -1;
    }
    const int count = int(notes.size());
    fx.SetNotes(std::move(notes));
    return count;
}

PlayerView* PlayerViewAt(Rml::Element* hover)
{
    for (Rml::Element* x = hover; x; x = x->GetParentNode())
        if (auto* v = dynamic_cast<PlayerView*>(x)) return v->Target() ? v : nullptr;
    return nullptr;
}

void PlayerView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<PlayerFx*>(Audio().Fx(chain, index));
    drag_ = Drag::None;
    MarkDirty();
}

PlayerFx* PlayerView::Target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

PlayerView::Geo PlayerView::geo() const
{
    Geo g;
    g.x = kPad + kKeysW;
    g.y = kPad * 2 + kBarH;
    g.w = std::max(10.f, w_ - g.x - kPad);
    g.h = std::max(10.f, h_ - g.y - kPad - kFoot);
    g.lo = lo_;
    g.hi = hi_;
    g.kh = g.h / float(hi_ - lo_ + 1);
    g.span = span_;
    g.ppb = g.w / float(span_);
    return g;
}

// the note under (x, y), -1 none; edge: on its last few pixels (resize)
int PlayerView::noteAt(const std::vector<PlayerFx::Note>& ns, float x, float y, bool& edge) const
{
    const Geo g = geo();
    for (int i = int(ns.size()) - 1; i >= 0; --i) {
        const auto& n = ns[size_t(i)];
        if (n.key < g.lo || n.key > g.hi) continue;
        const float x1 = g.x + float(n.start) * g.ppb, x2 = std::max(x1 + 4, g.x + float(n.start + n.length) * g.ppb);
        const float y1 = g.y + float(g.hi - n.key) * g.kh;
        if (x >= x1 && x <= x2 && y >= y1 && y < y1 + g.kh) { edge = x >= x2 - std::min(6.f, (x2 - x1) * .4f); return i; }
    }
    edge = false;
    return -1;
}

void PlayerView::Tick(double)
{
    PlayerFx* fx = Target();
    if (!fx) return;
    uint64_t s = uint64_t(fx->revision.load(std::memory_order_relaxed)) * 1000003 + uint64_t(fx->shownPos.load(std::memory_order_relaxed) * 64 + 64);
    for (int i = 0; i < PlayerFx::kCount; ++i) s = s * 31 + uint64_t(fx->Get(i) * 10 + 1000);
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

void PlayerView::Draw(NVGcontext* vg, float w, float h)
{
    w_ = w;
    h_ = h;
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    PlayerFx* fx = Target();
    if (!fx) return;
    const std::vector<PlayerFx::Note> ns = drag_ != Drag::None ? work_ : fx->GetNotes();
    // what is shown: the clip's length (and any note past it), the keys used (two octaves at least); still while dragging
    if (drag_ == Drag::None) {
        double end = fx->LoopBeats();
        int lo = 127, hi = 0;
        for (const auto& n : ns) { lo = std::min(lo, n.key); hi = std::max(hi, n.key); end = std::max(end, n.start + n.length); }
        if (lo > hi) { lo = 48; hi = 71; }
        lo = std::max(0, lo - 2);
        hi = std::min(127, hi + 2);
        while (hi - lo < 23) { if (lo > 0) --lo; if (hi - lo < 23 && hi < 127) ++hi; }
        lo_ = lo;
        hi_ = hi;
        span_ = std::max(4.0, std::ceil(end / 4 - 1e-6) * 4);
    }
    const Geo g = geo();
    // the top row: CLEAR, QUANTIZE, the drag handle, then what it holds
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    for (int i = 0; i < 3; ++i) {
        const bool off = i > 0 && ns.empty();
        nvgBeginPath(vg); nvgRoundedRect(vg, btnX(i), kPad, kBtnW[i], kBarH, 2);
        nvgFillColor(vg, i == 2 && !off ? rgb(70, 112, 96) : rgb(86, 103, 109)); nvgFill(vg);
        nvgFillColor(vg, off ? rgb(150, 160, 158) : rgb(236, 242, 238));
        nvgText(vg, btnX(i) + kBtnW[i] * .5f, kPad + kBarH * .5f, kBtnLabel[i], nullptr);
    }
    char t[96];
    std::snprintf(t, sizeof t, "%zu NOTES  %g BARS", ns.size(), fx->LoopBeats() / 4);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE); nvgFillColor(vg, text3());
    nvgText(vg, btnX(2) + kBtnW[2] + 8, kPad + kBarH * .5f, t, nullptr);
    // the keys and the rows
    nvgBeginPath(vg); nvgRect(vg, g.x, g.y, g.w, g.h); nvgFillColor(vg, rgb(24, 29, 31)); nvgFill(vg);
    for (int k = g.lo; k <= g.hi; ++k) {
        const float y = g.y + float(g.hi - k) * g.kh;
        nvgBeginPath(vg); nvgRect(vg, kPad, y, kKeysW - 2, g.kh - .5f);
        nvgFillColor(vg, black(k) ? rgb(40, 46, 49) : rgb(200, 206, 202)); nvgFill(vg);
        if (black(k)) { nvgBeginPath(vg); nvgRect(vg, g.x, y, g.w, g.kh); nvgFillColor(vg, rgb(19, 23, 25)); nvgFill(vg); }
        if (k % 12 == 0 && g.kh >= 6) {
            std::snprintf(t, sizeof t, "C%d", k / 12 - 1);
            nvgFontSize(vg, std::min(8.f, g.kh)); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE); nvgFillColor(vg, rgb(30, 36, 38));
            nvgText(vg, kPad + 1, y + g.kh * .5f, t, nullptr);
        }
    }
    // the grid: sixteenths, beats, bars; past the loop's end darker
    const double loop = fx->LoopBeats();
    for (int s = 0; s <= int(std::lround(g.span / kSnap)); ++s) {
        const double b = s * kSnap;
        const float x = g.x + float(b) * g.ppb;
        const bool bar = std::fmod(b, 4) < 1e-9, beat = std::fmod(b, 1) < 1e-9;
        if (!beat && g.ppb * kSnap < 5) continue;
        nvgBeginPath(vg); nvgMoveTo(vg, x, g.y); nvgLineTo(vg, x, g.y + g.h);
        nvgStrokeColor(vg, bar ? rgb(78, 94, 98) : beat ? rgb(46, 56, 59) : rgb(32, 39, 41)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    if (loop < g.span) {
        nvgBeginPath(vg); nvgRect(vg, g.x + float(loop) * g.ppb, g.y, float(g.span - loop) * g.ppb, g.h);
        nvgFillColor(vg, nvgRGBA(0, 0, 0, 110)); nvgFill(vg);
    }
    // the notes
    nvgSave(vg);
    nvgScissor(vg, g.x, g.y, g.w, g.h);
    for (size_t i = 0; i < ns.size(); ++i) {
        const auto& n = ns[i];
        if (n.key < g.lo || n.key > g.hi) continue;
        const float x1 = g.x + float(n.start) * g.ppb, x2 = std::max(x1 + 3, g.x + float(n.start + n.length) * g.ppb);
        const float y = g.y + float(g.hi - n.key) * g.kh;
        const bool live = n.start < loop;
        nvgBeginPath(vg); nvgRoundedRect(vg, x1, y + .5f, x2 - x1 - .5f, std::max(1.f, g.kh - 1), 1.5f);
        nvgFillColor(vg, int(i) == dragIndex_ && drag_ != Drag::None ? rgb(255, 230, 140) : live ? rgb(120 + n.vel, 200, 100 + n.vel / 2) : rgb(90, 104, 96));
        nvgFill(vg);
    }
    if (ns.empty()) {
        nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE); nvgFillColor(vg, text3());
        nvgText(vg, g.x + g.w * .5f, g.y + g.h * .5f, "DROP A MIDI FILE OR A RECORDING HERE", nullptr);
    }
    // the playhead
    const double p = fx->shownPos.load(std::memory_order_relaxed);
    if (p >= 0) {
        const float x = g.x + float(p) * g.ppb;
        nvgBeginPath(vg); nvgMoveTo(vg, x, g.y); nvgLineTo(vg, x, g.y + g.h);
        nvgStrokeColor(vg, rgb(255, 200, 80)); nvgStrokeWidth(vg, 1.5f); nvgStroke(vg);
    }
    nvgRestore(vg);
    nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE); nvgFillColor(vg, text3());
    nvgText(vg, g.x, h - kPad - 6, "CLICK: ADD  DRAG: MOVE  EDGE: LENGTH  RIGHT: DELETE", nullptr);
}

void PlayerView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    PlayerFx* fx = Target();
    if (!fx) return;
    const Rml::Vector2f m = LocalMouse(e);
    const Geo g = geo();
    auto snapB = [](double b) { return std::round(b / kSnap) * kSnap; };
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        if (const int b = button == 0 ? btnAt(m.x, m.y) : -1; b >= 0) {
            if (b == 0) { fx->SetNotes({}); State().touch(); }
            else if (b == 1 && !fx->GetNotes().empty()) {
                const int n = fx->QuantizeNotes();
                if (n) State().touch();
                State().notify(n ? std::to_string(n) + " NOTES QUANTIZED" : "ALREADY ON THE GRID");
            } else if (b == 2 && !fx->GetNotes().empty()) { // the Window manager follows the drag and drops the notes
                State().noteDragChain = chain_;
                State().noteDragIndex = index_;
            }
            MarkDirty();
            break;
        }
        if (m.x < g.x || m.x >= g.x + g.w || m.y < g.y || m.y >= g.y + g.h) break;
        work_ = fx->GetNotes();
        bool edge = false;
        const int i = noteAt(work_, m.x, m.y, edge);
        if (button == 1) { // right: delete
            if (i >= 0) { work_.erase(work_.begin() + i); fx->SetNotes(work_); State().touch(); }
            MarkDirty();
            break;
        }
        if (button != 0) break;
        if (i >= 0) { drag_ = edge ? Drag::Resize : Drag::Move; dragIndex_ = i; }
        else { // a new note on the grid, as long as the last one; dragging makes it longer
            const double b = std::floor((m.x - g.x) / g.ppb / kSnap) * kSnap;
            const int key = g.hi - int((m.y - g.y) / g.kh);
            work_.push_back({b, lastLen_, std::clamp(key, 0, 127), 100});
            dragIndex_ = int(work_.size()) - 1;
            drag_ = Drag::Resize;
            fx->SetNotes(work_);
            State().touch();
        }
        orig_ = work_[size_t(dragIndex_)];
        mx0_ = m.x;
        my0_ = m.y;
        MarkDirty();
        break;
    }
    case Rml::EventId::Drag:
    case Rml::EventId::Mousemove: {
        if (drag_ == Drag::None || dragIndex_ < 0 || dragIndex_ >= int(work_.size())) break;
        PlayerFx::Note& n = work_[size_t(dragIndex_)];
        const double db = (m.x - mx0_) / g.ppb;
        if (drag_ == Drag::Move) {
            n.start = std::max(0.0, snapB(orig_.start + db));
            n.key = std::clamp(orig_.key + int(std::lround((my0_ - m.y) / g.kh)), g.lo, g.hi);
        } else n.length = std::max(kSnap, snapB(orig_.length + db));
        fx->SetNotes(work_);
        MarkDirty();
        break;
    }
    case Rml::EventId::Mouseup:
    case Rml::EventId::Dragend:
        if (drag_ != Drag::None) {
            if (dragIndex_ >= 0 && dragIndex_ < int(work_.size())) lastLen_ = work_[size_t(dragIndex_)].length;
            State().touch();
        }
        drag_ = Drag::None;
        dragIndex_ = -1;
        MarkDirty();
        break;
    default: break;
    }
}

} // namespace daw
