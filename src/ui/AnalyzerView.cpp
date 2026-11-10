#include "ui/AnalyzerView.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace daw {
using namespace theme;

namespace {
constexpr float kFLo = 20, kFHi = 20000, kTop = 6; // display: 20 Hz .. 20 kHz, up to +6 dB

void fftInPlace(std::vector<std::complex<float>>& a)
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { // bit reversal
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = -2 * 3.14159265f / float(len);
        const std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1, 0);
            for (size_t k = 0; k < len / 2; ++k) {
                const std::complex<float> u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

float freqAt(float x, float w) { return kFLo * std::pow(kFHi / kFLo, std::clamp(x / std::max(w, 1.f), 0.f, 1.f)); }
float xAt(float f, float w) { return std::log(f / kFLo) / std::log(kFHi / kFLo) * w; }

NVGcolor heat(float t) // sonogram palette, t 0..1
{
    static const float stops[][4] = {{0, 18, 21, 23}, {.35f, 28, 66, 58}, {.6f, 92, 200, 60}, {.85f, 232, 220, 90}, {1, 255, 255, 255}};
    t = std::clamp(t, 0.f, 1.f);
    for (int i = 1; i < 5; ++i)
        if (t <= stops[i][0]) {
            const float u = (t - stops[i - 1][0]) / (stops[i][0] - stops[i - 1][0]);
            auto mix = [&](int c) { return int(stops[i - 1][c] + (stops[i][c] - stops[i - 1][c]) * u); };
            return rgb(mix(1), mix(2), mix(3));
        }
    return rgb(255, 255, 255);
}
} // namespace

AnalyzerView::~AnalyzerView()
{
    if (image_ && vg_) nvgDeleteImage(vg_, image_);
}

void AnalyzerView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<Analyzer*>(Audio().Fx(chain, index));
    resetPeak_ = true;
}

Analyzer* AnalyzerView::target() const
{
    // the effect may have been moved or removed since SetTarget
    return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr;
}

void AnalyzerView::Tick(double dt)
{
    dt_ += dt;
    if (target()) MarkDirty(); // live display: redraw every frame
}

void AnalyzerView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    if (e.GetId() == Rml::EventId::Mousedown) resetPeak_ = true;
}

void AnalyzerView::analyze(Analyzer& a, int columns, float w)
{
    const int n = 1024 << std::clamp(int(a.Get(Analyzer::kSize)), 0, 3);
    if (int(window_.size()) != n) {
        window_.resize(size_t(n));
        for (int i = 0; i < n; ++i) window_[size_t(i)] = .5f - .5f * std::cos(2 * 3.14159265f * i / (n - 1)); // Hann
        l_.assign(size_t(n), 0.f);
        r_.assign(size_t(n), 0.f);
        fft_.resize(size_t(n));
    }
    const int got = a.Capture(l_.data(), r_.data(), n);
    if (got < n) { std::fill(l_.begin(), l_.end() - got, 0.f); std::fill(r_.begin(), r_.end() - got, 0.f); }

    const int source = int(a.Get(Analyzer::kSource));
    curves_ = source == 4 ? 2 : 1;
    const float norm = 4.f / n; // Hann coherent gain 0.5, one-sided: a full-scale sine reads 0 dB
    for (int c = 0; c < curves_; ++c) {
        for (int i = 0; i < n; ++i) {
            const float L = l_[size_t(i)], R = r_[size_t(i)];
            float x = source == 0 ? (L + R) * .5f : source == 1 ? (L - R) * .5f : source == 2 ? L : source == 3 ? R : (c ? R : L);
            fft_[size_t(i)] = {x * window_[size_t(i)], 0.f};
        }
        fftInPlace(fft_);
        power_[c].resize(size_t(n / 2 + 1));
        for (int k = 0; k <= n / 2; ++k) power_[c][size_t(k)] = std::norm(fft_[size_t(k)]) * norm * norm;
    }

    static const float kSmooth[] = {0, 1.f / 12, 1.f / 6, 1.f / 3};
    static const float kSlope[] = {0, 3, 4.5f, 6};
    static const float kRelease[] = {90, 30, 10}; // dB/s
    const float smooth = kSmooth[std::clamp(int(a.Get(Analyzer::kSmooth)), 0, 3)];
    const float slope = kSlope[std::clamp(int(a.Get(Analyzer::kSlope)), 0, 3)];
    const float release = kRelease[std::clamp(int(a.Get(Analyzer::kSpeed)), 0, 2)] * float(dt_);
    const float binHz = float(a.Rate()) / n;
    const float halfBand = std::pow(2.f, smooth / 2);
    for (int c = 0; c < curves_; ++c) {
        auto& lev = level_[c];
        auto& pk = peak_[c];
        if (int(lev.size()) != columns) { lev.assign(size_t(columns), -200.f); pk.assign(size_t(columns), -200.f); }
        const auto& p = power_[c];
        for (int x = 0; x < columns; ++x) {
            const float f = freqAt(float(x), w);
            const float kl = f / halfBand / binHz, kh = f * halfBand / binHz;
            float pw;
            if (kh - kl < 1) { // narrower than a bin: interpolate
                const float k = std::min(f / binHz, float(p.size() - 2));
                const size_t k0 = size_t(k);
                pw = p[k0] + (p[k0 + 1] - p[k0]) * (k - float(k0));
            } else {
                const size_t a0 = size_t(std::max(1.f, std::floor(kl))), a1 = std::min(p.size() - 1, size_t(std::ceil(kh)));
                double sum = 0;
                for (size_t k = a0; k <= a1; ++k) sum += p[k];
                pw = float(sum / double(a1 - a0 + 1));
            }
            const float db = 10 * std::log10(pw + 1e-20f) + slope * std::log2(f / 1000);
            lev[size_t(x)] = std::max(db, lev[size_t(x)] - release);
            pk[size_t(x)] = resetPeak_ ? lev[size_t(x)] : std::max(lev[size_t(x)], pk[size_t(x)] - float(dt_)); // hold, then fall 1 dB/s
        }
    }
    resetPeak_ = false;
    dt_ = 0;
}

void AnalyzerView::drawGrid(NVGcontext* vg, float w, float h, float lo, float hi)
{
    nvgFontFace(vg, kMonoFont);
    nvgFontSize(vg, 9);
    const float range = hi - lo, step = range <= 60 ? 10 : range <= 90 ? 15 : 20;
    for (float db = hi - std::fmod(hi, step); db > lo; db -= step) {
        const float y = (hi - db) / range * h;
        nvgBeginPath(vg); nvgMoveTo(vg, 0, y); nvgLineTo(vg, w, y);
        nvgStrokeColor(vg, rgb(40, 52, 46)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        char b[16];
        std::snprintf(b, sizeof b, "%+.0f", db);
        nvgFillColor(vg, text3()); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        nvgText(vg, 3, y + 1, b, nullptr);
    }
    static const float freqs[] = {50, 100, 200, 500, 1000, 2000, 5000, 10000};
    static const char* labels[] = {"50", "100", "200", "500", "1k", "2k", "5k", "10k"};
    for (int i = 0; i < 8; ++i) {
        const float x = xAt(freqs[i], w);
        nvgBeginPath(vg); nvgMoveTo(vg, x, 0); nvgLineTo(vg, x, h);
        nvgStrokeColor(vg, rgb(40, 52, 46)); nvgStroke(vg);
        nvgFillColor(vg, text3()); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
        nvgText(vg, x, h - 2, labels[i], nullptr);
    }
}

void AnalyzerView::drawSonogram(NVGcontext* vg, float w, float h, float lo, float hi)
{
    constexpr int W = 256, H = 128; // time columns x frequency rows
    if (!image_ || vg_ != vg) {
        if (image_ && vg_) nvgDeleteImage(vg_, image_);
        vg_ = vg;
        pixels_.assign(size_t(W) * H * 4, 0);
        for (size_t i = 0; i < pixels_.size(); i += 4) { pixels_[i] = 18; pixels_[i + 1] = 21; pixels_[i + 2] = 23; pixels_[i + 3] = 255; }
        image_ = nvgCreateImageRGBA(vg, W, H, 0, pixels_.data());
        imgW_ = W;
        imgH_ = H;
    }
    // scroll one column left, write the newest column on the right (top = high frequencies)
    for (int y = 0; y < H; ++y) {
        unsigned char* row = &pixels_[size_t(y) * W * 4];
        std::memmove(row, row + 4, size_t(W - 1) * 4);
        const auto& lev = level_[0];
        const float colF = (1 - float(y) / (H - 1)) * float(lev.size() - 1);
        float db = lev[size_t(colF)];
        if (curves_ == 2) db = std::max(db, level_[1][size_t(colF)]);
        const NVGcolor c = heat((db - lo) / (hi - lo));
        unsigned char* px = row + size_t(W - 1) * 4;
        px[0] = (unsigned char)(c.r * 255); px[1] = (unsigned char)(c.g * 255); px[2] = (unsigned char)(c.b * 255); px[3] = 255;
    }
    nvgUpdateImage(vg, image_, pixels_.data());
    nvgBeginPath(vg);
    nvgRect(vg, 0, 0, w, h);
    nvgFillPaint(vg, nvgImagePattern(vg, 0, 0, w, h, 0, image_, 1));
    nvgFill(vg);
    // frequency labels on the left edge
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
    static const float freqs[] = {100, 1000, 10000};
    static const char* labels[] = {"100", "1k", "10k"};
    for (int i = 0; i < 3; ++i) {
        const float y = h - xAt(freqs[i], h);
        nvgFillColor(vg, rgb(0, 0, 0, 160)); nvgText(vg, 4, y + 1, labels[i], nullptr);
        nvgFillColor(vg, text2()); nvgText(vg, 3, y, labels[i], nullptr);
    }
}

void AnalyzerView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    Analyzer* a = target();
    if (!a) return;
    static const float kRange[] = {60, 90, 120};
    const float hi = kTop, lo = kTop - kRange[std::clamp(int(a->Get(Analyzer::kRange)), 0, 2)];
    const int columns = std::max(2, int(w));
    analyze(*a, columns, w);

    if (int(a->Get(Analyzer::kView)) == 1) { drawSonogram(vg, w, h, lo, hi); return; }

    drawGrid(vg, w, h, lo, hi);
    auto yAt = [&](float db) { return std::clamp((hi - db) / (hi - lo), 0.f, 1.f) * h; };
    static const NVGcolor colors[2] = {rgb(183, 222, 167), rgb(143, 208, 255)};
    for (int c = curves_ - 1; c >= 0; --c) {
        const auto& lev = level_[c];
        // filled area under the curve
        nvgBeginPath(vg);
        nvgMoveTo(vg, 0, h);
        for (int x = 0; x < columns; ++x) nvgLineTo(vg, float(x), yAt(lev[size_t(x)]));
        nvgLineTo(vg, w, h);
        nvgClosePath(vg);
        NVGcolor top = colors[c], bot = colors[c];
        top.a = .35f; bot.a = .04f;
        nvgFillPaint(vg, nvgLinearGradient(vg, 0, 0, 0, h, top, bot));
        nvgFill(vg);
        nvgBeginPath(vg);
        for (int x = 0; x < columns; ++x) {
            const float y = yAt(lev[size_t(x)]);
            if (x == 0) nvgMoveTo(vg, 0, y); else nvgLineTo(vg, float(x), y);
        }
        nvgStrokeColor(vg, colors[c]); nvgStrokeWidth(vg, 1.4f); nvgStroke(vg);
        if (a->Get(Analyzer::kPeakHold) >= .5f) {
            const auto& pk = peak_[c];
            nvgBeginPath(vg);
            for (int x = 0; x < columns; ++x) {
                const float y = yAt(pk[size_t(x)]);
                if (x == 0) nvgMoveTo(vg, 0, y); else nvgLineTo(vg, float(x), y);
            }
            NVGcolor pc = colors[c];
            pc.a = .45f;
            nvgStrokeColor(vg, pc); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
    }
}

} // namespace daw
