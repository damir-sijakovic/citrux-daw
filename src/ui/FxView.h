#pragma once
#include "ui/NvgView.h"

namespace daw {

// Base of the custom views that effects show in the Effects window (Effect::ViewTag()).
class FxView : public NvgView {
public:
    using NvgView::NvgView;
    virtual void SetTarget(int chain, int index) = 0; // chain: channel or kMasterFx
};

} // namespace daw
