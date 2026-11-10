#include "ui/ScopeView.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr int kCapture = 8192;     // samples kept for drawing (170 ms at 48 kHz)
constexpr int kYinWindow = 2048;   // samples analysed for the pitch
} // namespace

void ScopeView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<Oscilloscope*>(Audio().Fx(chain, index));
    period_ = 0;
}

Oscilloscope* ScopeView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

void ScopeView::Tick(double)
{
    if (target()) MarkDirty();
}

// YIN (de Cheveigne & Kawahara): cumulative-mean-normalized difference, first dip under the
// threshold, parabolic interpolation. Range about 40 Hz .. 2 kHz.
float ScopeView::detectPeriod(const std::vector<float>& x, int rate)
{
    const int n = int(x.size());
    const int maxLag = std::min(rate / 40, kYinWindow / 2), minLag = std::max(2, rate / 2000);
    const int win = kYinWindow - maxLag - 1; // j + tau stays inside the window for tau <= maxLag + 1
    const float* s = x.data() + (n - kYinWindow);
    double energy = 0;
    for (int i = 0; i < kYinWindow; ++i) energy += double(s[i]) * s[i];
    if (energy / kYinWindow < 1e-8) return 0; // silence
    yinD_.assign(size_t(maxLag + 2), 1.f);
    double running = 0;
    for (int tau = 1; tau <= maxLag + 1; ++tau) {
        double d = 0;
        for (int j = 0; j < win; ++j) {
            const double v = double(s[j]) - s[j + tau];
            d += v * v;
        }
        running += d;
        yinD_[size_t(tau)] = running > 0 ? float(d * tau / running) : 1.f;
    }
    int best = -1;
    for (int tau = minLag; tau <= maxLag; ++tau)
        if (yinD_[size_t(tau)] < .12f) {
            while (tau + 1 <= maxLag && yinD_[size_t(tau + 1)] < yinD_[size_t(tau)]) ++tau; // walk into the dip
            best = tau;
            break;
        }
    if (best < 0) { // no clear dip: accept the global minimum only if it is convincing
        float m = 1;
        for (int tau = minLag; tau <= maxLag; ++tau)
            if (yinD_[size_t(tau)] < m) { m = yinD_[size_t(tau)]; best = tau; }
        if (m > .3f) return 0;
    }
    const float a = yinD_[size_t(best - 1)], b = yinD_[size_t(best)], c = yinD_[size_t(best + 1)];
    const float den = a - 2 * b + c;
    return float(best) + (std::fabs(den) > 1e-9f ? .5f * (a - c) / den : 0.f);
}

void ScopeView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    Oscilloscope* fx = target();
    if (!fx) return;
    const int rate = fx->Rate();

    // capture (Freeze keeps the last picture)
    if (fx->Get(Oscilloscope::kFreeze) < .5f || l_.empty()) {
        l_.assign(kCapture, 0.f);
        r_.assign(kCapture, 0.f);
        const int got = fx->Capture(l_.data(), r_.data(), kCapture);
        if (got < kCapture) { std::rotate(l_.begin(), l_.begin() + got, l_.end()); std::rotate(r_.begin(), r_.begin() + got, r_.end()); }
    }
    const int source = int(fx->Get(Oscilloscope::kSource));
    const int curves = source == 4 ? 2 : 1;
    for (int c = 0; c < 2; ++c) sig_[c].resize(kCapture);
    for (int i = 0; i < kCapture; ++i) {
        const float L = l_[size_t(i)], R = r_[size_t(i)];
        sig_[0][size_t(i)] = source == 0 ? (L + R) * .5f : source == 1 ? (L - R) * .5f : source == 2 ? L : source == 3 ? R : L;
        sig_[1][size_t(i)] = R;
    }

    // window length and start
    const int sync = int(fx->Get(Oscilloscope::kSync));
    static const int kCycles[] = {1, 2, 3, 4, 6, 8};
    const int cycles = kCycles[std::clamp(int(fx->Get(Oscilloscope::kCycles)), 0, 5)];
    const std::vector<float>& det = sig_[0]; // the pitch and trigger follow the first curve (left for Left + Right)
    float period = 0;
    if (sync == 0) {
        const float p = detectPeriod(det, rate);
        if (p > 0) period_ = period_ > 0 && std::fabs(p - period_) < .03f * period_ ? period_ * .8f + p * .2f : p; // steady, but jumps to a new note
        else period_ = 0;
        period = period_;
        fx->detectedHz.store(period > 0 ? float(rate) / period : 0.f, std::memory_order_relaxed);
    } else fx->detectedHz.store(0, std::memory_order_relaxed);
    const bool pitched = sync == 0 && period > 0;
    float window = pitched ? std::min(cycles * period, float(kCapture / 2)) : std::min(fx->Get(Oscilloscope::kTime) / 1000.f * rate, float(kCapture / 2));
    window = std::max(window, 8.f);

    float start = float(kCapture) - 1 - window; // Free: the latest samples
    if (sync != 2) {
        // search back over one period (or the window) for a rising zero crossing; with a pitch,
        // take the steepest one so the same point of the cycle is chosen every frame
        const int from = int(start), span = int(pitched ? period : window);
        float bestSlope = 0;
        for (int i = from; i > std::max(1, from - span); --i) {
            const float a = det[size_t(i - 1)], b = det[size_t(i)];
            if (a < 0 && b >= 0 && b - a > bestSlope) {
                bestSlope = b - a;
                start = float(i - 1) + a / (a - b);
                if (!pitched) break; // trigger: the latest crossing
            }
        }
    }

    // vertical scale
    float peak = 1e-6f;
    for (int c = 0; c < curves; ++c)
        for (int i = int(start); i < int(start + window) + 1 && i < kCapture; ++i) peak = std::max(peak, std::fabs(sig_[c][size_t(i)]));
    if (fx->Get(Oscilloscope::kAutoGain) >= .5f) {
        const float target = std::clamp(.9f / peak, .25f, 64.f);
        scale_ += (target - scale_) * .15f;
    } else scale_ = fx->Get(Oscilloscope::kZoom);
    const float mid = h / 2, amp = h / 2 * scale_;

    // grid: centre, half-scale lines, cycle (or tenth) divisions
    nvgStrokeWidth(vg, 1);
    for (float v : {-.5f, .5f}) {
        nvgBeginPath(vg); nvgMoveTo(vg, 0, mid - v * amp); nvgLineTo(vg, w, mid - v * amp);
        nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStroke(vg);
    }
    nvgBeginPath(vg); nvgMoveTo(vg, 0, mid); nvgLineTo(vg, w, mid); nvgStrokeColor(vg, rgb(58, 77, 64)); nvgStroke(vg);
    const int divs = pitched ? cycles : 10;
    for (int d = 1; d < divs; ++d) {
        const float x = w * d / divs;
        nvgBeginPath(vg); nvgMoveTo(vg, x, 0); nvgLineTo(vg, x, h); nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStroke(vg);
    }

    // waveform(s)
    static const NVGcolor colors[2] = {rgb(183, 222, 167), rgb(143, 208, 255)};
    const float spp = window / w; // samples per pixel
    auto sampleAt = [&](const std::vector<float>& x, float pos) {
        const int i = std::clamp(int(pos), 0, kCapture - 2);
        const float t = pos - float(i);
        return x[size_t(i)] + (x[size_t(i + 1)] - x[size_t(i)]) * t;
    };
    for (int c = curves - 1; c >= 0; --c) {
        const auto& x = sig_[c];
        nvgBeginPath(vg);
        if (spp > 1.5f) { // dense: min/max band per pixel column
            const int cols = int(w);
            std::vector<float> lo(static_cast<size_t>(cols)), hi(static_cast<size_t>(cols));
            for (int px = 0; px < cols; ++px) {
                const int a = int(start + px * spp), b = std::min(kCapture - 1, int(start + (px + 1) * spp));
                float mn = x[size_t(a)], mx = mn;
                for (int i = a; i <= b; ++i) { mn = std::min(mn, x[size_t(i)]); mx = std::max(mx, x[size_t(i)]); }
                lo[size_t(px)] = mn; hi[size_t(px)] = mx;
            }
            for (int px = 0; px < cols; ++px) { const float y = mid - hi[size_t(px)] * amp; px ? nvgLineTo(vg, float(px), y) : nvgMoveTo(vg, 0, y); }
            for (int px = cols - 1; px >= 0; --px) nvgLineTo(vg, float(px), mid - lo[size_t(px)] * amp + .8f);
            nvgClosePath(vg);
            NVGcolor f = colors[c];
            f.a = .85f;
            nvgFillColor(vg, f);
            nvgFill(vg);
        } else {
            const int steps = int(w) + 1;
            for (int px = 0; px < steps; ++px) {
                const float y = mid - sampleAt(x, start + px * spp) * amp;
                px ? nvgLineTo(vg, float(px), y) : nvgMoveTo(vg, 0, y);
            }
            nvgStrokeColor(vg, colors[c]);
            nvgStrokeWidth(vg, 1.5f);
            nvgStroke(vg);
        }
    }

    // labels
    char b[64];
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 10);
    if (pitched) std::snprintf(b, sizeof b, "%d cycle%s  %.2f ms", cycles, cycles > 1 ? "s" : "", window * 1000.f / rate);
    else std::snprintf(b, sizeof b, "%s%.1f ms", sync == 0 ? "no pitch  " : "", window * 1000.f / rate);
    nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_BOTTOM); nvgFillColor(vg, text3()); nvgText(vg, 4, h - 3, b, nullptr);
    std::snprintf(b, sizeof b, "x%.2f%s", scale_, fx->Get(Oscilloscope::kFreeze) >= .5f ? "  FROZEN" : "");
    nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_TOP); nvgFillColor(vg, text3()); nvgText(vg, w - 4, 3, b, nullptr);
}

} // namespace daw
