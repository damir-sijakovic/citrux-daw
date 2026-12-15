#pragma once
#include "ui/FxView.h"
#include <cstdint>

namespace daw {

class RecorderFx;

// Recorder view (nanovg): REC / STOP / CLEAR, the drag handle (drag it onto the piano roll: the
// recording as notes in the pattern), and the recording drawn as a small piano roll.
class RecorderView : public FxView {
public:
    explicit RecorderView(const Rml::String& tag) : FxView(tag) {}
    void SetTarget(int chain, int index) override;

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    RecorderFx* target() const;
    int buttonAt(float x, float y) const; // 0 rec, 1 stop, 2 clear, 3 the drag handle; -1 none

    int chain_ = -1, index_ = -1;
    RecorderFx* fx_ = nullptr;
    float w_ = 0;
    double time_ = 0;
    uint64_t sig_ = 0;
};

} // namespace daw
