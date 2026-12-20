#include "ui/DexedView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace daw {
using namespace theme;

int DexedView::op = 0;
int DexedView::clickedOp = -1;

namespace {
// The 32 algorithms as msfa (Dexed's engine, vendor/dexed-master/source/msfa/fm_core.cc) runs them:
// per operator in processing order (OP6 first): bits 0-1 the output bus (0 = the output), bit 2 add
// to it, bits 4-5 the input bus, bit 6 feedback in, bit 7 feedback out.
constexpr int kAlgFlags[32][6] = {
    {0xc1, 0x11, 0x11, 0x14, 0x01, 0x14}, {0x01, 0x11, 0x11, 0x14, 0xc1, 0x14}, {0xc1, 0x11, 0x14, 0x01, 0x11, 0x14},
    {0xc1, 0x11, 0x94, 0x01, 0x11, 0x14}, {0xc1, 0x14, 0x01, 0x14, 0x01, 0x14}, {0xc1, 0x94, 0x01, 0x14, 0x01, 0x14},
    {0xc1, 0x11, 0x05, 0x14, 0x01, 0x14}, {0x01, 0x11, 0xc5, 0x14, 0x01, 0x14}, {0x01, 0x11, 0x05, 0x14, 0xc1, 0x14},
    {0x01, 0x05, 0x14, 0xc1, 0x11, 0x14}, {0xc1, 0x05, 0x14, 0x01, 0x11, 0x14}, {0x01, 0x05, 0x05, 0x14, 0xc1, 0x14},
    {0xc1, 0x05, 0x05, 0x14, 0x01, 0x14}, {0xc1, 0x05, 0x11, 0x14, 0x01, 0x14}, {0x01, 0x05, 0x11, 0x14, 0xc1, 0x14},
    {0xc1, 0x11, 0x02, 0x25, 0x05, 0x14}, {0x01, 0x11, 0x02, 0x25, 0xc5, 0x14}, {0x01, 0x11, 0x11, 0xc5, 0x05, 0x14},
    {0xc1, 0x14, 0x14, 0x01, 0x11, 0x14}, {0x01, 0x05, 0x14, 0xc1, 0x14, 0x14}, {0x01, 0x14, 0x14, 0xc1, 0x14, 0x14},
    {0xc1, 0x14, 0x14, 0x14, 0x01, 0x14}, {0xc1, 0x14, 0x14, 0x01, 0x14, 0x04}, {0xc1, 0x14, 0x14, 0x14, 0x04, 0x04},
    {0xc1, 0x14, 0x14, 0x04, 0x04, 0x04}, {0xc1, 0x05, 0x14, 0x01, 0x14, 0x04}, {0x01, 0x05, 0x14, 0xc1, 0x14, 0x04},
    {0x04, 0xc1, 0x11, 0x14, 0x01, 0x14}, {0xc1, 0x14, 0x01, 0x14, 0x04, 0x04}, {0x04, 0xc1, 0x11, 0x14, 0x04, 0x04},
    {0xc1, 0x14, 0x04, 0x04, 0x04, 0x04}, {0xc4, 0x04, 0x04, 0x04, 0x04, 0x04},
};

NVGcolor carrierCol() { return rgb(92, 150, 70); }
NVGcolor modCol() { return rgb(60, 104, 140); }
NVGcolor lineCol() { return rgb(143, 208, 255); }

// seconds an envelope stage takes over the full range at DX7 rate r (0 slow .. 99 instant), roughly
float stageSeconds(int r) { return 40.f * std::exp(-.1f * float(std::clamp(r, 0, 99))); }
} // namespace

Dx7Algo Dx7Algorithm(int n)
{
    Dx7Algo a;
    const int* f = kAlgFlags[std::clamp(n, 0, 31)];
    int bus[3] = {}; // the operators summed on bus 1 / 2 now (bit k = OP k+1)
    for (int i = 0; i < 6; ++i) {
        const int o = 5 - i; // processing order: OP6 .. OP1
        const int in = (f[i] >> 4) & 3, out = f[i] & 3;
        const bool add = f[i] & 4;
        if (in) a.mod[o] = bus[in];
        if (out == 0) a.carriers |= 1 << o;
        else bus[out] = (add ? bus[out] : 0) | (1 << o);
        if (f[i] & 0x40) a.fbTo = o;
        if (f[i] & 0x80) a.fbFrom = o; // the last one (algorithms 4 and 6: a loop over 3 / 2 operators)
    }
    return a;
}

std::string DexedView::mode() const { return GetAttribute<Rml::String>("mode", "algo"); }

void DexedView::Tick(double)
{
    const int ch = State().channel;
    std::string s = mode() + std::to_string(ch) + "|" + std::to_string(op) + "|" + std::to_string(ContentSize().x) + "x" + std::to_string(ContentSize().y);
    if (Audio().IsDexed(ch)) s.append(reinterpret_cast<const char*>(Audio().dexed[ch].voice.data()), 156);
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

void DexedView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    const int ch = State().channel;
    if (!Audio().IsDexed(ch)) return;
    const auto& v = Audio().dexed[ch].voice;
    const std::string m = mode();
    if (m == "env") { const int b = (5 - op) * 21; drawEnv(vg, w, h, &v[size_t(b)], &v[size_t(b + 4)], false); }
    else if (m == "pitch") drawEnv(vg, w, h, &v[126], &v[130], true);
    else drawAlgo(vg, w, h);
}

void DexedView::drawAlgo(NVGcontext* vg, float w, float h)
{
    const auto& v = Audio().dexed[State().channel].voice;
    const int alg = std::clamp<int>(v[134], 0, 31);
    const Dx7Algo a = Dx7Algorithm(alg);
    // levels: the carriers at 0, a modulator one above the highest operator it modulates
    int level[6] = {};
    for (int pass = 0; pass < 6; ++pass)
        for (int t = 0; t < 6; ++t)
            for (int mo = 0; mo < 6; ++mo)
                if (a.mod[t] & (1 << mo)) level[mo] = std::max(level[mo], level[t] + 1);
    int top = 0;
    for (int k = 0; k < 6; ++k) top = std::max(top, level[k]);
    // columns: the carriers side by side, each modulator over the middle of what it modulates
    float x[6] = {};
    for (int L = 0; L <= top; ++L) {
        std::vector<std::pair<float, int>> row;
        for (int k = 0; k < 6; ++k) {
            if (level[k] != L) continue;
            float want = 0;
            if (L == 0) want = float(row.size());
            else {
                int n = 0;
                for (int t = 0; t < 6; ++t)
                    if (a.mod[t] & (1 << k) && level[t] < L) { want += x[t]; ++n; }
                want = n ? want / float(n) : 0;
            }
            row.push_back({want, k});
        }
        std::stable_sort(row.begin(), row.end(), [](const auto& p, const auto& q) { return p.first < q.first; });
        float prev = -1e9f, sumWant = 0, sumGot = 0;
        for (auto& [want, k] : row) { x[k] = std::max(want, prev + 1); prev = x[k]; sumWant += want; sumGot += x[k]; }
        if (L > 0 && !row.empty()) for (auto& r : row) x[r.second] -= (sumGot - sumWant) / float(row.size());
    }
    float lo = 1e9f, hi = -1e9f;
    for (float c : x) { lo = std::min(lo, c); hi = std::max(hi, c); }
    const int cols = int(std::lround(hi - lo)) + 1, rows = top + 1;
    const float outH = 16, pad = 8;
    const float cw = (w - 2 * pad) / float(cols + 1), rh = (h - outH - pad) / float(rows);
    boxW_ = std::min(46.f, cw * .62f);
    boxH_ = std::min(30.f, rh * .58f);
    const float cx0 = w / 2 - (hi - lo) * cw / 2;
    for (int k = 0; k < 6; ++k) {
        boxX_[k] = cx0 + (x[k] - lo) * cw - boxW_ / 2;
        boxY_[k] = h - outH - rh * float(level[k] + 1) + (rh - boxH_) / 2;
    }
    const int ops = v[155];
    auto on = [&](int k) { return (ops & (1 << (5 - k))) != 0; };
    // the output line under the carriers
    const float outY = h - outH / 2 - 2;
    float cl = 1e9f, cr = -1e9f;
    for (int k = 0; k < 6; ++k)
        if (a.carriers & (1 << k)) { cl = std::min(cl, boxX_[k] + boxW_ / 2); cr = std::max(cr, boxX_[k] + boxW_ / 2); }
    nvgStrokeWidth(vg, 1.5f);
    nvgBeginPath(vg); nvgMoveTo(vg, cl, outY); nvgLineTo(vg, cr, outY); nvgStrokeColor(vg, points()); nvgStroke(vg);
    for (int k = 0; k < 6; ++k) {
        if (!(a.carriers & (1 << k))) continue;
        nvgBeginPath(vg); nvgMoveTo(vg, boxX_[k] + boxW_ / 2, boxY_[k] + boxH_); nvgLineTo(vg, boxX_[k] + boxW_ / 2, outY);
        nvgStrokeColor(vg, on(k) ? points() : rgb(70, 84, 76)); nvgStroke(vg);
    }
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, text3()); nvgText(vg, cr + 6, outY, "OUT", nullptr);
    // modulation lines: from a modulator's bottom to the top of what it modulates
    for (int t = 0; t < 6; ++t)
        for (int mo = 0; mo < 6; ++mo) {
            if (!(a.mod[t] & (1 << mo))) continue;
            const float x0 = boxX_[mo] + boxW_ / 2, y0 = boxY_[mo] + boxH_, x1 = boxX_[t] + boxW_ / 2, y1 = boxY_[t];
            nvgBeginPath(vg); nvgMoveTo(vg, x0, y0);
            if (std::fabs(x0 - x1) < 1) nvgLineTo(vg, x1, y1);
            else { const float ym = y1 - std::min(8.f, (y1 - y0) / 2); nvgLineTo(vg, x0, ym); nvgLineTo(vg, x1, ym); nvgLineTo(vg, x1, y1); }
            nvgStrokeColor(vg, on(mo) ? lineCol() : rgb(60, 74, 84)); nvgStroke(vg);
        }
    // feedback: out of fbFrom's right side, up and over into fbTo's top
    if (a.fbFrom >= 0 && a.fbTo >= 0) {
        const float xr = std::max(boxX_[a.fbFrom], boxX_[a.fbTo]) + boxW_ + 7;
        const float y0 = boxY_[a.fbFrom] + boxH_ / 2, yt = boxY_[a.fbTo] - 5, xt = boxX_[a.fbTo] + boxW_ * .75f;
        nvgBeginPath(vg); nvgMoveTo(vg, boxX_[a.fbFrom] + boxW_, y0); nvgLineTo(vg, xr, y0); nvgLineTo(vg, xr, yt); nvgLineTo(vg, xt, yt); nvgLineTo(vg, xt, boxY_[a.fbTo]);
        nvgStrokeColor(vg, rgb(226, 196, 110)); nvgStroke(vg);
        char fb[8];
        std::snprintf(fb, sizeof fb, "FB %d", int(v[135]));
        nvgFillColor(vg, rgb(226, 196, 110)); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BOTTOM); nvgText(vg, xr + 3, yt + 4, fb, nullptr);
    }
    // the operator boxes: number, output level as a bar along the bottom
    for (int k = 0; k < 6; ++k) {
        const float bx = boxX_[k], by = boxY_[k];
        const bool carrier = a.carriers & (1 << k);
        NVGcolor c = carrier ? carrierCol() : modCol();
        if (!on(k)) c = rgb(44, 52, 56);
        nvgBeginPath(vg); nvgRoundedRect(vg, bx, by, boxW_, boxH_, 3);
        nvgFillPaint(vg, nvgLinearGradient(vg, 0, by, 0, by + boxH_, nvgLerpRGBA(c, rgb(255, 255, 255), .18f), nvgLerpRGBA(c, rgb(0, 0, 0), .35f)));
        nvgFill(vg);
        nvgStrokeWidth(vg, k == op ? 2.f : 1.f);
        nvgStrokeColor(vg, k == op ? led() : rgb(10, 12, 14)); nvgStroke(vg);
        const float lvl = std::clamp(v[size_t((5 - k) * 21 + 16)] / 99.f, 0.f, 1.f);
        nvgBeginPath(vg); nvgRect(vg, bx + 3, by + boxH_ - 5, (boxW_ - 6) * lvl, 2);
        nvgFillColor(vg, on(k) ? rgb(255, 255, 255, 170) : rgb(120, 130, 136, 120)); nvgFill(vg);
        char n[4];
        std::snprintf(n, sizeof n, "%d", k + 1);
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, std::min(14.f, boxH_ * .55f)); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        nvgFillColor(vg, on(k) ? text() : text3()); nvgText(vg, bx + boxW_ / 2, by + boxH_ / 2 - 1, n, nullptr);
    }
    char t[16];
    std::snprintf(t, sizeof t, "ALGORITHM %d", alg + 1);
    nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP); nvgFillColor(vg, text3()); nvgText(vg, 5, 4, t, nullptr);
}

void DexedView::drawEnv(NVGcontext* vg, float w, float h, const uint8_t* r, const uint8_t* l, bool pitch)
{
    const float pad = 6, top = 14, bot = h - 6;
    for (int k = 1; k < 4; ++k) { // 25 / 50 / 75 % lines
        const float y = bot - (bot - top) * float(k) / 4.f;
        nvgBeginPath(vg); nvgMoveTo(vg, 0, y); nvgLineTo(vg, w, y); nvgStrokeColor(vg, k == 2 && pitch ? rgb(60, 80, 66) : rgb(36, 47, 41)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    // stage lengths (from the level each starts at), drawn on a square-root time scale
    const float L[5] = {float(l[3]), float(l[0]), float(l[1]), float(l[2]), float(l[3])}; // start, after R1, R2, R3, release
    float seg[4];
    for (int k = 0; k < 4; ++k) seg[k] = std::sqrt(stageSeconds(r[k]) * (std::fabs(L[k + 1] - L[k]) / 99.f + .02f));
    const float sustain = (seg[0] + seg[1] + seg[2] + seg[3]) * .35f + .05f;
    const float total = seg[0] + seg[1] + seg[2] + sustain + seg[3];
    const float sx = (w - 2 * pad) / std::max(total, 1e-4f);
    auto yOf = [&](float lv) { return bot - (bot - top) * lv / 99.f; };
    float px[6], py[6];
    float xx = pad;
    px[0] = xx; py[0] = yOf(L[0]);
    for (int k = 0; k < 3; ++k) { xx += seg[k] * sx; px[k + 1] = xx; py[k + 1] = yOf(L[k + 1]); }
    xx += sustain * sx; px[4] = xx; py[4] = py[3];
    xx += seg[3] * sx; px[5] = xx; py[5] = yOf(L[4]);
    // the fill and the line
    nvgBeginPath(vg); nvgMoveTo(vg, px[0], pitch ? yOf(49.5f) : bot);
    for (int k = 0; k < 6; ++k) nvgLineTo(vg, px[k], py[k]);
    nvgLineTo(vg, px[5], pitch ? yOf(49.5f) : bot); nvgClosePath(vg);
    nvgFillPaint(vg, nvgLinearGradient(vg, 0, top, 0, bot, rgb(143, 208, 255, 110), rgb(60, 110, 150, 30))); nvgFill(vg);
    nvgBeginPath(vg); nvgMoveTo(vg, px[0], py[0]);
    for (int k = 1; k < 6; ++k) nvgLineTo(vg, px[k], py[k]);
    nvgStrokeColor(vg, lineCol()); nvgStrokeWidth(vg, 1.5f); nvgStroke(vg);
    // key off: the sustain's end
    nvgBeginPath(vg); nvgMoveTo(vg, px[4], top); nvgLineTo(vg, px[4], bot); nvgStrokeColor(vg, rgb(226, 196, 110, 120)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9);
    for (int k = 1; k < 6; ++k) { ledDot(vg, px[k], py[k], 2.5f, true); }
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP); nvgFillColor(vg, text3());
    char t[40];
    if (pitch) std::snprintf(t, sizeof t, "PITCH ENVELOPE");
    else std::snprintf(t, sizeof t, "OPERATOR %d ENVELOPE", op + 1);
    nvgText(vg, 5, 3, t, nullptr);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP); nvgText(vg, px[4], 3, "KEY OFF", nullptr);
}

void DexedView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    if (e.GetId() != Rml::EventId::Click || mode() != "algo" || !Audio().IsDexed(State().channel)) return;
    const Rml::Vector2f m = LocalMouse(e);
    for (int k = 0; k < 6; ++k)
        if (m.x >= boxX_[k] && m.x <= boxX_[k] + boxW_ && m.y >= boxY_[k] && m.y <= boxY_[k] + boxH_) {
            op = k;
            clickedOp = k;
            MarkDirty();
            return;
        }
}

} // namespace daw
