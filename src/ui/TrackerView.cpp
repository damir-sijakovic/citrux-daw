#include "ui/TrackerView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/TrackerFx.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr float kBarH = 22, kHeadH = 16, kRowH = 15, kCh = 7.4f; // units; kCh: a mono character
constexpr float kViewH = 280, kSbW = 10; // the view's height (its dp, the CSS), the scrollbar
constexpr float kXRow = 8, kXNote = 34, kXVol = 70, kXFx = 98, kXEnd = 126, kXHelp = 142;
const char* const kNames[12] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};

// a text in fixed character cells (kCh wide), so the columns and the edit cursor line up
void cellText(NVGcontext* vg, float x, float y, const std::string& t)
{
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    for (size_t i = 0; i < t.size(); ++i) {
        const char c[2] = {t[i], 0};
        nvgText(vg, x + (float(i) + .5f) * kCh, y, c, nullptr);
    }
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
}

std::string noteText(int note)
{
    if (note == TrackerFx::kOff) return "===";
    if (note == TrackerFx::kEmpty) return "---";
    const int key = note - 1;
    const int oct = key / 12 - 1;
    char b[16];
    if (oct < 0) std::snprintf(b, sizeof b, "%s_", kNames[key % 12]);
    else std::snprintf(b, sizeof b, "%s%d", kNames[key % 12], oct);
    return b;
}

// what the command under the cursor does
std::string fxHelp(int cmd, int prm)
{
    const int x = prm >> 4, y = prm & 15;
    char b[96];
    switch (cmd) {
    case 0: if (!prm) return "no effect"; std::snprintf(b, sizeof b, "arpeggio: note, +%d, +%d", x, y); break;
    case 1: std::snprintf(b, sizeof b, "slide up %.2f st a tick", prm / 16.f); break;
    case 2: std::snprintf(b, sizeof b, "slide down %.2f st a tick", prm / 16.f); break;
    case 3: if (!prm) return "slide to the note (speed as before)"; std::snprintf(b, sizeof b, "slide to the note, %.2f st a tick", prm / 16.f); break;
    case 4: std::snprintf(b, sizeof b, "vibrato speed %d, depth %.2f st (0: as before)", x, y / 8.f); break;
    case 0xB: std::snprintf(b, sizeof b, "jump to row %02d", prm); break;
    case 0xC: std::snprintf(b, sizeof b, "velocity %02X of 40", std::min(prm, 64)); break;
    case 0xD: std::snprintf(b, sizeof b, "restart at row %02d", prm); break;
    case 0xF: if (prm > 0 && prm < 0x20) std::snprintf(b, sizeof b, "speed %d ticks a row", prm); else return "speed: 01-1F"; break;
    case 0xE:
        switch (x) {
        case 1: std::snprintf(b, sizeof b, "fine slide up %.2f st", y / 16.f); break;
        case 2: std::snprintf(b, sizeof b, "fine slide down %.2f st", y / 16.f); break;
        case 6: if (!y) return "loop start"; std::snprintf(b, sizeof b, "loop back %d times", y); break;
        case 9: std::snprintf(b, sizeof b, "retrigger every %d ticks", y); break;
        case 0xC: std::snprintf(b, sizeof b, "note off after %d ticks", y); break;
        case 0xD: std::snprintf(b, sizeof b, "note %d ticks late", y); break;
        default: return "E1x E2x E6x E9x ECx EDx";
        }
        break;
    default: return "(not used)";
    }
    return b;
}

const char* const kLegend[] = {
    "0xy arpeggio +x +y", "1xx slide up", "2xx slide down", "3xx slide to note", "4xy vibrato",
    "Bxx jump to row", "Cxx velocity", "Dxx restart at row", "Fxx speed (ticks)",
    "E1x E2x fine slide", "E6x loop", "E9x retrigger", "ECx note off", "EDx note delay",
};

int hexKey(Rml::Input::KeyIdentifier k)
{
    using namespace Rml::Input;
    if (k >= KI_0 && k <= KI_9) return int(k - KI_0);
    if (k >= KI_NUMPAD0 && k <= KI_NUMPAD9) return int(k - KI_NUMPAD0);
    if (k >= KI_A && k <= KI_F) return 10 + int(k - KI_A);
    return -1;
}
} // namespace

const TrackerFx* TrackerView::curFx_ = nullptr;
int TrackerView::curRow_ = 0, TrackerView::curCol_ = 0;
TrackerView* TrackerView::editing_ = nullptr;

TrackerView::~TrackerView()
{
    if (editing_ == this) editing_ = nullptr;
}

void TrackerView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<TrackerFx*>(Audio().Fx(chain, index));
    if (fx_ != curFx_) { curFx_ = fx_; curRow_ = curCol_ = 0; if (editing_) editing_ = nullptr; }
    else if (editing_) editing_ = this; // rebuilt while editing: this one goes on
    MarkDirty();
}

TrackerFx* TrackerView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

float TrackerView::maxScroll() const
{
    const TrackerFx* fx = target();
    const int n = fx ? fx->Rows() : 0;
    return std::max(0.f, n * kRowH + 4 - (H_ - top_));
}

void TrackerView::scrollTo(float units)
{
    const float s = std::clamp(units, 0.f, maxScroll());
    if (s != scroll_) { scroll_ = s; MarkDirty(); }
}

void TrackerView::setEdit(bool on)
{
    editing_ = on ? this : (editing_ == this ? nullptr : editing_);
    if (on) Audio().AllNotesOff(); // keys held into edit mode
    MarkDirty();
}

void TrackerView::ensureVisible(int row)
{
    const float y0 = row * kRowH, y1 = y0 + kRowH, vis = H_ - top_;
    if (y0 < scroll_) scrollTo(y0 - 2 * kRowH);
    else if (y1 > scroll_ + vis) scrollTo(y1 - vis + 2 * kRowH);
}

void TrackerView::moveTo(int row, int col)
{
    TrackerFx* fx = target();
    if (!fx) return;
    const int n = fx->Rows();
    curRow_ = ((row % n) + n) % n; // wraps, as in a tracker
    curCol_ = std::clamp(col, 0, 5);
    ensureVisible(curRow_);
    MarkDirty();
}

void TrackerView::Tick(double)
{
    TrackerFx* fx = target();
    if (!fx) return;
    const int n = fx->Rows();
    if (curRow_ >= n) curRow_ = n - 1;
    if (scroll_ > maxScroll()) scrollTo(maxScroll()); // fewer rows
    const int play = fx->playing.load();
    if (play != lastPlay_) {
        lastPlay_ = play;
        if (play >= 0 && editing_ != this) ensureVisible(play); // follows the playback
    }
    std::string sig = std::to_string(play) + "|" + std::to_string(hover_) + "|" + std::to_string(curRow_) + ":" + std::to_string(curCol_) + "|" +
                      std::to_string(editing_ == this) + "|" + std::to_string(int(scroll_ * 10)) + "|" + std::to_string(State().octave) + "|";
    for (int i = 0; i < TrackerFx::kCount; ++i) sig += std::to_string(int(fx->Get(i))) + ",";
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

int TrackerView::buttonAt(float x, float y) const
{
    for (const Btn& b : btns_)
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return b.id;
    return -1;
}

int TrackerView::colAt(float x) const
{
    if (x < kXVol - 3) return 0;
    if (x < kXFx - 3) return x < kXVol + kCh ? 1 : 2;
    if (x < kXFx + kCh) return 3;
    return x < kXFx + 2 * kCh ? 4 : 5;
}

void TrackerView::Draw(NVGcontext* vg, float w, float h)
{
    TrackerFx* fx = target();
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    if (!fx) return;
    const int n = fx->Rows();
    // units: the element is kViewH units tall (its dp height), u_ pixels each
    u_ = h / kViewH;
    W_ = w / u_;
    H_ = kViewH;
    const bool two = W_ < 380;
    const float bar = kBarH * (two ? 2 : 1);
    top_ = bar + kHeadH;
    const float top = top_;
    scroll_ = std::clamp(scroll_, 0.f, maxScroll());
    nvgSave(vg);
    nvgScale(vg, u_, u_);
    const bool edit = editing_ == this;
    const int play = fx->playing.load();

    // the rows, scrolled, under the titles
    nvgSave(vg);
    nvgScissor(vg, 0, top, kXEnd + 2, H_ - top);
    nvgTranslate(vg, 0, -scroll_);
    nvgFontFace(vg, kMonoFont);
    nvgFontSize(vg, 12);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    const NVGcolor orange = rgb(255, 150, 60), red = rgb(220, 80, 70);
    const int first = std::max(0, int(scroll_ / kRowH)), last = std::min(n, int((scroll_ + H_ - top) / kRowH) + 1);
    for (int r = first; r < last; ++r) {
        const float y = top + r * kRowH, cy = y + kRowH / 2 + .5f;
        if (r == play) { nvgBeginPath(vg); nvgRect(vg, 2, y, kXEnd - 2, kRowH); nvgFillColor(vg, rgb(60, 92, 56)); nvgFill(vg); }
        else if (r % 4 == 0) { nvgBeginPath(vg); nvgRect(vg, 2, y, kXEnd - 2, kRowH); nvgFillColor(vg, rgb(36, 43, 47)); nvgFill(vg); }
        if (r == curRow_) {
            nvgBeginPath(vg); nvgRect(vg, 2, y, kXEnd - 2, kRowH); nvgFillColor(vg, edit ? nvgRGBA(220, 80, 70, 50) : nvgRGBA(255, 255, 255, 22)); nvgFill(vg);
            // the cell
            float cx = kXNote, cw = 3 * kCh;
            if (curCol_ == 1 || curCol_ == 2) { cx = kXVol + (curCol_ - 1) * kCh; cw = kCh; }
            else if (curCol_ >= 3) { cx = kXFx + (curCol_ - 3) * kCh; cw = kCh; }
            nvgBeginPath(vg); nvgRect(vg, cx - 1, y + 1, cw + 2, kRowH - 2);
            nvgStrokeColor(vg, edit ? red : text()); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
        const TrackerFx::Row row = fx->GetRow(r);
        char num[8];
        std::snprintf(num, sizeof num, "%02d", r);
        nvgFillColor(vg, r == play ? led() : r % 4 == 0 ? text() : text3());
        cellText(vg, kXRow, cy, num);
        nvgFillColor(vg, row.note == TrackerFx::kEmpty ? text3() : row.note == TrackerFx::kOff ? text() : led());
        cellText(vg, kXNote, cy, noteText(row.note));
        char v[16];
        if (row.vol >= 0) std::snprintf(v, sizeof v, "%02X", row.vol); else std::snprintf(v, sizeof v, "--");
        nvgFillColor(vg, row.vol >= 0 ? text() : text3());
        cellText(vg, kXVol, cy, v);
        char f[8];
        if (row.hasFx()) std::snprintf(f, sizeof f, "%X%02X", row.cmd, row.prm); else std::snprintf(f, sizeof f, "...");
        nvgFillColor(vg, row.hasFx() ? orange : text3());
        cellText(vg, kXFx, cy, f);
    }
    for (float x : {kXNote - 5, kXVol - 5, kXFx - 5, kXEnd}) { // column lines
        nvgBeginPath(vg); nvgMoveTo(vg, x, top); nvgLineTo(vg, x, top + n * kRowH);
        nvgStrokeColor(vg, rgb(50, 60, 64)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    nvgRestore(vg);

    // the scrollbar (right edge, beside the rows)
    {
        const float x = W_ - kSbW, y0 = top, th = H_ - top;
        nvgBeginPath(vg); nvgRect(vg, x, y0, kSbW, th); nvgFillColor(vg, rgb(15, 18, 20)); nvgFill(vg);
        const float content = n * kRowH + 4, vis = H_ - top;
        if (content > vis) {
            const float bh = std::max(16.f, th * vis / content), by = y0 + (th - bh) * (scroll_ / std::max(1.f, maxScroll()));
            nvgBeginPath(vg); nvgRoundedRect(vg, x + 1, by, kSbW - 2, bh, 2);
            NVGpaint g = nvgLinearGradient(vg, x, 0, x + kSbW, 0, dragBar_ ? rgb(150, 170, 176) : rgb(124, 142, 147), rgb(86, 103, 109));
            nvgFillPaint(vg, g); nvgFill(vg);
            nvgStrokeColor(vg, rgb(26, 32, 36)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
    }

    // the toolbar and the titles (fixed)
    nvgBeginPath(vg); nvgRect(vg, 0, 0, W_, top); nvgFillColor(vg, rgb(28, 33, 36)); nvgFill(vg);
    btns_.clear();
    char rows[16], spd[16];
    std::snprintf(rows, sizeof rows, "%d", n);
    std::snprintf(spd, sizeof spd, "%d", std::clamp(int(fx->Get(TrackerFx::kSpeed)), 1, 31));
    btns_.push_back({0, 0, 40, 16, kBtnEdit, "EDIT"});
    btns_.push_back({0, 0, 44, 16, kBtnClear, "CLEAR"});
    btns_.push_back({0, 0, 30, 16, kBtnIns, "INS"});
    btns_.push_back({0, 0, 30, 16, kBtnDel, "DEL"});
    btns_.push_back({0, 0, 16, 16, kBtnRowsDn, "-"});
    btns_.push_back({0, 0, 16, 16, kBtnRowsUp, "+"});
    btns_.push_back({0, 0, 16, 16, kBtnSpdDn, "-"});
    btns_.push_back({0, 0, 16, 16, kBtnSpdUp, "+"});
    {
        float x = 6, y = 3;
        for (Btn& b : btns_) {
            if (b.id == kBtnRowsDn) { if (two) { x = 6; y += kBarH; } x += 36; } // the "ROWS" label before it
            if (b.id == kBtnSpdDn) x += 52;                                      // the value, "SPEED"
            b.x = x;
            b.y = y;
            x += b.w + (b.id == kBtnRowsDn || b.id == kBtnSpdDn ? 22 : 4);
        }
    }
    nvgFontFace(vg, kLabelFont);
    nvgFontSize(vg, 10);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    for (const Btn& b : btns_) {
        const bool on = b.id == kBtnEdit && edit;
        nvgBeginPath(vg); nvgRoundedRect(vg, b.x, b.y, b.w, b.h, 3);
        nvgFillColor(vg, on ? rgb(150, 50, 44) : hover_ == b.id ? rgb(78, 96, 102) : rgb(48, 60, 64)); nvgFill(vg);
        nvgStrokeColor(vg, rgb(90, 108, 114)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        nvgFillColor(vg, on ? rgb(255, 220, 210) : text());
        nvgText(vg, b.x + b.w / 2, b.y + b.h / 2 + .5f, b.label.c_str(), nullptr);
    }
    for (const Btn& b : btns_) { // the values between their - / +, the labels before
        if (b.id != kBtnRowsDn && b.id != kBtnSpdDn) continue;
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 11); nvgFillColor(vg, led());
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgText(vg, b.x + b.w + 11, b.y + b.h / 2 + .5f, b.id == kBtnRowsDn ? rows : spd, nullptr);
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9); nvgFillColor(vg, text3());
        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgText(vg, b.x - 3, b.y + b.h / 2 + .5f, b.id == kBtnRowsDn ? "ROWS" : "SPEED", nullptr);
    }
    const float hy = bar + kHeadH / 2;
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9); nvgFillColor(vg, text3());
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgText(vg, kXRow, hy, "ROW", nullptr);
    nvgText(vg, kXNote, hy, "NOTE", nullptr);
    nvgText(vg, kXVol, hy, "VOL", nullptr);
    nvgText(vg, kXFx, hy, "FX", nullptr);
    char oct[24];
    std::snprintf(oct, sizeof oct, edit ? "EDIT  OCT %d" : "OCT %d", State().octave);
    nvgFillColor(vg, edit ? red : text3());
    nvgText(vg, kXHelp, hy, oct, nullptr);
    nvgBeginPath(vg); nvgMoveTo(vg, 0, top - .5f); nvgLineTo(vg, W_, top - .5f);
    nvgStrokeColor(vg, rgb(70, 82, 88)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    // beside the column (fixed): what the cursor's command does, then all of them
    if (W_ - kSbW > kXHelp + 120) {
        nvgSave(vg);
        nvgScissor(vg, kXHelp - 4, top, W_ - kSbW - kXHelp, H_ - top);
        const TrackerFx::Row cr = fx->GetRow(curRow_);
        float y = top + 10;
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10);
        nvgFillColor(vg, orange);
        char head[16];
        std::snprintf(head, sizeof head, "%X%02X", cr.cmd, cr.prm);
        nvgText(vg, kXHelp, y, (std::string(head) + " " + fxHelp(cr.cmd, cr.prm)).c_str(), nullptr);
        y += 18;
        nvgFillColor(vg, text3());
        for (const char* l : kLegend) { nvgText(vg, kXHelp, y, l, nullptr); y += 12; }
        y += 6;
        nvgText(vg, kXHelp, y, edit ? "keys: notes / hex, ` = off, Esc: done" : "EDIT or double-click: type", nullptr);
        nvgRestore(vg);
    }
    nvgRestore(vg);
}

void TrackerView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    TrackerFx* fx = target();
    if (!fx) return;
    const Rml::Vector2f mp = LocalMouse(e);
    const float mx = mp.x / u_, my = mp.y / u_;
    const float top = top_;
    const bool onBar = mx >= W_ - kSbW && my >= top;
    auto changed = [&] { State().touch(); MarkDirty(); };
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        if (e.GetParameter<int>("button", 0) != 0) break;
        if (my < top) { // the toolbar
            const int n = fx->Rows(), spd = int(fx->Get(TrackerFx::kSpeed));
            switch (buttonAt(mx, my)) {
            case kBtnEdit: setEdit(editing_ != this); break;
            case kBtnClear: fx->Clear(); changed(); break;
            case kBtnIns: fx->InsertRow(curRow_); changed(); break;
            case kBtnDel: fx->DeleteRow(curRow_); changed(); break;
            case kBtnRowsDn: fx->Set(TrackerFx::kRows, float(std::max(1, n - (n > 16 ? 4 : 1)))); changed(); break;
            case kBtnRowsUp: fx->Set(TrackerFx::kRows, float(std::min(TrackerFx::kMaxRows, n + (n >= 16 ? 4 : 1)))); changed(); break;
            case kBtnSpdDn: fx->Set(TrackerFx::kSpeed, float(std::max(1, spd - 1))); changed(); break;
            case kBtnSpdUp: fx->Set(TrackerFx::kSpeed, float(std::min(31, spd + 1))); changed(); break;
            default: break;
            }
            break;
        }
        if (onBar) { // the thumb: drag it; the track: a page up / down
            const float th = H_ - top, content = fx->Rows() * kRowH + 4, vis = H_ - top;
            const float bh = std::max(16.f, th * vis / std::max(content, vis));
            const float by = top + (th - bh) * (scroll_ / std::max(1.f, maxScroll()));
            if (my >= by && my < by + bh) { dragBar_ = true; dragY_ = my; dragScroll_ = scroll_; }
            else scrollTo(scroll_ + (my < by ? -vis : vis) * .9f);
            MarkDirty();
            break;
        }
        const int r = int(std::floor((my - top + scroll_) / kRowH));
        if (r >= 0 && r < fx->Rows() && mx < kXEnd) { curRow_ = r; curCol_ = colAt(mx); MarkDirty(); }
        break;
    }
    case Rml::EventId::Drag:
        if (dragBar_) {
            const float th = H_ - top, content = fx->Rows() * kRowH + 4, vis = H_ - top;
            const float bh = std::max(16.f, th * vis / std::max(content, vis));
            scrollTo(dragScroll_ + (my - dragY_) * maxScroll() / std::max(1.f, th - bh));
        }
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        if (dragBar_) { dragBar_ = false; MarkDirty(); }
        break;
    case Rml::EventId::Mousescroll:
        if (maxScroll() > 0) {
            scrollTo(scroll_ + e.GetParameter<float>("wheel_delta_y", 0.f) * 3 * kRowH);
            e.StopPropagation(); // the panel around does not scroll too
        }
        break;
    case Rml::EventId::Dblclick:
        if (my >= top && mx < kXEnd) setEdit(editing_ != this);
        break;
    case Rml::EventId::Mousemove: {
        const int b = my < top ? buttonAt(mx, my) : -1;
        if (b != hover_) { hover_ = b; MarkDirty(); }
        break;
    }
    case Rml::EventId::Mouseout:
        if (hover_ >= 0) { hover_ = -1; MarkDirty(); }
        break;
    default: break;
    }
}

bool TrackerView::EditKey(Rml::Input::KeyIdentifier key, int modifiers, int noteOffset)
{
    return editing_ && editing_->key(key, modifiers, noteOffset);
}

bool TrackerView::key(Rml::Input::KeyIdentifier k, int mods, int noteOffset)
{
    using namespace Rml::Input;
    TrackerFx* fx = target();
    if (!fx) { setEdit(false); return false; }
    if (mods & (KM_CTRL | KM_ALT | KM_META)) return false;
    const bool shift = mods & KM_SHIFT;
    const int n = fx->Rows();
    TrackerFx::Row row = fx->GetRow(curRow_);
    auto store = [&] { fx->SetRow(curRow_, row); State().touch(); MarkDirty(); };
    switch (k) {
    case KI_ESCAPE: setEdit(false); return true;
    case KI_UP: moveTo(curRow_ - (shift ? 4 : 1), curCol_); return true;
    case KI_DOWN: moveTo(curRow_ + (shift ? 4 : 1), curCol_); return true;
    case KI_LEFT: if (curCol_ > 0) moveTo(curRow_, curCol_ - 1); return true;
    case KI_RIGHT: if (curCol_ < 5) moveTo(curRow_, curCol_ + 1); return true;
    case KI_TAB: moveTo(curRow_, curCol_ == 0 ? 1 : curCol_ < 3 ? 3 : 0); return true;
    case KI_HOME: moveTo(0, curCol_); return true;
    case KI_END: moveTo(n - 1, curCol_); return true;
    case KI_INSERT: fx->InsertRow(curRow_); State().touch(); MarkDirty(); return true;
    case KI_BACK: fx->DeleteRow(curRow_); State().touch(); MarkDirty(); return true;
    case KI_DELETE:
        if (curCol_ == 0) { row.note = TrackerFx::kEmpty; row.vol = -1; }
        else if (curCol_ <= 2) row.vol = -1;
        else row.cmd = row.prm = 0;
        store();
        moveTo(curRow_ + 1, curCol_);
        return true;
    case KI_SPACE: case KI_PRIOR: case KI_NEXT: return false; // play, the octave
    default: break;
    }
    if (k >= KI_F1 && k <= KI_F12) return false;
    if (curCol_ == 0) {
        if (k == KI_OEM_3 || (k == KI_1 && noteOffset < 0)) { row.note = TrackerFx::kOff; store(); moveTo(curRow_ + 1, 0); return true; }
        if (noteOffset >= 0) {
            row.note = 1 + std::clamp(12 * (State().octave + 1) + noteOffset, 0, 127);
            store();
            moveTo(curRow_ + 1, 0);
            return true;
        }
        return k != KI_UNKNOWN; // other keys do not play while editing
    }
    const int d = hexKey(k);
    if (d < 0) return k != KI_UNKNOWN;
    switch (curCol_) {
    case 1: row.vol = std::min(64, d * 16 + (row.vol < 0 ? 0 : row.vol & 15)); break;
    case 2: row.vol = std::min(64, (row.vol < 0 ? 0 : row.vol & 0xF0) | d); break;
    case 3: row.cmd = d; break;
    case 4: row.prm = d * 16 + (row.prm & 15); break;
    case 5: row.prm = (row.prm & 0xF0) | d; break;
    default: break;
    }
    store();
    moveTo(curRow_ + 1, curCol_);
    return true;
}

} // namespace daw
