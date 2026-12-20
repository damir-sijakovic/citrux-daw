#pragma once
#include "ui/NvgView.h"
#include <string>

namespace daw {

// The FM (Dexed) voice editor's pictures, for the selected channel's DX7 voice (mode attribute):
//   algo:  the algorithm (operators as boxes, modulators above what they modulate, the carriers on
//          the output line; off operators dimmed); click an operator to edit it
//   env:   the selected operator's envelope (4 rates, 4 levels), sustain at level 3
//   pitch: the pitch envelope (level 50 = the note)
class DexedView : public NvgView {
public:
    explicit DexedView(const Rml::String& tag) : NvgView(tag) {}

    static int op;          // the operator the Op tab edits (0 = OP1 .. 5 = OP6)
    static int clickedOp;   // an operator clicked in the algorithm (-1: none); the panel takes it

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    std::string mode() const;
    void drawAlgo(NVGcontext* vg, float w, float h);
    void drawEnv(NVGcontext* vg, float w, float h, const uint8_t* rates, const uint8_t* levels, bool pitch);
    std::string sig_;
    float boxX_[6] = {}, boxY_[6] = {}, boxW_ = 0, boxH_ = 0; // the operator boxes last drawn (for clicks)
};

// DX7 algorithm n (0..31): who modulates whom. mod[t] = bit mask of the operators (bit k = OP k+1)
// that modulate operator t; carrier bit k = OP k+1 goes to the output; feedback: from fbFrom into fbTo.
struct Dx7Algo {
    int mod[6] = {};
    int carriers = 0;
    int fbFrom = -1, fbTo = -1;
};
Dx7Algo Dx7Algorithm(int n);

} // namespace daw
