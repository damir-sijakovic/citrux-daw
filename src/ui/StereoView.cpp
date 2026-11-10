#include "ui/StereoView.h"
#include "audio/Engine.h"
#include "ui/Fft.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr int kCapture = 4096;  // samples per frame (85 ms at 48 kHz); the goniometer uses the newest 2048
constexpr int kBands = 48;      // panorama: log-spaced bands 30 Hz .. 16 kHz
constexpr float kBandLo = 30, kBandHi = 16000;
constexpr float kMetersH = 26;

NVGcolor phaseColor(float corr, float alpha) // +1 green, 0 yellow, -1 red
{
    corr = std::clamp(corr, -1.f, 1.f);
    const float r = corr < 0 ? 1.f : 1.f - corr * .65f, g = corr < 0 ? .35f + .55f * (1 + corr) : .9f, b = .25f;
    return nvgRGBAf(r, g, b, alpha);
}
} // namespace

void StereoView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<Stereoscope*>(Audio().Fx(chain, index));
    trails_.clear();
    bandPan_.clear();
}

Stereoscope* StereoView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void StereoView::Tick(double)
{
    if (target()) MarkDirty();
}

void StereoView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    Stereoscope* s = target();
    if (!s) return;
    l_.assign(kCapture, 0.f);
    r_.assign(kCapture, 0.f);
    const int got = s->Capture(l_.data(), r_.data(), kCapture);
    if (got < kCapture) { std::rotate(l_.begin(), l_.begin() + got, l_.end()); std::rotate(r_.begin(), r_.begin() + got, r_.end()); }

    // vertical scale for goniometer / polar
    float peak = 1e-6f;
    for (int i = kCapture / 2; i < kCapture; ++i) peak = std::max(peak, std::max(std::fabs(l_[size_t(i)]), std::fabs(r_[size_t(i)])));
    if (s->Get(Stereoscope::kAutoGain) >= .5f) scale_ += (std::clamp(.9f / peak, .25f, 64.f) - scale_) * .1f;
    else scale_ = s->Get(Stereoscope::kZoom);

    const float ph = h - kMetersH - 4;
    switch (int(s->Get(Stereoscope::kMode))) {
    case 1: drawPolar(vg, 0, 0, w, ph); break;
    case 2: drawPanorama(vg, 0, 0, w, ph, s->Rate()); break;
    default: drawGoniometer(vg, 0, 0, w, ph, s->Get(Stereoscope::kPersistence) / 100.f); break;
    }
    drawMeters(vg, 0, h - kMetersH, w, kMetersH, *s);
    if (int(s->Get(Stereoscope::kMode)) != 2) {
        char b[24];
        std::snprintf(b, sizeof b, "x%.2f", scale_);
        nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10); nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP);
        nvgFillColor(vg, text3()); nvgText(vg, w - 4, 3, b, nullptr);
    }
}

void StereoView::drawGoniometer(NVGcontext* vg, float x0, float y0, float w, float h, float persistence)
{
    const float cx = x0 + w / 2, cy = y0 + h / 2, R = std::min(w, h) / 2 - 10;
    // guides: diamond (full scale L / R), axes, diagonals
    nvgStrokeWidth(vg, 1);
    nvgBeginPath(vg);
    nvgMoveTo(vg, cx, cy - R); nvgLineTo(vg, cx + R, cy); nvgLineTo(vg, cx, cy + R); nvgLineTo(vg, cx - R, cy); nvgClosePath(vg);
    nvgStrokeColor(vg, rgb(40, 52, 46)); nvgStroke(vg);
    nvgBeginPath(vg);
    nvgMoveTo(vg, cx, cy - R); nvgLineTo(vg, cx, cy + R);
    nvgMoveTo(vg, cx - R, cy); nvgLineTo(vg, cx + R, cy);
    nvgMoveTo(vg, cx - R * .5f, cy - R * .5f); nvgLineTo(vg, cx + R * .5f, cy + R * .5f);
    nvgMoveTo(vg, cx + R * .5f, cy - R * .5f); nvgLineTo(vg, cx - R * .5f, cy + R * .5f);
    nvgStrokeColor(vg, rgb(32, 42, 37)); nvgStroke(vg);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10); nvgFillColor(vg, text3());
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM); nvgText(vg, cx, cy - R - 1, "M", nullptr);
    nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BOTTOM); nvgText(vg, cx - R * .5f - 3, cy - R * .5f, "L", nullptr);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BOTTOM); nvgText(vg, cx + R * .5f + 3, cy - R * .5f, "R", nullptr);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE); nvgText(vg, cx + R + 3, cy, "-S", nullptr);
    nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE); nvgText(vg, cx - R - 3, cy, "+S", nullptr);

    // newest trace: x = (R - L) / 2 (left signals lean left), y = (L + R) / 2 (mono is vertical)
    std::vector<float> pts;
    pts.reserve(kCapture);
    for (int i = kCapture / 2; i < kCapture; ++i) {
        const float l = l_[size_t(i)] * scale_, r = r_[size_t(i)] * scale_;
        pts.push_back(std::clamp((r - l) * .5f, -1.f, 1.f));
        pts.push_back(std::clamp((l + r) * .5f, -1.f, 1.f));
    }
    trails_.push_front(std::move(pts));
    const size_t keep = persistence <= 0 ? 1 : size_t(1 + persistence * 6);
    while (trails_.size() > keep) trails_.pop_back();
    nvgSave(vg);
    nvgScissor(vg, x0, y0, w, h);
    for (size_t t = trails_.size(); t-- > 0;) { // oldest first, so the newest is on top
        const auto& p = trails_[t];
        const float alpha = .6f * std::pow(std::max(persistence, .05f), float(t));
        nvgBeginPath(vg);
        for (size_t i = 0; i + 1 < p.size(); i += 2) {
            const float px = cx + p[i] * R, py = cy - p[i + 1] * R; // full-scale mono reaches the top
            i ? nvgLineTo(vg, px, py) : nvgMoveTo(vg, px, py);
        }
        nvgStrokeColor(vg, rgb(183, 222, 167, int(255 * alpha)));
        nvgStrokeWidth(vg, 1);
        nvgStroke(vg);
    }
    nvgRestore(vg);
}

void StereoView::drawPolar(NVGcontext* vg, float x0, float y0, float w, float h)
{
    const float cx = x0 + w / 2, cy = y0 + h - 6, R = std::min(w / 2, h) - 12;
    constexpr float kRange = 48; // dB from the rim to the centre
    nvgStrokeWidth(vg, 1);
    for (int k = 1; k <= 4; ++k) { // rings every 12 dB
        nvgBeginPath(vg); nvgArc(vg, cx, cy, R * k / 4, 3.14159265f, 0, NVG_CW);
        nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStroke(vg);
    }
    for (float a : {.25f, .5f, .75f}) { // L, M, R
        const float ang = 3.14159265f * a;
        nvgBeginPath(vg); nvgMoveTo(vg, cx, cy); nvgLineTo(vg, cx - std::cos(ang) * R, cy - std::sin(ang) * R);
        nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStroke(vg);
    }
    nvgBeginPath(vg); nvgMoveTo(vg, cx - R, cy); nvgLineTo(vg, cx + R, cy); nvgStrokeColor(vg, rgb(58, 77, 64)); nvgStroke(vg);
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10); nvgFillColor(vg, text3());
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
    nvgText(vg, cx, cy - R - 1, "M", nullptr);
    nvgText(vg, cx - R * .72f, cy - R * .72f, "L", nullptr);
    nvgText(vg, cx + R * .72f, cy - R * .72f, "R", nullptr);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BOTTOM);
    nvgText(vg, cx - R, cy - 2, "out of phase", nullptr);

    // dots: angle from the pan position (in phase: upper part, opposite phase: towards the horizon),
    // radius from the level in dB
    for (int pass = 0; pass < 2; ++pass) { // in phase (green), then out of phase (red) on top
        nvgBeginPath(vg);
        for (int i = kCapture / 2; i < kCapture; i += 2) {
            const float l = l_[size_t(i)] * scale_, r = r_[size_t(i)] * scale_;
            if ((l * r < 0) != (pass == 1)) continue;
            const float m = (l + r) * .5f, sd = (r - l) * .5f, amp = std::sqrt(m * m + sd * sd);
            if (amp < 1e-5f) continue;
            const float rr = std::clamp((20 * std::log10(amp) + kRange) / kRange, 0.f, 1.f) * R;
            const float ang = std::atan2(std::fabs(m), sd);
            nvgRect(vg, cx + std::cos(ang) * rr - .75f, cy - std::sin(ang) * rr - .75f, 1.5f, 1.5f);
        }
        nvgFillColor(vg, pass ? rgb(255, 110, 90, 200) : rgb(183, 222, 167, 170));
        nvgFill(vg);
    }
}

void StereoView::drawPanorama(NVGcontext* vg, float x0, float y0, float w, float h, int rate)
{
    const int n = kCapture;
    if (int(window_.size()) != n) {
        window_.resize(size_t(n));
        for (int i = 0; i < n; ++i) window_[size_t(i)] = .5f - .5f * std::cos(2 * 3.14159265f * i / (n - 1));
    }
    fl_.resize(size_t(n));
    fr_.resize(size_t(n));
    for (int i = 0; i < n; ++i) { fl_[size_t(i)] = {l_[size_t(i)] * window_[size_t(i)], 0}; fr_[size_t(i)] = {r_[size_t(i)] * window_[size_t(i)], 0}; }
    FftInPlace(fl_);
    FftInPlace(fr_);
    if (bandPan_.size() != size_t(kBands)) { bandPan_.assign(kBands, 0.f); bandLevel_.assign(kBands, -120.f); bandCorr_.assign(kBands, 1.f); }
    const float binHz = float(rate) / n, norm = 4.f / n;
    for (int b = 0; b < kBands; ++b) {
        const float f0 = kBandLo * std::pow(kBandHi / kBandLo, float(b) / kBands), f1 = kBandLo * std::pow(kBandHi / kBandLo, float(b + 1) / kBands);
        const size_t k0 = std::max<size_t>(1, size_t(f0 / binHz)), k1 = std::max(k0, std::min(size_t(n / 2), size_t(f1 / binHz)));
        double pl = 0, pr = 0, cross = 0;
        for (size_t k = k0; k <= k1; ++k) {
            pl += std::norm(fl_[k]);
            pr += std::norm(fr_[k]);
            cross += (fl_[k] * std::conj(fr_[k])).real();
        }
        const float al = float(std::sqrt(pl)), ar = float(std::sqrt(pr));
        const float pan = al + ar > 1e-9f ? (ar - al) / (al + ar) : 0.f;
        const float corr = pl > 1e-18 && pr > 1e-18 ? float(cross / std::sqrt(pl * pr)) : 1.f;
        const float db = 10 * std::log10(float((pl + pr) * .5) * norm * norm + 1e-20f);
        bandPan_[size_t(b)] += (pan - bandPan_[size_t(b)]) * .35f;
        bandCorr_[size_t(b)] += (corr - bandCorr_[size_t(b)]) * .35f;
        bandLevel_[size_t(b)] = std::max(db, bandLevel_[size_t(b)] - 2.f); // falls 2 dB per frame
    }

    const float cx = x0 + w / 2, half = w / 2 - 14;
    // grid: centre, half-left / half-right, frequency lines
    nvgStrokeWidth(vg, 1);
    for (float p : {-1.f, -.5f, 0.f, .5f, 1.f}) {
        nvgBeginPath(vg); nvgMoveTo(vg, cx + p * half, y0); nvgLineTo(vg, cx + p * half, y0 + h);
        nvgStrokeColor(vg, p == 0 ? rgb(58, 77, 64) : rgb(36, 47, 41)); nvgStroke(vg);
    }
    auto yAt = [&](float f) { return y0 + h - 4 - std::log(f / kBandLo) / std::log(kBandHi / kBandLo) * (h - 8); };
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9); nvgFillColor(vg, text3()); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    static const float freqs[] = {50, 100, 200, 500, 1000, 2000, 5000, 10000};
    static const char* labels[] = {"50", "100", "200", "500", "1k", "2k", "5k", "10k"};
    for (int i = 0; i < 8; ++i) {
        const float y = yAt(freqs[i]);
        nvgBeginPath(vg); nvgMoveTo(vg, x0, y); nvgLineTo(vg, x0 + w, y); nvgStrokeColor(vg, rgb(28, 36, 32)); nvgStroke(vg);
        nvgText(vg, x0 + 3, y, labels[i], nullptr);
    }
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
    nvgText(vg, cx - half, y0 + 2, "L", nullptr); nvgText(vg, cx, y0 + 2, "C", nullptr); nvgText(vg, cx + half, y0 + 2, "R", nullptr);

    // bands: spread line (wider = less correlated), dot at the pan position
    for (int b = 0; b < kBands; ++b) {
        const float lev = bandLevel_[size_t(b)];
        const float t = std::clamp((lev + 84) / 84, 0.f, 1.f);
        if (t <= 0) continue;
        const float f = kBandLo * std::pow(kBandHi / kBandLo, (b + .5f) / kBands);
        const float y = yAt(f), x = cx + bandPan_[size_t(b)] * half;
        const float spread = (1 - std::clamp(bandCorr_[size_t(b)], -1.f, 1.f)) * .5f * half;
        const NVGcolor c = phaseColor(bandCorr_[size_t(b)], .25f + .75f * t);
        if (spread > 1) {
            nvgBeginPath(vg); nvgMoveTo(vg, x - spread, y); nvgLineTo(vg, x + spread, y);
            nvgStrokeColor(vg, c); nvgStrokeWidth(vg, 2); nvgStroke(vg);
        }
        nvgBeginPath(vg); nvgCircle(vg, x, y, 1.5f + 4.5f * t); nvgFillColor(vg, c); nvgFill(vg);
    }
}

void StereoView::drawMeters(NVGcontext* vg, float x0, float y0, float w, float h, const Stereoscope& s)
{
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9);
    const float gap = 8, half = (w - gap * 3) / 2, bh = h - 12;
    auto bar = [&](float bx, const char* label, float value, float lo, float hi, bool phase, const char* l, const char* r) {
        nvgBeginPath(vg); nvgRect(vg, bx, y0 + 10, half, bh); nvgFillColor(vg, rgb(10, 12, 13)); nvgFill(vg);
        const float zero = bx + (0 - lo) / (hi - lo) * half, at = bx + (std::clamp(value, lo, hi) - lo) / (hi - lo) * half;
        nvgBeginPath(vg); nvgRect(vg, std::min(zero, at), y0 + 11, std::fabs(at - zero), bh - 2);
        nvgFillColor(vg, phase ? phaseColor(value, .9f) : rgb(143, 208, 255, 220)); nvgFill(vg);
        nvgBeginPath(vg); nvgMoveTo(vg, zero, y0 + 9); nvgLineTo(vg, zero, y0 + 10 + bh + 1); nvgStrokeColor(vg, text3()); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        nvgFillColor(vg, text3());
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BOTTOM); nvgText(vg, bx, y0 + 9, l, nullptr);
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM); nvgText(vg, bx + half / 2, y0 + 9, label, nullptr);
        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_BOTTOM); nvgText(vg, bx + half, y0 + 9, r, nullptr);
    };
    bar(x0 + gap, "CORRELATION", s.Correlation(), -1, 1, true, "-1", "+1");
    bar(x0 + gap * 2 + half, "BALANCE", s.BalanceDb(), -12, 12, false, "L", "R");
}

} // namespace daw
