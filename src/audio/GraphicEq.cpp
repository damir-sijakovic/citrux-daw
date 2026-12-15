// Graphic EQ (split out of Effects.cpp; registered there in EffectTypes).
#include "audio/Effects.h"
#include "audio/FxUtil.h"
#include "NoteNames.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace daw {

using namespace fx;

namespace {

/* ------------------------------------------------------------ graphic eq */

// 10-band graphic EQ: one peaking filter (RBJ, about an octave wide) per ISO octave band, +-12 dB.
// The bands are set in the view (fxgeq); Output is a normal row.
class GraphicEq : public Effect {
public:
    static constexpr int kBands = 10;
    static constexpr int kOutput = kBands;

    const char* TypeId() const override { return "geq"; }
    const char* Name() const override { return "Graphic EQ"; }
    const char* ViewTag() const override { return "fxgeq"; }
    const std::vector<ParamInfo>& Params() const override
    {
        using K = ParamInfo::Kind;
        static const std::vector<ParamInfo> ps = {
            {"31", K::Linear, -12, 12, 0, "dB", {}, -1, true},   {"63", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"125", K::Linear, -12, 12, 0, "dB", {}, -1, true},  {"250", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"500", K::Linear, -12, 12, 0, "dB", {}, -1, true},  {"1k", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"2k", K::Linear, -12, 12, 0, "dB", {}, -1, true},   {"4k", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"8k", K::Linear, -12, 12, 0, "dB", {}, -1, true},   {"16k", K::Linear, -12, 12, 0, "dB", {}, -1, true},
            {"Output", K::Linear, -12, 12, 0, "dB"},
        };
        return ps;
    }
    static float BandHz(int b)
    {
        static const float f[kBands] = {31.25f, 62.5f, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
        return f[b];
    }
    void Prepare(int rate) override
    {
        rate_ = rate;
        for (auto& bq : bq_) bq = Bq{};
        for (float& g : shown_) g = 1e9f; // force coefficients on the first block
    }
    void Process(float* lr, int frames, const FxContext&) override
    {
        for (int b = 0; b < kBands; ++b) {
            const float g = Get(b);
            if (g == shown_[b]) continue;
            shown_[b] = g;
            // RBJ cookbook peaking EQ, Q 1.41 (about one octave)
            const float A = std::pow(10.f, g / 40), w0 = 2 * kPi * std::min(BandHz(b), rate_ * .45f) / rate_;
            const float alpha = std::sin(w0) / (2 * 1.41f), cw = std::cos(w0), a0 = 1 + alpha / A;
            Bq& q = bq_[b];
            q.b0 = (1 + alpha * A) / a0;
            q.b1 = -2 * cw / a0;
            q.b2 = (1 - alpha * A) / a0;
            q.a1 = -2 * cw / a0;
            q.a2 = (1 - alpha / A) / a0;
            const bool active = std::fabs(g) > .01f;
            if (active && !q.active) q.z1[0] = q.z1[1] = q.z2[0] = q.z2[1] = 0; // no stale state when it comes back
            q.active = active;
        }
        const float out = dbToGain(Get(kOutput));
        for (int i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) {
                float x = lr[2 * i + c];
                for (Bq& q : bq_) {
                    if (!q.active) continue;
                    const float y = q.b0 * x + q.z1[c];
                    q.z1[c] = q.b1 * x - q.a1 * y + q.z2[c];
                    q.z2[c] = q.b2 * x - q.a2 * y;
                    x = y;
                }
                lr[2 * i + c] = x * out;
            }
    }

private:
    struct Bq {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1[2] = {}, z2[2] = {};
        bool active = false;
    };
    int rate_ = 48000;
    Bq bq_[kBands];
    float shown_[kBands] = {};
};


} // namespace

std::unique_ptr<Effect> MakeGraphicEq() { return std::make_unique<GraphicEq>(); }

} // namespace daw
