#include "ui/PlaylistView.h"
#include "AppState.h"
#include "Automation.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

/* ------------------------------------------------------------ geometry */

PlaylistView::Layout PlaylistView::layout() const
{
    const Rml::Vector2f s = ContentSize();
    const float lw = std::max(0.f, s.x - kHeadW - kScrollW), lh = std::max(0.f, s.y - kRulerH - kScrollW);
    return {{kHeadW, 0, lw, kRulerH},
            {0, kRulerH, kHeadW, lh},
            {kHeadW, kRulerH, lw, lh},
            {kHeadW + lw, kRulerH, kScrollW, lh},
            {kHeadW, kRulerH + lh, lw, kScrollW}};
}

float PlaylistView::contentW() const
{
    const double bars = std::max(32.0, State().song.endBeat() / 4 + 16);
    return float(bars * 4 * ppb_);
}

float PlaylistView::contentH() const
{
    const AppState& st = State();
    float h = autoTop();
    if (st.autoNested) h += kAutoHeadH + (st.autoCollapsed ? 0 : float(st.song.automation.size()) * kLaneH);
    return h;
}

int PlaylistView::autoRowAt(float y) const
{
    const AppState& st = State();
    if (!st.autoNested || y < autoTop()) return -1;
    if (y < autoTop() + kAutoHeadH) return -2;
    if (st.autoCollapsed) return -1;
    const int i = int((y - autoTop() - kAutoHeadH) / kLaneH);
    return i < int(st.song.automation.size()) ? i : -1;
}

void PlaylistView::clampScroll()
{
    const Layout L = layout();
    scrollX_ = std::clamp(scrollX_, 0.f, std::max(0.f, contentW() - L.lanes.w));
    scrollY_ = std::clamp(scrollY_, 0.f, std::max(0.f, contentH() - L.lanes.h));
}

double PlaylistView::beatAt(float x) const { return std::max(0.0, double(x - kHeadW + scrollX_) / ppb_); }

int PlaylistView::trackAt(float y) const
{
    const int n = int(State().song.tracks.size());
    return std::clamp(int(std::floor((y - kRulerH + scrollY_) / kTrackH)), 0, n - 1);
}

int PlaylistView::clipAt(Rml::Vector2f p) const
{
    const auto& clips = State().song.clips;
    const double b = beatAt(p.x);
    const int t = int(std::floor((p.y - kRulerH + scrollY_) / kTrackH));
    for (auto it = clips.rbegin(); it != clips.rend(); ++it)
        if (it->track == t && b >= it->start && b < it->start + it->length) return it->id;
    return 0;
}

double PlaylistView::snapped(double beat, bool floor) const
{
    const double s = State().snap;
    if (s <= 0) return beat;
    return (floor ? std::floor(beat / s + 1e-9) : std::round(beat / s)) * s;
}

bool PlaylistView::CellAt(float windowX, float windowY, int& track, double& beat)
{
    const Rml::Vector2f p = LocalPoint(windowX, windowY);
    const Layout L = layout();
    if (!L.lanes.hit(p)) return false;
    track = trackAt(p.y);
    beat = snapped(beatAt(p.x), true);
    return true;
}

void PlaylistView::Zoom(float factor, float anchorX)
{
    const Layout L = layout();
    const float ax = anchorX < 0 ? L.lanes.w / 2 : anchorX - kHeadW;
    const float beat = (scrollX_ + ax) / ppb_;
    ppb_ = std::clamp(ppb_ * factor, 4.f, 96.f);
    scrollX_ = beat * ppb_ - ax;
    clampScroll();
    MarkDirty();
}

/* ------------------------------------------------------------ drawing */

void PlaylistView::Tick(double)
{
    const AppState& st = State();
    const double pos = Audio().Position();
    const std::string asig = std::to_string(st.autoNested) + std::to_string(st.autoCollapsed) + "|" + std::to_string(st.autoLane);
    if (asig != autoSig_) { autoSig_ = asig; clampScroll(); MarkDirty(); }
    if (pos != lastPos_ || st.songRevision != lastRev_) {
        // follow the playhead while playing (song mode)
        if (Audio().Playing() && st.songMode) {
            const Layout L = layout();
            const float x = float(pos * ppb_);
            if (x > scrollX_ + L.lanes.w - 30 || x < scrollX_) { scrollX_ = x - 40; clampScroll(); }
        }
        lastPos_ = pos;
        lastRev_ = st.songRevision;
        MarkDirty();
    }
}

void PlaylistView::Draw(NVGcontext* vg, float w, float h)
{
    clampScroll();
    const Layout L = layout();

    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, metalLo()); nvgFill(vg);

    // corner
    metalPanel(vg, 0, 0, kHeadW - 2, kRulerH - 2);
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 8.5f); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, text3()); nvgText(vg, 8, kRulerH / 2 - 1, "TRACKS", nullptr);

    drawRuler(vg, L.ruler);
    drawHeads(vg, L.heads);
    if (State().autoNested) drawAutomationHeads(vg, L.heads);
    drawLanes(vg, L.lanes);
    drawScrollbars(vg, L);
}

void PlaylistView::drawRuler(NVGcontext* vg, const Rect& r)
{
    const AppState& st = State();
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    nvgBeginPath(vg); nvgRect(vg, r.x, r.y, r.w, r.h); nvgFillColor(vg, screen()); nvgFill(vg);

    const float bar = 4 * ppb_;
    const int every = bar < 24 ? 4 : bar < 44 ? 2 : 1;
    const int first = int(scrollX_ / bar), last = int((scrollX_ + r.w) / bar) + 1;
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
    char buf[16];
    for (int i = first; i <= last; ++i) {
        const float x = std::floor(r.x + i * bar - scrollX_) + .5f;
        const bool major = i % every == 0;
        nvgBeginPath(vg); nvgMoveTo(vg, x, major ? r.y : r.y + r.h * .6f); nvgLineTo(vg, x, r.y + r.h);
        nvgStrokeColor(vg, major ? gridBar() : grid()); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        if (major) { std::snprintf(buf, sizeof buf, "%d", i + 1); nvgFillColor(vg, text2()); nvgText(vg, x + 3, r.y + 3, buf, nullptr); }
    }
    // song loop region: a shaded band with a handle at each end (dim while automatic)
    const float startX = r.x + float(st.song.LoopStart() * ppb_) - scrollX_, endX = r.x + float(st.song.LoopEnd() * ppb_) - scrollX_;
    const bool set = st.song.loopStart >= 0 || st.song.loopEnd > 0;
    nvgBeginPath(vg); nvgRect(vg, startX, r.y, endX - startX, r.h);
    nvgFillColor(vg, rgb(183, 222, 167, set ? 34 : 14)); nvgFill(vg);
    nvgBeginPath(vg); nvgRect(vg, startX, r.y, endX - startX, 4);
    nvgFillColor(vg, rgb(183, 222, 167, 90)); nvgFill(vg);
    nvgBeginPath(vg); nvgRect(vg, startX, r.y + 4, endX - startX, 1); nvgFillColor(vg, points()); nvgFill(vg);
    const NVGcolor hc = set ? points() : rgb(183, 222, 167, 120);
    const float hy = r.y + r.h - 9;
    nvgBeginPath(vg); // start: [  end: ]
    nvgMoveTo(vg, startX, hy); nvgLineTo(vg, startX + 6, hy + 4.5f); nvgLineTo(vg, startX, hy + 9); nvgClosePath(vg);
    nvgMoveTo(vg, endX, hy); nvgLineTo(vg, endX - 6, hy + 4.5f); nvgLineTo(vg, endX, hy + 9); nvgClosePath(vg);
    nvgFillColor(vg, hc); nvgFill(vg);
    for (float x : {std::floor(startX) + .5f, std::floor(endX) + .5f}) {
        nvgBeginPath(vg); nvgMoveTo(vg, x, r.y); nvgLineTo(vg, x, r.y + r.h); nvgStrokeColor(vg, hc); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }

    // playhead marker
    const float px = r.x + float((st.songMode ? Audio().Position() : -1.0) * ppb_) - scrollX_;
    nvgBeginPath(vg); nvgMoveTo(vg, px - 5, r.y); nvgLineTo(vg, px + 5, r.y); nvgLineTo(vg, px, r.y + 8); nvgClosePath(vg);
    nvgFillColor(vg, led()); nvgFill(vg);
    nvgRestore(vg);
}

void PlaylistView::drawHeads(NVGcontext* vg, const Rect& r)
{
    const auto& tracks = State().song.tracks;
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    for (size_t i = 0; i < tracks.size(); ++i) {
        const Track& t = tracks[i];
        const float y = r.y + i * kTrackH - scrollY_;
        if (y + kTrackH < r.y || y > r.y + r.h) continue;
        metalPanel(vg, r.x, y, r.w - 2, kTrackH - 1);
        nvgBeginPath(vg); nvgRect(vg, r.x + 1, y + 1, 5, kTrackH - 3); nvgFillColor(vg, col(t.color)); nvgFill(vg);
        for (int g = 0; g < 4; ++g) { // grip
            nvgBeginPath(vg); nvgRect(vg, r.x + 11, y + kTrackH / 2 - 5 + g * 3, 6, 1);
            nvgFillColor(vg, rgb(255, 255, 255, 64)); nvgFill(vg);
        }
        nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 11); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        shadowText(vg, r.x + 23, y + kTrackH / 2, t.name.c_str(), text());
        ledDot(vg, r.x + r.w - 14, y + kTrackH / 2, 4.5f, !t.muted);
    }
    nvgRestore(vg);
}


const PlaylistView::Peaks& PlaylistView::peaks(const std::shared_ptr<const SampleData>& s)
{
    auto it = peaks_.find(s.get());
    if (it != peaks_.end() && it->second.sample == s) return it->second;
    if (peaks_.size() > 32) peaks_.clear(); // samples come and go: start over now and then
    Peaks& pk = peaks_[s.get()];
    pk.sample = s;
    const size_t blocks = (s->frames + 255) / 256, chs = size_t(s->channels);
    pk.lo.assign(blocks, 0.f);
    pk.hi.assign(blocks, 0.f);
    for (size_t b = 0; b < blocks; ++b) {
        float mn = 0, mx = 0;
        for (size_t f = b * 256; f < std::min(s->frames, b * 256 + 256); ++f)
            for (size_t c = 0; c < chs; ++c) { const float v = s->data[f * chs + c]; mn = std::min(mn, v); mx = std::max(mx, v); }
        pk.lo[b] = mn;
        pk.hi[b] = mx;
    }
    return pk;
}

// The sample of an audio clip (Audio Clip channel) as it plays: trimmed, reversed, faded,
// looping with the pattern when the clip is longer.
void PlaylistView::drawWave(NVGcontext* vg, const Clip& c, const Pattern& p, float x, float y, float w, float h)
{
    (void)c;
    Engine& eng = Audio();
    auto s = eng.ChannelSample(p.channel);
    if (!s || s->frames < 2 || p.length <= 0) return;
    const Peaks& pk = peaks(s);
    const SamplerParams& sp = eng.sampler[p.channel];
    const double a = std::min(sp.start.load(), sp.end.load()) * double(s->frames - 1), b = std::max(sp.start.load(), sp.end.load()) * double(s->frames - 1);
    const bool rev = sp.reverse.load();
    const double secPerBeat = 60.0 / std::max(1.0, State().song.bpm), len = (b - a) / s->rate; // played seconds
    const float fi = sp.attack.load(), fo = sp.fadeOut.load();
    const float mid = y + h / 2, amp = h / 2 - 1;
    const int cols = int(std::min(w, 4000.f));
    if (cols < 1) return;
    std::vector<float> top(size_t(cols) + 1), bot(size_t(cols) + 1);
    for (int i = 0; i <= cols; ++i) {
        const double t0 = std::fmod(double(i) / ppb_, p.length) * secPerBeat, t1 = t0 + secPerBeat / ppb_; // seconds into the sample
        float mn = 0, mx = 0;
        if (t0 < len) {
            const double f0 = rev ? b - t1 * s->rate : a + t0 * s->rate, f1 = rev ? b - t0 * s->rate : a + std::min(t1, len) * s->rate;
            const size_t k0 = size_t(std::max(0.0, std::min(f0, f1)) / 256), k1 = std::min(pk.lo.size() - 1, size_t(std::max(0.0, std::max(f0, f1)) / 256));
            for (size_t k = k0; k <= k1 && k < pk.lo.size(); ++k) { mn = std::min(mn, pk.lo[k]); mx = std::max(mx, pk.hi[k]); }
            float g = 1;
            if (fi > 0 && t0 < fi) g *= float(t0 / fi);
            if (fo > 0 && len - t0 < fo) g *= float(std::max(0.0, len - t0) / fo);
            mn *= g;
            mx *= g;
        }
        top[size_t(i)] = mid - std::clamp(mx, -1.f, 1.f) * amp;
        bot[size_t(i)] = mid - std::clamp(mn, -1.f, 1.f) * amp;
    }
    nvgBeginPath(vg);
    nvgMoveTo(vg, x, top[0]);
    for (int i = 1; i <= cols; ++i) nvgLineTo(vg, x + float(i), top[size_t(i)]);
    for (int i = cols; i >= 0; --i) nvgLineTo(vg, x + float(i), bot[size_t(i)] + .6f);
    nvgClosePath(vg);
    nvgFillColor(vg, rgb(232, 240, 250, 230));
    nvgFill(vg);
}

void PlaylistView::drawClip(NVGcontext* vg, const Clip& c, float x, float y, float w, float h)
{
    AppState& st = State();
    const Pattern* pat = st.song.findPattern(c.patternId);
    const Color base = pat ? pat->color : Color{143, 184, 216};
    const float headH = 13;

    nvgSave(vg);
    if (c.muted) nvgGlobalAlpha(vg, .45f);
    nvgBeginPath(vg); nvgRoundedRect(vg, x, y, w, h, 2);
    nvgFillPaint(vg, nvgLinearGradient(vg, x, y, x, y + h, col(base, 85), col(base, 34)));
    nvgFill(vg);

    nvgIntersectScissor(vg, x, y, w, h);
    nvgBeginPath(vg); nvgRect(vg, x, y, w, headH); nvgFillColor(vg, col(base)); nvgFill(vg);
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 9.5f); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, rgb(13, 20, 16));
    char label[96];
    const bool audio = pat && IsClipChannel(pat->channel);
    if (audio) { // an audio clip: an arrow and the sample's name
        const float ay = y + headH / 2;
        nvgBeginPath(vg); nvgMoveTo(vg, x + 4, ay); nvgLineTo(vg, x + 10, ay);
        nvgMoveTo(vg, x + 8, ay - 2.5f); nvgLineTo(vg, x + 10.5f, ay); nvgLineTo(vg, x + 8, ay + 2.5f);
        nvgMoveTo(vg, x + 11.5f, ay - 3); nvgLineTo(vg, x + 11.5f, ay + 3);
        nvgStrokeColor(vg, rgb(13, 20, 16)); nvgStrokeWidth(vg, 1.2f); nvgStroke(vg);
        std::snprintf(label, sizeof label, "%s", pat->name.c_str());
        nvgText(vg, x + 15, y + headH / 2 + .5f, label, nullptr);
    } else {
        std::snprintf(label, sizeof label, "%s  ·  CH %02d", pat ? pat->name.c_str() : "?", pat ? pat->channel + 1 : 0);
        nvgText(vg, x + 4, y + headH / 2 + .5f, label, nullptr);
    }

    const float by = y + headH, bh = h - headH;
    if (audio) drawWave(vg, c, *pat, x, by, w, bh);
    else if (pat && !pat->notes.empty()) {
        int lo = 127, hi = 0;
        for (const Note& n : pat->notes) { lo = std::min(lo, n.key); hi = std::max(hi, n.key); }
        const float span = float(std::max(hi - lo, 8)), mid = (hi + lo) / 2.f;
        nvgFillColor(vg, col(base));
        for (int m = 0; m * pat->length < c.length; ++m) {
            const float ox = x + float(m * pat->length * ppb_);
            if (m) { nvgBeginPath(vg); nvgRect(vg, std::floor(ox), by, 1, bh); nvgFillColor(vg, rgb(0, 0, 0, 100)); nvgFill(vg); nvgFillColor(vg, col(base)); }
            nvgBeginPath(vg);
            for (const Note& n : pat->notes) {
                if (n.start >= pat->length) continue;
                const float nx = ox + float(n.start * ppb_);
                if (nx >= x + w) continue;
                const float ny = by + bh / 2 - (n.key - mid) / span * (bh - 8);
                nvgRect(vg, nx, std::round(ny - 1), std::max(1.f, std::min(float(n.length * ppb_) - 1, x + w - nx)), 2);
            }
            nvgFill(vg);
        }
    }
    nvgRestore(vg);

    nvgBeginPath(vg); nvgRoundedRect(vg, x + .5f, y + .5f, w - 1, h - 1, 2);
    nvgStrokeColor(vg, c.id == selectedClip_ ? rgb(255, 255, 255) : rgb(0, 0, 0, 190)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
}

void PlaylistView::drawLanes(NVGcontext* vg, const Rect& r)
{
    AppState& st = State();
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    nvgBeginPath(vg); nvgRect(vg, r.x, r.y, r.w, r.h); nvgFillColor(vg, screen()); nvgFill(vg);

    const float bar = 4 * ppb_, ox = r.x - scrollX_, oy = r.y - scrollY_;
    // alternating 4-bar blocks
    for (int b = int(scrollX_ / (bar * 8)) * 8; b * bar < scrollX_ + r.w; b += 8) {
        nvgBeginPath(vg); nvgRect(vg, ox + b * bar, r.y, bar * 4, r.h); nvgFillColor(vg, rgb(183, 222, 167, 10)); nvgFill(vg);
    }
    // muted lanes
    for (size_t i = 0; i < st.song.tracks.size(); ++i)
        if (st.song.tracks[i].muted) { nvgBeginPath(vg); nvgRect(vg, r.x, oy + i * kTrackH, r.w, kTrackH); nvgFillColor(vg, rgb(0, 0, 0, 90)); nvgFill(vg); }
    // beat / bar lines
    if (ppb_ >= 6) {
        nvgBeginPath(vg);
        for (int b = int(scrollX_ / ppb_); b * ppb_ < scrollX_ + r.w; ++b)
            if (b % 4) nvgRect(vg, std::floor(ox + b * ppb_), r.y, 1, r.h);
        nvgFillColor(vg, grid()); nvgFill(vg);
    }
    nvgBeginPath(vg);
    for (int b = int(scrollX_ / bar); b * bar < scrollX_ + r.w; ++b) nvgRect(vg, std::floor(ox + b * bar), r.y, 1, r.h);
    nvgFillColor(vg, gridBar()); nvgFill(vg);
    // lane separators
    nvgBeginPath(vg);
    for (size_t i = 1; i <= st.song.tracks.size(); ++i) nvgRect(vg, r.x, oy + i * kTrackH - 1, r.w, 1);
    nvgFillColor(vg, rgb(10, 13, 14)); nvgFill(vg);

    for (const Clip& c : st.song.clips) {
        const float x = ox + float(c.start * ppb_), w = float(c.length * ppb_);
        const float y = oy + c.track * kTrackH + 1;
        if (x + w < r.x || x > r.x + r.w || y + kTrackH < r.y || y > r.y + r.h) continue;
        drawClip(vg, c, x, y, w, kTrackH - 3);
    }
    if (st.autoNested) drawAutomation(vg, r);

    // playhead
    const float px = std::floor(ox + float((st.songMode ? Audio().Position() : -1.0) * ppb_)) + .5f;
    nvgBeginPath(vg); nvgRect(vg, px - 2, r.y, 4, r.h); nvgFillColor(vg, rgb(92, 255, 60, 50)); nvgFill(vg);
    nvgBeginPath(vg); nvgMoveTo(vg, px, r.y); nvgLineTo(vg, px, r.y + r.h);
    nvgStrokeColor(vg, rgb(233, 255, 226)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    nvgRestore(vg);
}

void PlaylistView::drawAutomation(NVGcontext* vg, const Rect& r)
{
    AppState& st = State();
    const float ox = r.x - scrollX_, top = r.y - scrollY_ + autoTop();
    // section header band
    nvgBeginPath(vg); nvgRect(vg, r.x, top, r.w, kAutoHeadH); nvgFillColor(vg, rgb(24, 30, 27)); nvgFill(vg);
    if (st.autoCollapsed) return;
    const double endBeat = std::max(st.song.endBeat(), double((scrollX_ + r.w) / ppb_)) + 4;
    for (size_t i = 0; i < st.song.automation.size(); ++i) {
        const AutoLane& l = st.song.automation[i];
        const float y0 = top + kAutoHeadH + float(i) * kLaneH;
        if (y0 > r.y + r.h || y0 + kLaneH < r.y) continue;
        const bool sel = l.id == st.autoLane;
        nvgBeginPath(vg); nvgRect(vg, r.x, y0, r.w, kLaneH - 1); nvgFillColor(vg, sel ? rgb(30, 40, 34) : rgb(20, 26, 23)); nvgFill(vg);
        nvgBeginPath(vg); nvgRect(vg, r.x, y0 + kLaneH - 1, r.w, 1); nvgFillColor(vg, rgb(10, 13, 14)); nvgFill(vg);
        if (l.points.empty()) continue;
        auto yv = [&](float v) { return y0 + 4 + (1 - v) * (kLaneH - 8); };
        const NVGcolor c = !l.on ? rgb(130, 140, 135) : sel ? rgb(92, 255, 60) : rgb(150, 210, 140);
        nvgBeginPath(vg);
        nvgMoveTo(vg, r.x, yv(l.ValueAt(std::max(0.0, double(scrollX_ / ppb_)))));
        for (const AutoPoint& p : l.points) nvgLineTo(vg, ox + float(p.beat * ppb_), yv(p.value));
        nvgLineTo(vg, ox + float(endBeat * ppb_), yv(l.ValueAt(1e9)));
        nvgLineTo(vg, ox + float(endBeat * ppb_), y0 + kLaneH - 4);
        nvgLineTo(vg, r.x, y0 + kLaneH - 4);
        nvgClosePath(vg);
        nvgFillColor(vg, nvgTransRGBA(c, 28)); nvgFill(vg);
        nvgBeginPath(vg);
        nvgMoveTo(vg, r.x, yv(l.ValueAt(std::max(0.0, double(scrollX_ / ppb_)))));
        for (const AutoPoint& p : l.points) nvgLineTo(vg, ox + float(p.beat * ppb_), yv(p.value));
        nvgLineTo(vg, ox + float(endBeat * ppb_), yv(l.ValueAt(1e9)));
        nvgStrokeColor(vg, c); nvgStrokeWidth(vg, sel ? 1.5f : 1.f); nvgStroke(vg);
        for (size_t k = 0; k < l.points.size(); ++k) {
            const bool hot = sel && int(k) == dragPoint_ && l.id == dragLane_;
            nvgBeginPath(vg); nvgCircle(vg, ox + float(l.points[k].beat * ppb_), yv(l.points[k].value), hot ? 4.f : 3.f);
            nvgFillColor(vg, hot ? rgb(255, 255, 255) : nvgTransRGBA(c, 230)); nvgFill(vg);
        }
    }
}

void PlaylistView::drawAutomationHeads(NVGcontext* vg, const Rect& r)
{
    AppState& st = State();
    const float top = r.y - scrollY_ + autoTop();
    nvgSave(vg);
    nvgScissor(vg, r.x, r.y, r.w, r.h);
    char buf[160];
    // the section header: fold / unfold
    nvgBeginPath(vg); nvgRect(vg, r.x, top, r.w - 2, kAutoHeadH); nvgFillColor(vg, rgb(36, 44, 48)); nvgFill(vg);
    std::snprintf(buf, sizeof buf, "%s AUTOMATION (%zu)", st.autoCollapsed ? "▸" : "▾", st.song.automation.size());
    nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    nvgFillColor(vg, text()); nvgText(vg, r.x + 6, top + kAutoHeadH / 2, buf, nullptr);
    if (!st.autoCollapsed)
        for (size_t i = 0; i < st.song.automation.size(); ++i) {
            const AutoLane& l = st.song.automation[i];
            const float y = top + kAutoHeadH + float(i) * kLaneH;
            if (y > r.y + r.h || y + kLaneH < r.y) continue;
            metalPanel(vg, r.x, y, r.w - 2, kLaneH - 1);
            if (l.id == st.autoLane) { nvgBeginPath(vg); nvgRect(vg, r.x + 1, y + 1, 4, kLaneH - 3); nvgFillColor(vg, rgb(92, 255, 60)); nvgFill(vg); }
            // name: the parameter (last part), the channel above it, small
            const AutoTarget d = DescribeAutoTarget(l.target);
            const std::string full = d.valid ? d.label : l.target + " (missing)";
            const size_t cut = full.rfind(" · ");
            const std::string param = cut == std::string::npos ? full : full.substr(cut + 3), who = cut == std::string::npos ? "" : full.substr(0, cut);
            nvgSave(vg);
            nvgIntersectScissor(vg, r.x + 8, y, r.w - 30, kLaneH);
            nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9); nvgFillColor(vg, text3()); nvgText(vg, r.x + 9, y + 11, who.c_str(), nullptr);
            nvgFontFace(vg, kLabelFont); nvgFontSize(vg, 11); shadowText(vg, r.x + 9, y + 27, param.c_str(), l.on ? text() : text3());
            nvgRestore(vg);
            ledDot(vg, r.x + r.w - 14, y + kLaneH / 2, 4.5f, l.on); // on / off
        }
    nvgRestore(vg);
}

void PlaylistView::drawScrollbars(NVGcontext* vg, const Layout& L)
{
    for (const Rect* r : {&L.vscroll, &L.hscroll}) {
        nvgBeginPath(vg); nvgRect(vg, r->x, r->y, r->w, r->h); nvgFillColor(vg, rgb(15, 18, 20)); nvgFill(vg);
    }
    const float cw = contentW(), ch = contentH();
    if (cw > L.lanes.w) {
        const float tw = std::max(20.f, L.hscroll.w * L.lanes.w / cw);
        const float tx = L.hscroll.x + (L.hscroll.w - tw) * scrollX_ / (cw - L.lanes.w);
        scrollThumb(vg, tx + .5f, L.hscroll.y + 1.5f, tw - 1, L.hscroll.h - 3, false);
    }
    if (ch > L.lanes.h) {
        const float th = std::max(20.f, L.vscroll.h * L.lanes.h / ch);
        const float ty = L.vscroll.y + (L.vscroll.h - th) * scrollY_ / (ch - L.lanes.h);
        scrollThumb(vg, L.vscroll.x + 1.5f, ty + .5f, L.vscroll.w - 3, th - 1, true);
    }
}

/* ------------------------------------------------------------ input */

void PlaylistView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown:
        onPress(LocalMouse(e), e.GetParameter<int>("button", 0));
        break;
    case Rml::EventId::Drag:
        onDrag(LocalMouse(e));
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        onRelease();
        break;
    case Rml::EventId::Dblclick: { // open a pattern clip in the piano roll
        const Rml::Vector2f p = LocalMouse(e);
        if (layout().lanes.hit(p))
            if (Clip* c = State().song.findClip(clipAt(p)))
                { State().selectPattern(c->patternId); State().openPianoRoll = true; }
        break;
    }
    case Rml::EventId::Mousemove: {
        if (mode_ != Mode::None) break;
        const Rml::Vector2f p = LocalMouse(e);
        const char* cursor = "arrow";
        if (layout().lanes.hit(p) && State().playlistTool == EditTool::Draw)
            if (Clip* c = State().song.findClip(clipAt(p)))
                if (beatAt(p.x) > c->start + c->length - 6 / ppb_) cursor = "resize";
        SetProperty("cursor", cursor);
        break;
    }
    case Rml::EventId::Mousescroll: {
        const float d = e.GetParameter<float>("wheel_delta_y", 0.f);
        if (e.GetParameter<int>("ctrl_key", 0)) Zoom(d < 0 ? 1.2f : 1 / 1.2f, LocalMouse(e).x);
        else if (e.GetParameter<int>("shift_key", 0)) scrollX_ += d * 60;
        else scrollY_ += d * kTrackH;
        clampScroll();
        MarkDirty();
        e.StopPropagation();
        break;
    }
    default: break;
    }
}

void PlaylistView::onPress(Rml::Vector2f p, int button)
{
    AppState& st = State();
    const Layout L = layout();
    dragM0_ = p;

    if (L.ruler.hit(p)) {
        if (!st.songMode) { st.songMode = true; st.touch(); }
        if (button == 1) { // right-click: the loop is automatic again
            st.song.loopStart = st.song.loopEnd = -1;
            st.touch();
            MarkDirty();
            return;
        }
        const float xs = L.ruler.x + float(st.song.LoopStart() * ppb_) - scrollX_, xe = L.ruler.x + float(st.song.LoopEnd() * ppb_) - scrollX_;
        if (std::fabs(p.x - xe) <= 6) mode_ = Mode::LoopEnd; // grab a loop handle (the end first: it is the one moved most)
        else if (std::fabs(p.x - xs) <= 6) mode_ = Mode::LoopStart;
        else {
            Audio().Locate(snapped(beatAt(p.x), false));
            mode_ = Mode::Ruler;
        }
    } else if ((L.heads.hit(p) || L.lanes.hit(p)) && p.y - kRulerH + scrollY_ >= autoTop()) { // below the tracks: nested automation
        const float cy = p.y - kRulerH + scrollY_;
        const int row = autoRowAt(cy);
        if (row == -2) { st.autoCollapsed = !st.autoCollapsed; clampScroll(); }
        else if (row >= 0) {
            AutoLane& l = st.song.automation[size_t(row)];
            st.autoLane = l.id;
            if (L.heads.hit(p)) { // the lane's header: the LED switches it on / off, the name opens it in the window
                if (p.x > L.heads.w - 24) { l.on = !l.on; st.touch(); }
                else st.openAutomation = true;
            } else { // its curve: add / drag / delete points
                const float rowTop = L.lanes.y - scrollY_ + autoTop() + kAutoHeadH + float(row) * kLaneH;
                int hit = -1;
                float bd = 6 * 6;
                for (size_t k = 0; k < l.points.size(); ++k) {
                    const float dx = L.lanes.x - scrollX_ + float(l.points[k].beat * ppb_) - p.x;
                    const float dy = rowTop + 4 + (1 - l.points[k].value) * (kLaneH - 8) - p.y;
                    if (dx * dx + dy * dy < bd) { bd = dx * dx + dy * dy; hit = int(k); }
                }
                if (button == 1) {
                    if (hit >= 0 && l.points.size() > 1) { l.points.erase(l.points.begin() + hit); st.touch(); }
                } else if (button == 0) {
                    if (hit < 0) {
                        const AutoPoint np{snapped(beatAt(p.x), false), laneValueAt(p.y, rowTop)};
                        auto it = std::upper_bound(l.points.begin(), l.points.end(), np.beat, [](double b, const AutoPoint& q) { return b < q.beat; });
                        hit = int(it - l.points.begin());
                        l.points.insert(it, np);
                        st.touch();
                    }
                    mode_ = Mode::AutoPoint;
                    dragLane_ = l.id;
                    dragPoint_ = hit;
                }
            }
        }
    } else if (L.heads.hit(p)) {
        if (p.x > L.heads.w - 26) { Track& t = st.song.tracks[trackAt(p.y)]; t.muted = !t.muted; st.touch(); }
    } else if (L.hscroll.hit(p)) {
        mode_ = Mode::HScroll; dragScroll0_ = scrollX_;
    } else if (L.vscroll.hit(p)) {
        mode_ = Mode::VScroll; dragScroll0_ = scrollY_;
    } else if (L.lanes.hit(p)) {
        Clip* c = st.song.findClip(clipAt(p));
        if (button == 1 || st.playlistTool == EditTool::Erase) {
            if (c) { const int id = c->id; auto& v = st.song.clips; v.erase(std::remove_if(v.begin(), v.end(), [id](const Clip& k) { return k.id == id; }), v.end()); }
            mode_ = button == 0 ? Mode::Erase : Mode::None;
        } else if (button == 0 && st.playlistTool == EditTool::Mute) {
            if (c) c->muted = !c->muted;
        } else if (button == 0) {
            mode_ = Mode::MoveClip;
            if (c) {
                if (beatAt(p.x) > c->start + c->length - 6 / ppb_) mode_ = Mode::ResizeClip;
                st.selectPattern(c->patternId);
            } else if (Pattern* pat = st.song.findPattern(st.currentPattern)) {
                Clip nc{st.song.newId(), trackAt(p.y), pat->id, snapped(beatAt(p.x), true), pat->length, false};
                st.song.clips.push_back(nc);
                c = &st.song.clips.back();
            }
            if (c) { selectedClip_ = dragClip_ = c->id; dragStart0_ = c->start; dragLen0_ = c->length; dragTrack0_ = c->track; }
            else mode_ = Mode::None;
        }
        st.touch();
    }
    MarkDirty();
}

void PlaylistView::onDrag(Rml::Vector2f p)
{
    AppState& st = State();
    const Layout L = layout();
    const double snap = st.snap > 0 ? st.snap : 0;
    auto snapDelta = [snap](double d) { return snap > 0 ? std::round(d / snap) * snap : d; };

    switch (mode_) {
    case Mode::Ruler: Audio().Locate(snapped(beatAt(p.x), false)); break;
    case Mode::AutoPoint: {
        auto& lanes = st.song.automation;
        auto li = std::find_if(lanes.begin(), lanes.end(), [this](const AutoLane& l) { return l.id == dragLane_; });
        if (li == lanes.end() || dragPoint_ < 0 || dragPoint_ >= int(li->points.size())) break;
        const float rowTop = L.lanes.y - scrollY_ + autoTop() + kAutoHeadH + float(li - lanes.begin()) * kLaneH;
        AutoPoint& q = li->points[size_t(dragPoint_)];
        const double lo = dragPoint_ > 0 ? li->points[size_t(dragPoint_ - 1)].beat : 0.0;
        const double hi = dragPoint_ + 1 < int(li->points.size()) ? li->points[size_t(dragPoint_ + 1)].beat : 1e9;
        q.beat = std::clamp(snapped(beatAt(p.x), false), lo, hi);
        q.value = laneValueAt(p.y, rowTop);
        st.touch();
        MarkDirty();
        break;
    }
    case Mode::LoopStart:
    case Mode::LoopEnd: { // a loop handle, snapped; the loop is at least one snap step (1/4 beat without snap)
        const double minLen = snap > 0 ? snap : .25, b = std::max(0.0, snapped(beatAt(p.x), false));
        if (mode_ == Mode::LoopStart) st.song.loopStart = std::clamp(b, 0.0, std::max(0.0, st.song.LoopEnd() - minLen));
        else st.song.loopEnd = std::max(b, st.song.LoopStart() + minLen);
        st.touch();
        MarkDirty();
        break;
    }
    case Mode::HScroll: {
        const float cw = contentW(), tw = std::max(20.f, L.hscroll.w * L.lanes.w / cw);
        if (L.hscroll.w > tw) scrollX_ = dragScroll0_ + (p.x - dragM0_.x) * (cw - L.lanes.w) / (L.hscroll.w - tw);
        break;
    }
    case Mode::VScroll: {
        const float ch = contentH(), th = std::max(20.f, L.vscroll.h * L.lanes.h / ch);
        if (L.vscroll.h > th) scrollY_ = dragScroll0_ + (p.y - dragM0_.y) * (ch - L.lanes.h) / (L.vscroll.h - th);
        break;
    }
    case Mode::MoveClip:
        if (Clip* c = st.song.findClip(dragClip_)) {
            c->start = std::max(0.0, dragStart0_ + snapDelta((p.x - dragM0_.x) / ppb_));
            c->track = std::clamp(dragTrack0_ + int(std::lround((p.y - dragM0_.y) / kTrackH)), 0, int(st.song.tracks.size()) - 1);
        }
        break;
    case Mode::ResizeClip:
        if (Clip* c = st.song.findClip(dragClip_))
            c->length = std::max(snap > 0 ? snap : .25, dragLen0_ + snapDelta((p.x - dragM0_.x) / ppb_));
        break;
    case Mode::Erase:
        if (L.lanes.hit(p))
            if (int id = clipAt(p)) { auto& v = st.song.clips; v.erase(std::remove_if(v.begin(), v.end(), [id](const Clip& k) { return k.id == id; }), v.end()); }
        break;
    case Mode::None: return;
    }
    clampScroll();
    st.touch();
    MarkDirty();
}

void PlaylistView::onRelease()
{
    mode_ = Mode::None;
    dragPoint_ = -1;
}

} // namespace daw
