// Mono (registered in Effects.cpp's EffectTypes): the chain from here on in mono, both sides
// (L + R) / 2. No settings.
#include "audio/Effects.h"
#include <memory>

namespace daw {

namespace {

class MonoFx : public Effect {
public:
    const char* TypeId() const override { return "mono"; }
    const char* Name() const override { return "Mono"; }
    const std::vector<ParamInfo>& Params() const override { static const std::vector<ParamInfo> none; return none; }
    void Prepare(int) override {}
    void Process(float* lr, int frames, const FxContext&) override
    {
        for (int i = 0; i < frames; ++i) {
            const float m = (lr[2 * i] + lr[2 * i + 1]) * .5f;
            lr[2 * i] = lr[2 * i + 1] = m;
        }
    }
};

} // namespace

std::unique_ptr<Effect> MakeMonoFx() { return std::make_unique<MonoFx>(); }

} // namespace daw
