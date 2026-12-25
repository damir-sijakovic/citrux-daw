#include "ui/PianoRollView.h"
#include "NoteNames.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
bool isBlack(int k) { const int n = k % 12; return n == 1 || n == 3 || n == 6 || n == 8 || n == 10; }
const char* const* const kNames = kPitchNames;
NVGcolor colOf(Color c, int a = 255) { return rgb(c.r, c.g, c.b, a); }
} // namespace

Pattern* PianoRollView::pattern() const { return State().pattern(); }

PianoRollView::Layout PianoRollView::layout() const
{
    const Rml::Vector2f s = ContentSize();
    const float laneH = std::clamp(laneH_, 30.f, std::max(30.f, s.y * .6f));
    const float gw = std::max(0.f, s.x - kKeysW - kScrollW);
    const float gh = std::max(0.f, s.y - kRulerH - kSplitH - laneH - kScrollW);
    Layout L;
    L.ruler = {kKeysW, 0, gw, kRulerH};
    L.keys = {0, kRulerH, kKeysW, gh};
    L.grid = {kKeysW, kRulerH, gw, gh};
    L.vscroll = {kKeysW + gw, kRulerH, kScrollW, gh};
    L.split = {0, kRulerH + gh, s.x, kSplitH};
    L.laneHead = {0, kRulerH + gh + kSplitH, kKeysW, laneH};
    L.lane = {kKeysW, kRulerH + gh + kSplitH, gw, laneH};
    L.hscroll = {kKeysW, s.y - kScrollW, gw, kScrollW};
    return L;
}

float PianoRollView::contentW(const Pattern& p) const
{
    double end = p.length;
    for (const Note& n : p.notes) end = std::max(end, n.start + n.length);
    return float((std::ceil(end / 4) * 4 + 8) * ppb_);
}

int PianoRollView::keyAtY(float y) const { return std::clamp(127 - int(std::floor((y - kRulerH + scrollY_) / rowH_)), 0, 127); }

double PianoRollView::snapLen() const { return State().pianoSnap > 0 ? State().pianoSnap : 1.0 / 16; }

double PianoRollView::snapped(double beat, bool floor) const
{
    const double s = State().pianoSnap;
    if (s <= 0) return beat;
    return (floor ? std::floor(beat / s + 1e-9) : std::round(beat / s)) * s;
}

void PianoRollView::clampScroll()
{
    const Pattern* p = pattern();
    if (!p) return;
    const Layout L = layout();
    scrollX_ = std::clamp(scrollX_, 0.f, std::max(0.f, contentW(*p) - L.grid.w));
    scrollY_ = std::clamp(scrollY_, 0.f, std::max(0.f, contentH() - L.grid.h));
}

void PianoRollView::Zoom(float factor, float anchorX)
{
    const Layout L = layout();
    const float ax = anchorX < 0 ? L.grid.w / 2 : anchorX - kKeysW;
    const float beat = (scrollX_ + ax) / ppb_;
    ppb_ = std::clamp(ppb_ * factor, 12.f, 400.f);
    scrollX_ = beat * ppb_ - ax;
    clampScroll();
    MarkDirty();
}

bool PianoRollView::selected(int id) const { return std::find(sel_.begin(), sel_.end(), id) != sel_.end(); }

int PianoRollView::noteAt(const Pattern& p, Rml::Vector2f pt, bool* nearEnd) const
{
    const int key = keyAtY(pt.y);
    const double b = beatAtX(pt.x);
    for (auto it = p.notes.rbegin(); it != p.notes.rend(); ++it)
        if (it->key == key && b >= it->start && b < it->start + it->length) {
            if (nearEnd) {
                const float endX = xOfBeat(it->start + it->length), w = float(it->length * ppb_);
                *nearEnd = pt.x > endX - std::min(6.f, w * .3f);
            }
            return it->id;
        }
    return 0;
}

double PianoRollView::playheadBeat(const Pattern& p) const
{
    Engine& eng = Audio();
    const AppState& st = State();
    const double pos = eng.Position();
    if (!st.songMode) return pos;
    if (!eng.Playing()) return -1;
    for (const Clip& c : st.song.clips)
        if (c.patternId == p.id && pos >= c.start && pos < c.start + c.length) return std::fmod(pos - c.start, p.length);
    return -1;
}

/* ------------------------------------------------------------ edit commands */

void PianoRollView::DeleteSelected()
{
    Pattern* p = pattern();
    if (!p || sel_.empty()) return;
    Checkpoint();
    auto& v = p->notes;
    v.erase(std::remove_if(v.begin(), v.end(), [this](const Note& n) { return selected(n.id); }), v.end());
    sel_.clear();
    State().touch();
}

namespace {
std::vector<Note> gClipboard; // the copied notes as they were (their own starts)
constexpr size_t kUndoSteps = 200;
}

bool PianoRollView::same(const Snapshot& s, const Pattern& p)
{
    if (s.pattern != p.id || s.length != p.length || s.notes.size() != p.notes.size()) return false;
    for (size_t i = 0; i < s.notes.size(); ++i) {
        const Note &a = s.notes[i], &b = p.notes[i];
        if (a.id != b.id || a.key != b.key || a.start != b.start || a.length != b.length || a.velocity != b.velocity) return false;
    }
    return true;
}

void PianoRollView::Checkpoint()
{
    Pattern* p = pattern();
    if (!p) return;
    if (!undo_.empty() && same(undo_.back(), *p)) return; // nothing changed since the last one
    undo_.push_back({p->id, p->notes, p->length, p->groove});
    if (undo_.size() > kUndoSteps) undo_.erase(undo_.begin());
    redo_.clear(); // a new edit: what was undone stays undone
}

bool PianoRollView::Undo()
{
    // the newest step that differs from now (a click that changed nothing left a copy of now)
    while (!undo_.empty()) {
        Snapshot s = std::move(undo_.back());
        undo_.pop_back();
        Pattern* p = State().song.findPattern(s.pattern);
        if (!p || same(s, *p)) continue;
        redo_.push_back({p->id, p->notes, p->length, p->groove});
        p->notes = std::move(s.notes);
        p->length = s.length;
        p->groove = std::move(s.groove);
        if (State().currentPattern != p->id) State().selectPattern(p->id); // show what changed
        sel_.clear();
        State().touch();
        MarkDirty();
        return true;
    }
    return false;
}

bool PianoRollView::Redo()
{
    while (!redo_.empty()) {
        Snapshot s = std::move(redo_.back());
        redo_.pop_back();
        Pattern* p = State().song.findPattern(s.pattern);
        if (!p || same(s, *p)) continue;
        undo_.push_back({p->id, p->notes, p->length, p->groove});
        p->notes = std::move(s.notes);
        p->length = s.length;
        p->groove = std::move(s.groove);
        if (State().currentPattern != p->id) State().selectPattern(p->id);
        sel_.clear();
        State().touch();
        MarkDirty();
        return true;
    }
    return false;
}

int PianoRollView::Copy()
{
    Pattern* p = pattern();
    if (!p || sel_.empty()) return 0;
    gClipboard.clear();
    for (const Note& n : p->notes)
        if (selected(n.id)) gClipboard.push_back(n);
    return int(gClipboard.size());
}

int PianoRollView::Cut()
{
    const int n = Copy();
    if (n) DeleteSelected();
    return n;
}

int PianoRollView::insert(const std::vector<Note>& notes, double offset)
{
    Pattern* p = pattern();
    if (!p || notes.empty()) return 0;
    Checkpoint();
    sel_.clear();
    double end = 0;
    for (Note n : notes) {
        n.id = State().song.newId();
        n.start = std::max(0.0, n.start + offset);
        p->notes.push_back(n);
        sel_.push_back(n.id);
        end = std::max(end, n.start + n.length);
    }
    if (end > p->length) p->length = std::min(1024.0, std::ceil(end / 4 - 1e-9) * 4); // grows to whole bars
    State().touch();
    MarkDirty();
    return int(notes.size());
}

int PianoRollView::Paste(bool overView)
{
    if (gClipboard.empty()) return 0;
    double first = gClipboard.front().start;
    for (const Note& n : gClipboard) first = std::min(first, n.start);
    double offset = 0; // the mouse elsewhere: where they were
    const Rml::Vector2f m = LocalPoint(State().mouseX, State().mouseY); // the mouse now
    if (overView && layout().grid.hit(m)) offset = snapped(beatAtX(m.x), true) - first;
    return insert(gClipboard, offset);
}

int PianoRollView::Trim()
{
    Pattern* p = pattern();
    if (!p || p->notes.empty()) return 0;
    Checkpoint();
    double first = p->notes.front().start, end = 0;
    for (const Note& n : p->notes) first = std::min(first, n.start);
    for (Note& n : p->notes) { n.start -= first; end = std::max(end, n.start + n.length); }
    p->length = std::clamp(std::ceil(end / 4 - 1e-9) * 4, 4.0, 1024.0); // whole bars around them
    State().touch();
    MarkDirty();
    return int(p->notes.size());
}

int PianoRollView::Spread()
{
    Pattern* p = pattern();
    if (!p) return 0;
    double first = 1e9, end = 0;
    int count = 0;
    for (const Note& n : p->notes)
        if (sel_.empty() || selected(n.id)) {
            first = std::min(first, n.start);
            end = std::max(end, n.start + n.length);
            ++count;
        }
    if (!count || end - first < 1e-9 || p->length - first < 1e-9) return 0;
    const double f = (p->length - first) / (end - first); // > 1 stretches, < 1 squeezes notes running past the end
    if (std::fabs(f - 1) < 1e-9) return count;
    Checkpoint();
    for (Note& n : p->notes)
        if (sel_.empty() || selected(n.id)) {
            n.start = first + (n.start - first) * f;
            n.length *= f;
        }
    State().touch();
    MarkDirty();
    return count;
}

int PianoRollView::Adapt(double* stepOut)
{
    Pattern* p = pattern();
    if (!p) return 0;
    std::vector<Note*> v;
    for (Note& n : p->notes)
        if (sel_.empty() || selected(n.id)) v.push_back(&n);
    if (v.empty()) return 0;
    double first = 1e9;
    for (Note* n : v) first = std::min(first, n->start);
    std::vector<double> on; // the starts after the first; a chord played a little unevenly is one start
    for (Note* n : v) on.push_back(n->start - first);
    std::sort(on.begin(), on.end());
    std::vector<double> starts{on[0]};
    for (double o : on)
        if (o - starts.back() > .05) starts.push_back(o);
    std::vector<double> gaps;
    for (size_t i = 1; i < starts.size(); ++i) gaps.push_back(starts[i] - starts[i - 1]);
    double unit = 0; // the guessed grid: the largest step every gap is (nearly) a whole number of
    if (gaps.empty())
        for (Note* n : v) unit = std::max(unit, n->length); // one start (a note or a chord): its length
    for (double d : gaps)
        for (int div = 1; div <= 4; ++div) {
            const double u = d / div;
            double err = 0;
            for (double g : gaps) err = std::max(err, std::fabs(g / u - std::round(g / u)));
            if (err < .2 && u > unit) unit = u;
        }
    if (unit <= 1e-6) unit = *std::min_element(gaps.begin(), gaps.end()) / 4;
    std::vector<double> k{0}; // each start's step, counted gap by gap (the timing's drift does not add up)
    for (double g : gaps) k.push_back(k.back() + std::max(1.0, std::round(g / unit)));
    auto stepOf = [&](const Note* n) {
        size_t best = 0;
        for (size_t i = 1; i < starts.size(); ++i)
            if (std::fabs(starts[i] - (n->start - first)) < std::fabs(starts[best] - (n->start - first))) best = i;
        return k[best];
    };
    double steps = 0; // the phrase's length in steps: the last note's end
    for (Note* n : v) steps = std::max(steps, stepOf(n) + std::max(1.0, std::round(n->length / unit)));
    const double snap = State().pianoSnap > 0 ? State().pianoSnap : .25;
    const double from = std::max(0.0, std::round(first / snap) * snap); // the first note on the piano roll's grid
    const double avail = p->length - from;
    if (steps < 1 || avail <= 1e-9) return 0;
    static const double grid[] = {2, 1.5, 1, .75, 2. / 3, .5, .375, 1. / 3, .25, .1875, 1. / 6, .125, 1. / 12, .0625};
    double step = avail / steps; // too many steps for the musical values: the exact fit
    for (double g : grid)
        if (g * steps <= avail + 1e-9) { step = g; break; }
    Checkpoint();
    for (Note* n : v) {
        n->start = from + stepOf(n) * step;
        n->length = std::clamp(n->length * step / unit, 1e-3, std::max(1e-3, p->length - n->start)); // inside the pattern
    }
    if (stepOut) *stepOut = step;
    State().touch();
    MarkDirty();
    return int(v.size());
}

int PianoRollView::KeepSelection()
{
    Pattern* p = pattern();
    if (!p || sel_.empty()) return 0;
    Checkpoint();
    auto& v = p->notes;
    v.erase(std::remove_if(v.begin(), v.end(), [this](const Note& n) { return !selected(n.id); }), v.end());
    if (v.empty()) return 0;
    double first = v.front().start, end = 0;
    for (const Note& n : v) first = std::min(first, n.start);
    for (Note& n : v) { n.start -= first; end = std::max(end, n.start + n.length); }
    p->length = std::clamp(std::ceil(end / 4 - 1e-9) * 4, 4.0, 1024.0); // whole bars around them
    State().touch();
    MarkDirty();
    return int(v.size());
}

int PianoRollView::Duplicate()
{
    Pattern* p = pattern();
    if (!p || sel_.empty()) return 0;
    std::vector<Note> notes;
    double first = 1e9, end = 0;
    for (const Note& n : p->notes)
        if (selected(n.id)) {
            notes.push_back(n);
            first = std::min(first, n.start);
            end = std::max(end, n.start + n.length);
        }
    // right after it, by its length rounded up to the grid (a 1-bar phrase repeats a bar later)
    const double s = snapLen();
    const double span = std::max(s, std::ceil((end - first) / s - 1e-9) * s);
    return insert(notes, span);
}

void PianoRollView::SelectAll()
{
    sel_.clear();
    if (Pattern* p = pattern())
        for (const Note& n : p->notes) sel_.push_back(n.id);
    MarkDirty();
}

void PianoRollView::Quantize()
{
    Pattern* p = pattern();
    const double s = State().pianoSnap;
    if (!p || s <= 0) return;
    Checkpoint();
    for (Note& n : p->notes)
        if (sel_.empty() || selected(n.id)) {
            const double end = std::round((n.start + n.length) / s) * s;
            n.start = std::round(n.start / s) * s;
            n.length = std::max(s, end - n.start);
        }
    State().touch();
}

int PianoRollView::TargetCount() const
{
    Pattern* p = pattern();
    if (!p) return 0;
    if (sel_.empty()) return int(p->notes.size());
    int n = 0;
    for (const Note& x : p->notes) n += selected(x.id);
    return n;
}

int PianoRollView::Quantize(const QuantizeSettings& q)
{
    Pattern* p = pattern();
    if (!p || q.grid <= 0) return 0;
    Checkpoint();
    undoNotes_ = p->notes; // one step of undo for the window
    undoPattern_ = p->id;
    undoLength_ = p->length;
    int changed = 0;
    for (Note& n : p->notes) {
        if (!sel_.empty() && !selected(n.id)) continue;
        const Note before = n;
        QuantizeNote(n, q);
        changed += std::fabs(before.start - n.start) > 1e-9 || std::fabs(before.length - n.length) > 1e-9 || before.key != n.key;
    }
    State().touch();
    MarkDirty();
    return changed;
}

bool PianoRollView::UndoQuantize()
{
    Pattern* p = State().song.findPattern(undoPattern_);
    if (!p || undoNotes_.empty()) return false;
    p->notes = std::move(undoNotes_);
    p->length = undoLength_;
    undoNotes_.clear();
    State().touch();
    MarkDirty();
    return true;
}

void PianoRollView::Transpose(int semis)
{
    Pattern* p = pattern();
    if (!p) return;
    Checkpoint();
    for (Note& n : p->notes)
        if (sel_.empty() || selected(n.id)) n.key = std::clamp(n.key + semis, 0, 127);
    State().touch();
}

/* ------------------------------------------------------------ tick / draw */

void PianoRollView::Tick(double)
{
    const AppState& st = State();
    const Pattern* p = State().pattern();
    bool dirty = st.songRevision != lastRev_ || st.currentPattern != shownPattern_;
    if (st.currentPattern != shownPattern_) { sel_.clear(); shownPattern_ = st.currentPattern; scrollY_ = -1; }
    lastRev_ = st.songRevision;
    if (p) {
        const double ph = playheadBeat(*p);
        if (ph != lastPos_) { lastPos_ = ph; dirty = true; }
        for (int k = 0; k < 128; ++k) {
            const uint8_t v = uint8_t(Audio().KeyVelocity(p->channel, k));
            if (v != keysShown_[k]) { keysShown_[k] = v; dirty = true; }
        }
    }
    if (dirty) MarkDirty();
}

void PianoRollView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, metalLo()); nvgFill(vg);
    Pattern* p = pattern();
    if (!p) {
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 14); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, text3()); nvgText(vg, w / 2, h / 2, "no pattern - pick or create one in the toolbar", nullptr);
        return;
    }
    const Layout L = layout();
    if (scrollY_ < 0) { // center on the notes (or C4)
        int lo = 127, hi = 0;
        for (const Note& n : p->notes) { lo = std::min(lo, n.key); hi = std::max(hi, n.key); }
        const int mid = p->notes.empty() ? 60 : (lo + hi) / 2;
        scrollY_ = (127 - mid) * rowH_ - L.grid.h / 2;
    }
    clampScroll();

    metalPanel(vg, 0, 0, kKeysW - 2, kRulerH - 2);
    char b[32];
    std::snprintf(b, sizeof b, "CH %02d", p->channel + 1);
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, text3()); nvgText(vg, 6, kRulerH / 2 - 1, b, nullptr);

    drawRuler(vg, *p, L.ruler);
    drawKeys(vg, *p, L.keys);
    drawGrid(vg, *p, L.grid);
    // splitter
    nvgBeginPath(vg); nvgRect(vg, L.split.x, L.split.y, L.split.w, L.split.h);
    nvgFillPaint(vg, nvgLinearGradient(vg, 0, L.split.y, 0, L.split.y + L.split.h, metal(), rgb(26, 32, 36))); nvgFill(vg);
    drawLane(vg, *p, L);
    drawScrollbars(vg, *p, L);
}

void PianoRollView::drawRuler(NVGcontext* vg, const Pattern& p, const Rect& r)
{
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    nvgBeginPath(vg); nvgRect(vg, r.x, r.y, r.w, r.h); nvgFillColor(vg, screen()); nvgFill(vg);
    // pattern extent
    const float endX = xOfBeat(p.length);
    nvgBeginPath(vg); nvgRect(vg, r.x - scrollX_, r.y, endX - (r.x - scrollX_), 4); nvgFillColor(vg, colOf(p.color, 110)); nvgFill(vg);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    char buf[16];
    for (int beat = int(scrollX_ / ppb_); beat * ppb_ < scrollX_ + r.w + ppb_; ++beat) {
        const float x = std::floor(xOfBeat(beat)) + .5f;
        const bool isBar = beat % 4 == 0;
        nvgBeginPath(vg); nvgMoveTo(vg, x, isBar ? r.y + 4 : r.y + r.h * .6f); nvgLineTo(vg, x, r.y + r.h);
        nvgStrokeColor(vg, isBar ? gridBar() : grid()); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        if (isBar || ppb_ >= 48) {
            if (isBar) std::snprintf(buf, sizeof buf, "%d", beat / 4 + 1);
            else std::snprintf(buf, sizeof buf, "%d.%d", beat / 4 + 1, beat % 4 + 1);
            nvgFillColor(vg, isBar ? text2() : text3()); nvgText(vg, x + 3, r.y + 5, buf, nullptr);
        }
    }
    // pattern end handle
    nvgBeginPath(vg); nvgMoveTo(vg, endX, r.y); nvgLineTo(vg, endX, r.y + r.h); nvgLineTo(vg, endX - 7, r.y); nvgClosePath(vg);
    nvgFillColor(vg, colOf(p.color)); nvgFill(vg);
    // playhead
    const double ph = playheadBeat(p);
    if (ph >= 0) {
        const float px = xOfBeat(ph);
        nvgBeginPath(vg); nvgMoveTo(vg, px - 5, r.y); nvgLineTo(vg, px + 5, r.y); nvgLineTo(vg, px, r.y + 8); nvgClosePath(vg);
        nvgFillColor(vg, led()); nvgFill(vg);
    }
    nvgRestore(vg);
}

void PianoRollView::drawKeys(NVGcontext* vg, const Pattern& p, const Rect& r)
{
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    const int top = keyAtY(r.y), bot = keyAtY(r.y + r.h - 1);
    const DrumKit* kit = Audio().IsDrumSynth(p.channel) ? &Audio().drum[p.channel] : nullptr; // a Drum Synth: its pads' names on their keys
    for (int k = bot; k <= top; ++k) {
        const float y = yOfKey(k);
        const bool black = isBlack(k);
        const uint8_t v = keysShown_[k];
        nvgBeginPath(vg); nvgRect(vg, r.x, y, black ? r.w * .62f : r.w - 2, rowH_);
        if (v) nvgFillColor(vg, nvgLerpRGBA(rgb(80, 150, 60), led(), v / 127.f));
        else nvgFillColor(vg, black ? rgb(24, 28, 30) : rgb(226, 230, 228));
        nvgFill(vg);
        if (!black && (k % 12 == 0 || k % 12 == 5)) { // E-F and B-C boundaries
            nvgBeginPath(vg); nvgMoveTo(vg, r.x, std::floor(y + rowH_) - .5f); nvgLineTo(vg, r.x + r.w - 2, std::floor(y + rowH_) - .5f);
            nvgStrokeColor(vg, rgb(120, 130, 132)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
        int pad = -1;
        if (kit)
            for (int d = 0; d < DrumKit::kPads; ++d)
                if (DrumPadParams::KeyOf(kit->Get(d, DrumPadParams::kKey)) == k) { pad = d; break; }
        if (pad >= 0 && rowH_ >= 7) {
            nvgSave(vg);
            nvgIntersectScissor(vg, r.x, y, r.w - 4, rowH_);
            nvgFontFace(vg, kLabelFont); nvgFontSize(vg, std::min(10.f, rowH_)); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, black ? rgb(200, 230, 190) : rgb(30, 60, 30)); nvgText(vg, r.x + 3, y + rowH_ / 2, kit->PadName(pad).c_str(), nullptr);
            nvgRestore(vg);
        } else if (k % 12 == 0 && rowH_ >= 8) {
            char b[8];
            std::snprintf(b, sizeof b, "C%d", k / 12 - 1);
            nvgFontFace(vg, kLabelFont); nvgFontSize(vg, std::min(10.f, rowH_)); nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, rgb(60, 72, 78)); nvgText(vg, r.x + r.w - 6, y + rowH_ / 2, b, nullptr);
        }
    }
    nvgBeginPath(vg); nvgRect(vg, r.x + r.w - 2, r.y, 2, r.h); nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
    nvgRestore(vg);
}

void PianoRollView::drawGrid(NVGcontext* vg, const Pattern& p, const Rect& r)
{
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    nvgBeginPath(vg); nvgRect(vg, r.x, r.y, r.w, r.h); nvgFillColor(vg, screen()); nvgFill(vg);

    const int top = keyAtY(r.y), bot = keyAtY(r.y + r.h - 1);
    // black-key rows
    nvgBeginPath(vg);
    for (int k = bot; k <= top; ++k)
        if (isBlack(k)) nvgRect(vg, r.x, yOfKey(k), r.w, rowH_);
    nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
    // row lines, octave lines
    nvgBeginPath(vg);
    for (int k = bot; k <= top; ++k) nvgRect(vg, r.x, std::floor(yOfKey(k) + rowH_) - 1, r.w, 1);
    nvgFillColor(vg, rgb(24, 31, 28)); nvgFill(vg);
    nvgBeginPath(vg);
    for (int k = bot; k <= top; ++k)
        if (k % 12 == 0) nvgRect(vg, r.x, std::floor(yOfKey(k) + rowH_) - 1, r.w, 1);
    nvgFillColor(vg, gridBar()); nvgFill(vg);
    // vertical: snap / beat / bar
    const double s = State().pianoSnap;
    if (s > 0 && s * ppb_ >= 6) {
        nvgBeginPath(vg);
        for (double b = std::floor(scrollX_ / ppb_ / s) * s; b * ppb_ < scrollX_ + r.w; b += s) nvgRect(vg, std::floor(xOfBeat(b)), r.y, 1, r.h);
        nvgFillColor(vg, rgb(22, 29, 26)); nvgFill(vg);
    }
    nvgBeginPath(vg);
    for (int b = int(scrollX_ / ppb_); b * ppb_ < scrollX_ + r.w; ++b)
        if (b % 4) nvgRect(vg, std::floor(xOfBeat(b)), r.y, 1, r.h);
    nvgFillColor(vg, grid()); nvgFill(vg);
    nvgBeginPath(vg);
    for (int b = int(scrollX_ / ppb_ / 4) * 4; b * ppb_ < scrollX_ + r.w; b += 4) nvgRect(vg, std::floor(xOfBeat(b)), r.y, 1, r.h);
    nvgFillColor(vg, gridBar()); nvgFill(vg);
    // outside the pattern
    const float endX = xOfBeat(p.length);
    if (endX < r.x + r.w) { nvgBeginPath(vg); nvgRect(vg, endX, r.y, r.x + r.w - endX, r.h); nvgFillColor(vg, rgb(0, 0, 0, 110)); nvgFill(vg); }

    // notes
    for (const Note& n : p.notes) {
        const float x = xOfBeat(n.start), y = yOfKey(n.key), w = std::max(3.f, float(n.length * ppb_) - 1);
        if (x > r.x + r.w || x + w < r.x || y > r.y + r.h || y + rowH_ < r.y) continue;
        const bool sel = selected(n.id);
        const float t = n.velocity / 127.f;
        const NVGcolor c = nvgLerpRGBA(colOf(p.color, 255), rgb(255, 255, 255), sel ? .45f : 0.f);
        nvgBeginPath(vg); nvgRoundedRect(vg, x + .5f, y + .5f, w, rowH_ - 1, 2);
        nvgFillPaint(vg, nvgLinearGradient(vg, x, y, x, y + rowH_, nvgLerpRGBA(c, rgb(255, 255, 255), .25f), nvgLerpRGBA(rgb(40, 50, 45), c, .45f + .55f * t)));
        nvgFill(vg);
        nvgStrokeColor(vg, sel ? rgb(255, 255, 255) : rgb(0, 0, 0, 200)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        if (w > 26 && rowH_ >= 9) {
            char b[40];
            std::snprintf(b, sizeof b, "%s%d", kNames[n.key % 12], n.key / 12 - 1);
            if (Audio().IsDrumSynth(p.channel)) // a pad's note: the pad's name
                for (int d = 0; d < DrumKit::kPads; ++d)
                    if (DrumPadParams::KeyOf(Audio().drum[p.channel].Get(d, DrumPadParams::kKey)) == n.key) {
                        std::snprintf(b, sizeof b, "%s", Audio().drum[p.channel].PadName(d).c_str());
                        break;
                    }
            nvgSave(vg);
            nvgIntersectScissor(vg, x, y, w, rowH_); // a pad name stays inside its note
            nvgFontFace(vg, kMonoFont); nvgFontSize(vg, std::min(10.f, rowH_ - 1)); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, rgb(13, 20, 16)); nvgText(vg, x + 3, y + rowH_ / 2 + .5f, b, nullptr);
            nvgRestore(vg);
        }
    }
    // box selection
    if (mode_ == Mode::Select) {
        const float x0 = std::min(m0_.x, m1_.x), y0 = std::min(m0_.y, m1_.y);
        nvgBeginPath(vg); nvgRect(vg, x0, y0, std::fabs(m1_.x - m0_.x), std::fabs(m1_.y - m0_.y));
        nvgFillColor(vg, rgb(183, 222, 167, 30)); nvgFill(vg);
        nvgStrokeColor(vg, points()); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    // playhead
    const double ph = playheadBeat(p);
    if (ph >= 0) {
        const float px = std::floor(xOfBeat(ph)) + .5f;
        nvgBeginPath(vg); nvgRect(vg, px - 2, r.y, 4, r.h); nvgFillColor(vg, rgb(92, 255, 60, 45)); nvgFill(vg);
        nvgBeginPath(vg); nvgMoveTo(vg, px, r.y); nvgLineTo(vg, px, r.y + r.h);
        nvgStrokeColor(vg, rgb(233, 255, 226)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    nvgRestore(vg);
}

void PianoRollView::drawLane(NVGcontext* vg, const Pattern& p, const Layout& L)
{
    const Rect& h = L.laneHead;
    metalPanel(vg, h.x, h.y, h.w - 2, h.h);
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    nvgFillColor(vg, text3()); nvgText(vg, h.x + 6, h.y + 5, "VELOCITY", nullptr);

    const Rect& r = L.lane;
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    nvgBeginPath(vg); nvgRect(vg, r.x, r.y, r.w, r.h); nvgFillColor(vg, screen()); nvgFill(vg);
    nvgBeginPath(vg);
    for (int b = int(scrollX_ / ppb_ / 4) * 4; b * ppb_ < scrollX_ + r.w; b += 4) nvgRect(vg, std::floor(xOfBeat(b)), r.y, 1, r.h);
    nvgFillColor(vg, gridBar()); nvgFill(vg);
    const float top = r.y + 6, bot = r.y + r.h - 2;
    for (int pass = 0; pass < 2; ++pass) // selected on top
        for (const Note& n : p.notes) {
            if (selected(n.id) != (pass == 1)) continue;
            const float x = std::floor(xOfBeat(n.start)) + .5f;
            if (x < r.x - 4 || x > r.x + r.w + 4) continue;
            const float y = bot - (bot - top) * n.velocity / 127.f;
            const NVGcolor c = pass ? rgb(255, 255, 255) : colOf(p.color);
            nvgBeginPath(vg); nvgMoveTo(vg, x, bot); nvgLineTo(vg, x, y); nvgStrokeColor(vg, c); nvgStrokeWidth(vg, 1); nvgStroke(vg);
            nvgBeginPath(vg); nvgRect(vg, x, y - .5f, std::max(2.f, std::min(float(n.length * ppb_) - 2, 14.f)), 1.5f);
            nvgFillColor(vg, c); nvgFill(vg);
            nvgBeginPath(vg); nvgCircle(vg, x, y, 2.5f); nvgFillColor(vg, c); nvgFill(vg);
        }
    nvgRestore(vg);
}

void PianoRollView::drawScrollbars(NVGcontext* vg, const Pattern& p, const Layout& L)
{
    for (const Rect* r : {&L.vscroll, &L.hscroll}) {
        nvgBeginPath(vg); nvgRect(vg, r->x, r->y, r->w, r->h); nvgFillColor(vg, rgb(15, 18, 20)); nvgFill(vg);
    }
    const float cw = contentW(p), ch = contentH();
    if (cw > L.grid.w) {
        const float tw = std::max(20.f, L.hscroll.w * L.grid.w / cw);
        const float tx = L.hscroll.x + (L.hscroll.w - tw) * scrollX_ / (cw - L.grid.w);
        scrollThumb(vg, tx + .5f, L.hscroll.y + 1.5f, tw - 1, L.hscroll.h - 3, false);
    }
    if (ch > L.grid.h) {
        const float th = std::max(20.f, L.vscroll.h * L.grid.h / ch);
        const float ty = L.vscroll.y + (L.vscroll.h - th) * scrollY_ / (ch - L.grid.h);
        scrollThumb(vg, L.vscroll.x + 1.5f, ty + .5f, L.vscroll.w - 3, th - 1, true);
    }
}

/* ------------------------------------------------------------ input */

void PianoRollView::audition(int key, int vel)
{
    const Pattern* p = pattern();
    if (!p || key == auditionKey_) return;
    stopAudition();
    auditionKey_ = key;
    auditionCh_ = p->channel;
    Audio().NoteOn(auditionCh_, key, vel, false);
}

void PianoRollView::stopAudition()
{
    if (auditionKey_ >= 0) Audio().NoteOff(auditionCh_, auditionKey_, false);
    auditionKey_ = -1;
}

void PianoRollView::setVelocityAt(Pattern& p, Rml::Vector2f pt, const Layout& L)
{
    const float top = L.lane.y + 6, bot = L.lane.y + L.lane.h - 2;
    const int v = std::clamp(int(std::lround((bot - pt.y) / (bot - top) * 127)), 1, 127);
    bool any = false;
    for (int pass = 0; pass < 2 && !any; ++pass) // prefer selected notes under the mouse
        for (Note& n : p.notes) {
            if (pass == 0 && !selected(n.id)) continue;
            if (std::fabs(xOfBeat(n.start) - pt.x) <= 4) { n.velocity = v; any = true; }
        }
    if (any) { lastVel_ = v; State().touch(); }
}

void PianoRollView::onPress(Rml::Vector2f pt, int button, bool shift, bool ctrl)
{
    AppState& st = State();
    Pattern* p = pattern();
    if (!p) return;
    Checkpoint(); // whatever the press and its drag change (draw, move, resize, erase, velocity, the length)
    const Layout L = layout();
    m0_ = m1_ = pt;

    if (L.ruler.hit(pt)) {
        if (std::fabs(pt.x - xOfBeat(p->length)) < 8) { mode_ = Mode::PatLen; return; }
        if (st.songMode) { st.songMode = false; st.touch(); }
        Audio().Locate(snapped(beatAtX(pt.x), false));
        mode_ = Mode::Locate;
    } else if (L.keys.hit(pt)) {
        mode_ = Mode::Keys;
        audition(keyAtY(pt.y), std::clamp(int(40 + 87 * pt.x / kKeysW), 1, 127));
    } else if (L.split.hit(pt)) {
        mode_ = Mode::Split; laneH0_ = laneH_;
    } else if (L.hscroll.hit(pt)) {
        mode_ = Mode::HScroll; scroll0_ = scrollX_;
    } else if (L.vscroll.hit(pt)) {
        mode_ = Mode::VScroll; scroll0_ = scrollY_;
    } else if (L.lane.hit(pt)) {
        mode_ = Mode::Vel;
        setVelocityAt(*p, pt, L);
    } else if (L.grid.hit(pt)) {
        bool nearEnd = false;
        const int id = noteAt(*p, pt, &nearEnd);
        if (button == 1 || st.pianoTool == EditTool::Erase) {
            if (id) { auto& v = p->notes; v.erase(std::remove_if(v.begin(), v.end(), [id](const Note& n) { return n.id == id; }), v.end()); st.touch(); }
            sel_.erase(std::remove(sel_.begin(), sel_.end(), id), sel_.end());
            mode_ = Mode::Erase;
        } else if (button == 0) {
            if (!id && ctrl) { mode_ = Mode::Select; if (!shift) sel_.clear(); MarkDirty(); return; }
            int target = id;
            if (!id) { // new note
                Note n;
                n.id = st.song.newId();
                n.key = keyAtY(pt.y);
                n.start = snapped(beatAtX(pt.x), true);
                n.length = lastLen_;
                n.velocity = lastVel_;
                p->notes.push_back(n);
                target = n.id;
                sel_.clear();
                st.touch();
            } else if (shift) {
                if (selected(id)) { sel_.erase(std::remove(sel_.begin(), sel_.end(), id), sel_.end()); MarkDirty(); return; }
            } else if (!selected(id)) sel_.clear();
            if (!selected(target)) sel_.push_back(target);
            mode_ = nearEnd ? Mode::Resize : Mode::Move;
            anchorId_ = target;
            orig_.clear();
            for (const Note& n : p->notes)
                if (selected(n.id)) orig_.push_back({n.id, n.start, n.length, n.key});
            if (const Note* a = p->findNote(target)) { anchorKey_ = a->key; lastLen_ = a->length; lastVel_ = a->velocity; audition(a->key, a->velocity); }
        }
    }
    MarkDirty();
}

void PianoRollView::onDrag(Rml::Vector2f pt, bool shift)
{
    AppState& st = State();
    Pattern* p = pattern();
    if (!p) return;
    const Layout L = layout();
    m1_ = pt;
    const double s = shift ? 0 : st.pianoSnap;
    auto snapDelta = [s](double d) { return s > 0 ? std::round(d / s) * s : d; };

    switch (mode_) {
    case Mode::Locate: Audio().Locate(snapped(beatAtX(pt.x), false)); break;
    case Mode::PatLen: {
        const double b = std::max(1.0, std::round(beatAtX(pt.x)));
        if (b != p->length) { p->length = b; st.touch(); }
        break;
    }
    case Mode::Keys: audition(keyAtY(pt.y), std::clamp(int(40 + 87 * pt.x / kKeysW), 1, 127)); break;
    case Mode::Split: laneH_ = std::max(30.f, laneH0_ - (pt.y - m0_.y)); break;
    case Mode::HScroll: {
        const float cw = contentW(*p), tw = std::max(20.f, L.hscroll.w * L.grid.w / cw);
        if (L.hscroll.w > tw) scrollX_ = scroll0_ + (pt.x - m0_.x) * (cw - L.grid.w) / (L.hscroll.w - tw);
        break;
    }
    case Mode::VScroll: {
        const float ch = contentH(), th = std::max(20.f, L.vscroll.h * L.grid.h / ch);
        if (L.vscroll.h > th) scrollY_ = scroll0_ + (pt.y - m0_.y) * (ch - L.grid.h) / (L.vscroll.h - th);
        break;
    }
    case Mode::Vel: setVelocityAt(*p, pt, L); break;
    case Mode::Erase:
        if (L.grid.hit(pt))
            if (const int id = noteAt(*p, pt, nullptr)) {
                auto& v = p->notes;
                v.erase(std::remove_if(v.begin(), v.end(), [id](const Note& n) { return n.id == id; }), v.end());
                st.touch();
            }
        break;
    case Mode::Select: {
        const double b0 = beatAtX(std::min(m0_.x, m1_.x)), b1 = beatAtX(std::max(m0_.x, m1_.x));
        const int k0 = keyAtY(std::max(m0_.y, m1_.y)), k1 = keyAtY(std::min(m0_.y, m1_.y));
        sel_.clear();
        for (const Note& n : p->notes)
            if (n.key >= k0 && n.key <= k1 && n.start < b1 && n.start + n.length > b0) sel_.push_back(n.id);
        break;
    }
    case Mode::Move: {
        double db = snapDelta((pt.x - m0_.x) / ppb_);
        int dk = int(std::lround(-(pt.y - m0_.y) / rowH_));
        for (const Orig& o : orig_) { db = std::max(db, -o.start); dk = std::clamp(dk, -o.key, 127 - o.key); }
        for (const Orig& o : orig_)
            if (Note* n = p->findNote(o.id)) { n->start = o.start + db; n->key = o.key + dk; }
        if (const Note* a = p->findNote(anchorId_)) if (a->key != anchorKey_) { anchorKey_ = a->key; audition(a->key, a->velocity); }
        st.touch();
        break;
    }
    case Mode::Resize: {
        const double dl = snapDelta((pt.x - m0_.x) / ppb_);
        for (const Orig& o : orig_)
            if (Note* n = p->findNote(o.id)) n->length = std::max(s > 0 ? s : 1.0 / 64, o.length + dl);
        if (const Note* a = p->findNote(anchorId_)) lastLen_ = a->length;
        st.touch();
        break;
    }
    case Mode::None: return;
    }
    clampScroll();
    MarkDirty();
}

void PianoRollView::onRelease()
{
    mode_ = Mode::None;
    stopAudition();
    MarkDirty();
}

void PianoRollView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown:
        onPress(LocalMouse(e), e.GetParameter<int>("button", 0), e.GetParameter<int>("shift_key", 0) != 0, e.GetParameter<int>("ctrl_key", 0) != 0);
        break;
    case Rml::EventId::Drag:
        onDrag(LocalMouse(e), e.GetParameter<int>("shift_key", 0) != 0);
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        onRelease();
        break;
    case Rml::EventId::Mousemove: {
        if (mode_ != Mode::None) break;
        const Rml::Vector2f pt = LocalMouse(e);
        const char* cursor = "arrow";
        const Layout L = layout();
        if (Pattern* p = pattern()) {
            bool nearEnd = false;
            if (L.grid.hit(pt) && noteAt(*p, pt, &nearEnd) && nearEnd) cursor = "resize";
            else if (L.ruler.hit(pt) && std::fabs(pt.x - xOfBeat(p->length)) < 8) cursor = "resize";
            else if (L.split.hit(pt)) cursor = "resize";
        }
        SetProperty("cursor", cursor);
        break;
    }
    case Rml::EventId::Mousescroll: {
        const float d = e.GetParameter<float>("wheel_delta_y", 0.f);
        const Rml::Vector2f pt = LocalMouse(e);
        if (e.GetParameter<int>("ctrl_key", 0)) Zoom(d < 0 ? 1.2f : 1 / 1.2f, pt.x);
        else if (e.GetParameter<int>("alt_key", 0)) { rowH_ = std::clamp(rowH_ * (d < 0 ? 1.15f : 1 / 1.15f), 6.f, 28.f); }
        else if (e.GetParameter<int>("shift_key", 0)) scrollX_ += d * 60;
        else scrollY_ += d * rowH_ * 3;
        clampScroll();
        MarkDirty();
        e.StopPropagation();
        break;
    }
    default: break;
    }
}

} // namespace daw
