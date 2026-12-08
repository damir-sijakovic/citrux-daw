#include "ui/MixerView.h"
#include "AppState.h"
#include "Automation.h"
#include "audio/Engine.h"
#include "audio/MidiIn.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr float kMinStripW = 34, kMaxStripW = 72, kMasterW = 78, kGap = 2;
constexpr float kHeadH = 34, kKnobH = 40, kSendTitleH = 12, kSendRowH = 12, kBtnH = 18, kReadH = 18, kBusW = 64;

float meterPos(float peak) { return GainToFader(peak); } // same scale as the fader: 0 dB lines up

std::string presetName(int ch)
{
    return Audio().ChannelName(ch);
}
} // namespace

Strip& MixerView::strip(int i) { return i == kMaster ? Audio().master : isBus(i) ? Audio().bus[i - kBus0] : Audio().strip[i]; }

float MixerView::rightWidth() const { return kMasterW + float(Audio().Buses()) * (kBusW + kGap); }

void MixerView::refreshVisible()
{
    visible_ = RackChannels(); // (Audio Clips: routed from the Audio Clips window, no strips)
    std::fill(std::begin(pos_), std::end(pos_), -1);
    for (size_t k = 0; k < visible_.size(); ++k) pos_[visible_[k]] = int(k);
}

float MixerView::stripWidth() const
{
    const float avail = ContentSize().x - rightWidth() - 8;
    const float n = float(std::max<size_t>(1, visible_.size()));
    return std::clamp((avail - kGap * (n - 1)) / n, kMinStripW, kMaxStripW);
}

void MixerView::clampScroll()
{
    const float sw = stripWidth();
    const float total = float(visible_.size()) * (sw + kGap);
    scrollX_ = std::clamp(scrollX_, 0.f, std::max(0.f, total - (ContentSize().x - rightWidth() - 8)));
}

MixerView::StripLayout MixerView::layout(int i) const
{
    const Rml::Vector2f s = ContentSize();
    const float sw = i == kMaster ? kMasterW : isBus(i) ? kBusW : stripWidth();
    const float x = i == kMaster ? s.x - kMasterW - 2
                    : isBus(i)   ? s.x - kMasterW - 2 - float(Audio().Buses() - (i - kBus0)) * (kBusW + kGap) // buses left of the master
                                 : 2 + float(std::max(0, pos_[i])) * (stripWidth() + kGap) - scrollX_;
    StripLayout L;
    L.all = {x, 2, sw, s.y - 4};
    float y = 2;
    L.head = {x, y, sw, kHeadH}; y += kHeadH;
    L.knob = {x, y, sw, kKnobH}; y += kKnobH;
    // sends: "SEND", then one row per send bus (level bar + bus number), stacked; every strip keeps
    // the room so the faders line up
    const int rows = std::max(1, Audio().Buses());
    if (i < kChannels) {
        L.sendArea = {x, y, sw, kSendTitleH + rows * kSendRowH};
        L.pre = {x + sw - 4 - 26, y + 1, 26, kSendTitleH - 1}; // PRE: the sends before the fader / pan / mute
        const float nw = 14;
        for (int b = 0; b < Audio().Buses(); ++b) {
            const float ry = y + kSendTitleH + b * kSendRowH;
            L.send[b] = {x + 4, ry + 1, sw - 8 - nw - 2, 9};
            L.sendNum[b] = {x + sw - 4 - nw, ry, nw, 11};
        }
    }
    y += kSendTitleH + rows * kSendRowH;
    const float bw = (sw - 9) / 2;
    L.mute = {x + 3, y + 1, bw, kBtnH - 2};
    L.solo = {x + 6 + bw, y + 1, bw, kBtnH - 2};
    if (i == kMaster || isBus(i)) L.mute = {x + 3, y + 1, sw - 6, kBtnH - 2}, L.solo = {};
    y += kBtnH + 4;
    const float fh = std::max(30.f, s.y - 2 - kReadH - 6 - y);
    L.fader = {x + 4, y, sw * .5f - 4, fh};
    L.meter = {x + sw * .5f + 6, y, sw * .5f - 10, fh};
    L.readout = {x + 3, y + fh + 4, sw - 6, kReadH - 2};
    return L;
}

int MixerView::sendAt(const StripLayout& L, Rml::Vector2f p)
{
    for (int b = 0; b < kMaxBuses; ++b)
        if (L.send[b].hit(p) || L.sendNum[b].hit(p)) return b;
    return -1;
}

int MixerView::hitStrip(Rml::Vector2f p) const
{
    if (layout(kMaster).all.hit(p)) return kMaster;
    for (int b = 0; b < Audio().Buses(); ++b)
        if (layout(kBus0 + b).all.hit(p)) return kBus0 + b;
    if (p.x >= ContentSize().x - rightWidth() - 6) return -1;
    for (int i : visible_)
        if (layout(i).all.hit(p)) return i;
    return -1;
}

float MixerView::faderPosAt(const StripLayout& L, float y) const
{
    const float top = L.fader.y + 6, bot = L.fader.y + L.fader.h - 6;
    return std::clamp((bot - y) / (bot - top), 0.f, 1.f);
}

/* ------------------------------------------------------------ tick */

void MixerView::Tick(double dt)
{
    bool dirty = false;
    refreshVisible();
    for (int i = 0; i < kBus0 + Audio().Buses(); ++i) {
        Strip& s = strip(i);
        const float l = meterPos(s.peakL.load()), r = meterPos(s.peakR.load());
        if (std::fabs(l - shownPeak_[i][0]) > .002f || std::fabs(r - shownPeak_[i][1]) > .002f) {
            shownPeak_[i][0] = l; shownPeak_[i][1] = r;
            dirty = true;
        }
    }
    for (int c = 0; c < kChannels; ++c) {
        const unsigned n = Audio().NoteCounter(c);
        if (n != lastNotes_[c]) { lastNotes_[c] = n; flash_[c] = .12; dirty = true; }
        else if (flash_[c] > 0) { flash_[c] -= dt; if (flash_[c] <= 0) dirty = true; }
    }
    // controls / names
    std::string sig = std::to_string(State().songRevision) + "|" + std::to_string(State().channel) + (State().master ? "M" : "") + "|" + std::to_string(State().bus) + "|" +
                      std::to_string(State().sfRevision) + "|" + std::to_string(Audio().FxRevision()) + "|" + std::to_string(Audio().Buses());
    for (int c : visible_) sig += "#" + std::to_string(c);
    sig += "p" + std::to_string(Audio().masterPitch.load());
    for (int i = 0; i < kBus0 + Audio().Buses(); ++i) {
        const Strip& s = strip(i);
        char b[96];
        std::snprintf(b, sizeof b, "%.4f,%.3f,%d%d%d,%.3f,%.3f,%.3f,%.3f", s.gain.load(), s.pan.load(), int(s.mute.load()), int(s.solo.load()), int(s.pre.load()),
                      s.send[0].load(), s.send[1].load(), s.send[2].load(), s.send[3].load());
        sig += b;
        if (i < kChannels) sig += Audio().ChannelName(i);
    }
    if (sig != lastSig_) { lastSig_ = sig; dirty = true; }
    if (dirty) MarkDirty();
}

/* ------------------------------------------------------------ draw */

void MixerView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    clampScroll();
    nvgSave(vg);
    nvgScissor(vg, 0, 0, w - rightWidth() - 6, h);
    refreshVisible();
    for (int i : visible_) drawStrip(vg, i);
    nvgRestore(vg);
    // horizontal scroll indicator when the strips do not fit
    const float viewW = w - rightWidth() - 8, total = float(visible_.size()) * (stripWidth() + kGap);
    if (total > viewW + 1) {
        const float tw = std::max(30.f, viewW * viewW / total), tx = scrollX_ / (total - viewW) * (viewW - tw);
        nvgBeginPath(vg); nvgRect(vg, 0, h - 5, viewW, 5); nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
        scrollThumb(vg, tx, h - 5, tw, 5, false);
    }
    // master separator
    const float sx = w - rightWidth() - 5;
    nvgBeginPath(vg); nvgRect(vg, sx, 0, 2, h); nvgFillColor(vg, rgb(0, 0, 0)); nvgFill(vg);
    for (int b = 0; b < Audio().Buses(); ++b) drawStrip(vg, kBus0 + b);
    drawStrip(vg, kMaster);
}

void MixerView::drawStrip(NVGcontext* vg, int i)
{
    const StripLayout L = layout(i);
    const Strip& s = strip(i);
    const bool master = i == kMaster, busStrip = isBus(i);
    const bool sel = master ? State().master : busStrip ? State().bus == i - kBus0 : !State().master && State().bus < 0 && State().channel == i;
    const float x = L.all.x, sw = L.all.w;

    metalPanel(vg, x, L.all.y, sw, L.all.h);
    if (sel) {
        nvgBeginPath(vg); nvgRect(vg, x + 1, L.head.y + 1, sw - 2, L.head.h - 2);
        nvgFillPaint(vg, nvgLinearGradient(vg, 0, L.head.y, 0, L.head.y + L.head.h, rgb(81, 105, 127), rgb(60, 82, 102)));
        nvgFill(vg);
    }

    // header: number + activity LED + preset name
    char buf[48];
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    if (master) shadowText(vg, x + 6, L.head.y + 10, "MASTER", text());
    else if (busStrip) {
        std::snprintf(buf, sizeof buf, "BUS %d", i - kBus0 + 1);
        shadowText(vg, x + 5, L.head.y + 10, buf, rgb(150, 200, 230));
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10);
        nvgFillColor(vg, sel ? text() : points());
        nvgText(vg, x + 5, L.head.y + 25, "Send", nullptr);
    } else {
        std::snprintf(buf, sizeof buf, "%02d", i + 1);
        shadowText(vg, x + 5, L.head.y + 10, buf, i == kDrumChannel ? rgb(226, 196, 110) : text());
        ledDot(vg, x + sw - 9, L.head.y + 10, 3.5f, flash_[i] > 0);
        nvgSave(vg);
        nvgIntersectScissor(vg, x + 3, L.head.y, sw - (Audio().FxCount(i) > 0 ? 18 : 6), L.head.h); // room for the FX badge
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10);
        nvgFillColor(vg, sel ? text() : points());
        nvgText(vg, x + 5, L.head.y + 25, presetName(i).c_str(), nullptr);
        nvgRestore(vg);
    }
    if (Audio().FxCount(master ? kMasterFx : busStrip ? kBusFx + (i - kBus0) : i) > 0) { // effects on this strip
        nvgSave(vg);
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 8); nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, rgb(226, 196, 110));
        nvgText(vg, x + sw - 4, L.head.y + (master ? 10 : 25), "FX", nullptr);
        nvgRestore(vg);
    }

    // pan knob
    const float kcx = x + sw / 2, kcy = L.knob.y + 17, kr = std::min(11.f, (sw - 12) / 2);
    {
        // channels: pan (-1..1); the master: Pitch (-12..12 semitones, the same knob)
        const float mp = Audio().masterPitch.load();
        const float pan = master ? mp / 12.f : s.pan.load();
        const float a0 = NVG_PI * .75f, a1 = NVG_PI * 2.25f, amid = NVG_PI * 1.5f;
        const float a = amid + pan * (a1 - amid);
        nvgBeginPath(vg); nvgArc(vg, kcx, kcy, kr + 3, a0, a1, NVG_CW);
        nvgStrokeColor(vg, rgb(18, 21, 23)); nvgStrokeWidth(vg, 3); nvgStroke(vg);
        if (std::fabs(pan) > .005f) {
            nvgBeginPath(vg); nvgArc(vg, kcx, kcy, kr + 3, std::min(a, amid), std::max(a, amid), NVG_CW);
            nvgStrokeColor(vg, led()); nvgStrokeWidth(vg, 2); nvgStroke(vg);
        }
        nvgBeginPath(vg); nvgCircle(vg, kcx, kcy, kr);
        nvgFillPaint(vg, nvgLinearGradient(vg, kcx, kcy - kr, kcx, kcy + kr, rgb(130, 148, 154), rgb(54, 67, 73))); nvgFill(vg);
        nvgStrokeColor(vg, rgb(26, 32, 36)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        nvgBeginPath(vg); nvgMoveTo(vg, kcx + std::cos(a) * 3, kcy + std::sin(a) * 3); nvgLineTo(vg, kcx + std::cos(a) * (kr - 2), kcy + std::sin(a) * (kr - 2));
        nvgStrokeColor(vg, text()); nvgStrokeWidth(vg, 2); nvgStroke(vg);
        const int pv = int(std::lround(pan * 100));
        if (master) { // the master Pitch in cents
            const int ct = int(std::lround(mp * 100));
            if (ct == 0) std::snprintf(buf, sizeof buf, "PITCH");
            else std::snprintf(buf, sizeof buf, "%+d ct", ct);
        } else if (pv == 0) std::snprintf(buf, sizeof buf, "C");
        else std::snprintf(buf, sizeof buf, "%c%d", pv < 0 ? 'L' : 'R', std::abs(pv));
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, text3()); nvgText(vg, kcx, L.knob.y + L.knob.h - 4, buf, nullptr);
    }

    // sends: "SEND", then per send bus a level bar and its number
    if (L.sendArea.w > 0) {
        const int nb = Audio().Buses();
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9);
        if (nb) { // "SEND" on the left, the PRE button on the right
            nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
            if (sw >= 62) { nvgFillColor(vg, text()); nvgText(vg, x + 5, L.sendArea.y + kSendTitleH / 2 + 1, "SEND", nullptr); } // narrow: PRE only
            const Rect& P = L.pre;
            const bool on = s.pre.load();
            nvgBeginPath(vg); nvgRoundedRect(vg, P.x, P.y, P.w, P.h, 2);
            nvgFillColor(vg, on ? rgb(70, 150, 200) : rgb(48, 60, 64)); nvgFill(vg);
            nvgStrokeColor(vg, rgb(26, 32, 36)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
            nvgFontSize(vg, 8); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, on ? rgb(255, 255, 255) : text3()); nvgText(vg, P.x + P.w / 2, P.y + P.h / 2 + .5f, "PRE", nullptr);
        } else {
            nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, text3()); nvgText(vg, x + sw / 2, L.sendArea.y + kSendTitleH / 2 + 1, "NO SEND BUS", nullptr);
        }
        for (int b = 0; b < nb; ++b) {
            const Rect& B = L.send[b];
            nvgBeginPath(vg); nvgRect(vg, B.x, B.y, B.w, B.h); nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
            const float lv = std::clamp(s.send[b].load(), 0.f, 1.f);
            if (lv > 0) {
                nvgBeginPath(vg); nvgRect(vg, B.x + 1, B.y + 1, (B.w - 2) * lv, B.h - 2);
                nvgFillColor(vg, rgb(60, 200, 40)); nvgFill(vg);
            }
            nvgBeginPath(vg); nvgRect(vg, B.x, B.y, B.w, B.h);
            nvgStrokeColor(vg, rgb(0, 0, 0)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
            const Rect& N = L.sendNum[b];
            nvgBeginPath(vg); nvgRect(vg, N.x, N.y, N.w, N.h); nvgFillColor(vg, screen()); nvgFill(vg);
            nvgStrokeColor(vg, rgb(0, 0, 0)); nvgStroke(vg);
            nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
            nvgFillColor(vg, lv > 0 ? points() : text3());
            nvgText(vg, N.x + N.w / 2, N.y + N.h / 2 + .5f, std::to_string(b + 1).c_str(), nullptr);
        }
    }

    // mute / solo buttons
    auto button = [&](const Rect& r, const char* label, bool on, NVGcolor onCol) {
        if (r.w <= 0) return;
        nvgBeginPath(vg); nvgRoundedRect(vg, r.x, r.y, r.w, r.h, 2);
        nvgFillPaint(vg, on ? nvgLinearGradient(vg, 0, r.y, 0, r.y + r.h, onCol, nvgLerpRGBA(onCol, rgb(0, 0, 0), .4f))
                            : nvgLinearGradient(vg, 0, r.y, 0, r.y + r.h, rgb(116, 134, 139), rgb(68, 83, 90)));
        nvgFill(vg);
        nvgStrokeColor(vg, rgb(26, 32, 36)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, text()); nvgText(vg, r.x + r.w / 2, r.y + r.h / 2 + .5f, label, nullptr);
    };
    button(L.mute, "M", s.mute.load(), rgb(200, 80, 60));
    if (L.solo.w > 0) button(L.solo, "S", s.solo.load(), rgb(220, 190, 70));

    // fader track + scale
    const Rect& F = L.fader;
    const float top = F.y + 6, bot = F.y + F.h - 6;
    nvgBeginPath(vg); nvgRect(vg, F.x + F.w / 2 - 2, top, 4, bot - top);
    nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 8); nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE); // ends just left of the meter
    for (float db : {6.f, 0.f, -6.f, -12.f, -24.f, -48.f}) {
        const float yy = bot - GainToFader(std::pow(10.f, db / 20)) * (bot - top);
        nvgBeginPath(vg); nvgMoveTo(vg, F.x, std::floor(yy) + .5f); nvgLineTo(vg, F.x + 4, std::floor(yy) + .5f);
        nvgStrokeColor(vg, db == 0 ? points() : rgb(110, 125, 130)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        if (sw >= 56) {
            std::snprintf(buf, sizeof buf, "%+g", db);
            nvgFillColor(vg, rgb(155, 164, 174, 160)); nvgText(vg, L.meter.x - 2, yy, db == 0 ? "0" : buf, nullptr);
        }
    }
    // fader cap
    const float fp = GainToFader(s.gain.load());
    const float cy = bot - fp * (bot - top);
    const float cw = std::min(F.w, 22.f), ch = 12;
    const float cx = F.x + F.w / 2 - cw / 2;
    nvgBeginPath(vg); nvgRoundedRect(vg, cx, cy - ch / 2, cw, ch, 1.5f);
    nvgFillPaint(vg, nvgLinearGradient(vg, 0, cy - ch / 2, 0, cy + ch / 2, rgb(212, 240, 200), rgb(143, 183, 132)));
    nvgFill(vg);
    nvgStrokeColor(vg, rgb(26, 32, 36)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    nvgBeginPath(vg); nvgMoveTo(vg, cx + 2, std::floor(cy) + .5f); nvgLineTo(vg, cx + cw - 2, std::floor(cy) + .5f);
    nvgStrokeColor(vg, rgb(30, 42, 34)); nvgStroke(vg);

    // stereo meter
    const Rect& M = L.meter;
    const float mw = (M.w - 2) / 2;
    for (int c = 0; c < 2; ++c) {
        const float mx = M.x + c * (mw + 2);
        nvgBeginPath(vg); nvgRect(vg, mx, top, mw, bot - top); nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
        const float v = shownPeak_[i][c];
        if (v > 0.001f) {
            const float yy = bot - v * (bot - top);
            nvgSave(vg);
            nvgIntersectScissor(vg, mx, yy, mw, bot - yy);
            // green .. yellow (0 dB) .. red (+6 dB)
            const float y0 = bot - GainToFader(1.f) * (bot - top);
            nvgBeginPath(vg); nvgRect(vg, mx, top, mw, bot - top);
            nvgFillPaint(vg, nvgLinearGradient(vg, 0, bot, 0, y0, rgb(40, 170, 30), rgb(200, 230, 60)));
            nvgFill(vg);
            nvgBeginPath(vg); nvgRect(vg, mx, top, mw, y0 - top);
            nvgFillPaint(vg, nvgLinearGradient(vg, 0, y0, 0, top, rgb(240, 200, 60), rgb(255, 60, 40)));
            nvgFill(vg);
            nvgRestore(vg);
        }
        // segment lines
        nvgBeginPath(vg);
        for (float yy = bot - 3; yy > top; yy -= 3) { nvgMoveTo(vg, mx, std::floor(yy) + .5f); nvgLineTo(vg, mx + mw, std::floor(yy) + .5f); }
        nvgStrokeColor(vg, rgb(10, 12, 13, 150)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }

    // readout
    const Rect& R = L.readout;
    nvgBeginPath(vg); nvgRect(vg, R.x, R.y, R.w, R.h); nvgFillColor(vg, screen()); nvgFill(vg);
    nvgStrokeColor(vg, rgb(0, 0, 0)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    const float db = GainToDb(s.gain.load());
    if (db < -90) std::snprintf(buf, sizeof buf, "-inf");
    else std::snprintf(buf, sizeof buf, "%+.1f", std::fabs(db) < .05f ? 0.f : db);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
    const int chain = master ? kMasterFx : busStrip ? kBusFx + (i - kBus0) : i;
    nvgFillColor(vg, IsAutomated("vol:" + AutoChainToken(chain)) ? rgb(92, 255, 60) : points()); // automated volume: green
    nvgText(vg, R.x + R.w / 2, R.y + R.h / 2 + .5f, buf, nullptr);
}

/* ------------------------------------------------------------ input */

void MixerView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        if (button == 2) { // middle click on a channel's name: its Instrument window
            const Rml::Vector2f p = LocalMouse(e);
            const int i = hitStrip(p);
            if (i >= 0 && i < kChannels && layout(i).head.hit(p)) {
                State().selectChannel(i);
                State().openInstrument = true;
                MarkDirty();
            }
            break;
        }
        if (button == 1) { // right-click a fader / pan knob: automate it
            const Rml::Vector2f p = LocalMouse(e);
            const int i = hitStrip(p);
            if (i < 0) break;
            const StripLayout L = layout(i);
            const int chain = i == kMaster ? kMasterFx : isBus(i) ? kBusFx + (i - kBus0) : i;
            std::string target;
            if (L.fader.hit(p) || L.meter.hit(p)) target = "vol:" + AutoChainToken(chain);
            else if (i != kMaster && L.knob.hit(p)) target = "pan:" + AutoChainToken(chain);
            if (!target.empty() && AddAutomationLane(target)) { State().openAutomation = true; State().notify("AUTOMATION: " + DescribeAutoTarget(target).label); }
            break;
        }
        if (button != 0) break;
        const Rml::Vector2f p = LocalMouse(e);
        const int i = hitStrip(p);
        if (i < 0) break;
        const StripLayout L = layout(i);
        Strip& s = strip(i);
        if (L.head.hit(p) || L.readout.hit(p)) { // master strip = "channel 00" (effects go to the master bus)
            if (i == kMaster) State().selectMaster();
            else if (isBus(i)) State().selectBus(i - kBus0);
            else State().selectChannel(i);
        }
        const int sb = sendAt(L, p);
        if (L.sendArea.hit(p) && Audio().Buses() == 0) State().notify("NO SEND BUS: MIXER MENU > CREATE SEND BUS");
        else if (L.pre.w > 0 && L.pre.hit(p)) { // pre / post-fader sends
            s.pre = !s.pre.load();
            State().notify(s.pre.load() ? "SENDS: PRE FADER (MUTE KEEPS THEM)" : "SENDS: POST FADER");
            State().touch();
        }
        else if (sb >= 0) { // the level of the send to bus sb: jump there, then drag
            mode_ = Mode::Send; dragStrip_ = i; dragSend_ = sb;
            s.send[sb] = std::clamp((p.x - L.send[sb].x) / L.send[sb].w, 0.f, 1.f);
        }
        else if (L.mute.hit(p)) s.mute = !s.mute.load();
        else if (L.solo.hit(p)) s.solo = !s.solo.load();
        else if (L.knob.hit(p)) { mode_ = Mode::Knob; dragStrip_ = i; dragY0_ = p.y; dragV0_ = i == kMaster ? Audio().masterPitch.load() / 12.f : s.pan.load(); }
        else if (L.fader.hit(p) || L.meter.hit(p)) {
            mode_ = Mode::Fader; dragStrip_ = i; dragY0_ = p.y;
            const float fp = GainToFader(s.gain.load());
            const float top = L.fader.y + 6, bot = L.fader.y + L.fader.h - 6;
            const float capY = bot - fp * (bot - top);
            if (std::fabs(p.y - capY) > 8) s.gain = FaderToGain(faderPosAt(L, p.y)); // jump, then drag
            dragV0_ = GainToFader(s.gain.load());
        }
        MarkDirty();
        break;
    }
    case Rml::EventId::Drag: {
        if (mode_ == Mode::None || dragStrip_ < 0) break;
        const Rml::Vector2f p = LocalMouse(e);
        Strip& s = strip(dragStrip_);
        const bool fine = e.GetParameter<int>("shift_key", 0) != 0;
        const float dy = (dragY0_ - p.y) * (fine ? .2f : 1.f);
        if (mode_ == Mode::Send) {
            const StripLayout L = layout(dragStrip_);
            if (dragSend_ >= 0 && dragSend_ < Audio().Buses())
                s.send[dragSend_] = std::clamp((p.x - L.send[dragSend_].x) / L.send[dragSend_].w, 0.f, 1.f);
        } else if (mode_ == Mode::Knob && dragStrip_ == kMaster) { // the master Pitch: whole cents
            Audio().masterPitch = std::round(std::clamp(dragV0_ + dy / 80.f, -1.f, 1.f) * 1200.f) / 100.f;
            State().touch();
        } else if (mode_ == Mode::Knob) s.pan = std::clamp(dragV0_ + dy / 80.f, -1.f, 1.f);
        else {
            const StripLayout L = layout(dragStrip_);
            s.gain = FaderToGain(std::clamp(dragV0_ + dy / (L.fader.h - 12), 0.f, 1.f));
        }
        break;
    }
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        mode_ = Mode::None;
        dragStrip_ = dragSend_ = -1;
        break;
    case Rml::EventId::Dblclick: {
        const Rml::Vector2f p = LocalMouse(e);
        const int i = hitStrip(p);
        if (i < 0) break;
        const StripLayout L = layout(i);
        if (L.head.hit(p)) { // the strip's effects (the Effects window follows the selection)
            if (i == kMaster) State().selectMaster();
            else if (isBus(i)) State().selectBus(i - kBus0);
            else State().selectChannel(i);
            State().openEffects = true;
        } else if (const int sb = sendAt(L, p); sb >= 0) strip(i).send[sb] = 0.f;
        else if (i == kMaster && L.knob.hit(p)) { Audio().masterPitch = 0.f; State().touch(); }
        else if (L.knob.hit(p)) strip(i).pan = 0.f;
        else if (L.fader.hit(p) || L.meter.hit(p) || L.readout.hit(p)) strip(i).gain = 1.f;
        break;
    }
    case Rml::EventId::Mousescroll: {
        const Rml::Vector2f p = LocalMouse(e);
        const float d = e.GetParameter<float>("wheel_delta_y", 0.f);
        const int i = hitStrip(p);
        if (i >= 0) {
            const StripLayout L = layout(i);
            Strip& s = strip(i);
            if (const int sb = sendAt(L, p); sb >= 0) s.send[sb] = std::clamp(s.send[sb].load() - d * .02f, 0.f, 1.f);
            else if (i == kMaster && L.knob.hit(p)) { // the master Pitch: a semitone a notch
                Audio().masterPitch = std::clamp(std::round(Audio().masterPitch.load() - d), -12.f, 12.f);
                State().touch();
            }
            else if (i != kMaster && L.knob.hit(p)) s.pan = std::clamp(s.pan.load() - d * .05f, -1.f, 1.f);
            else if (L.fader.hit(p) || L.meter.hit(p)) s.gain = FaderToGain(std::clamp(GainToFader(s.gain.load()) - d * .02f, 0.f, 1.f));
            else { scrollX_ += d * 40; clampScroll(); MarkDirty(); }
        } else { scrollX_ += d * 40; clampScroll(); MarkDirty(); }
        e.StopPropagation();
        break;
    }
    default: break;
    }
}

} // namespace daw
