#pragma once
#include "audio/Engine.h"
#include <RmlUi/Core/EventListener.h>
#include <chrono>
#include <string>
#include <vector>

namespace Rml { class Element; class ElementDocument; }

namespace daw {

// Effects window, always for the selected rack channel:
//   left   - available effects (click = add after the selected one)
//   middle - the channel's chain, top to bottom = processing order (select, move up/down, bypass, remove)
//   right  - parameters of the selected effect
class EffectsPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;

private:
    void renderAvailable();
    void renderChain();
    void renderOptions();
    void refreshValues(bool sliders); // value texts (and slider positions) of the selected effect
    void setParam(int i, float v, bool moveSlider);
    Effect* selected() const;
    int& sel(); // selected index in the current channel's chain

    Rml::ElementDocument* doc_ = nullptr;
    int sel_[kFxChains]; // channels, master, send buses
    std::string sig_, status_;
    std::vector<std::string> shownVals_; // value text cache per parameter
    std::vector<int> shownDis_;
    int shownPreset_ = -2; // the preset the menu shows (-1 = none)
    bool syncing_ = false;
    bool rerender_ = false; // renderOptions on the next Update
    int modType_ = 0; // a modulator's Type list: 0 instrument, 1 Midi FX, 2 effects
    int userParam_ = -1;                                   // the slider the user moved last, and when
    std::chrono::steady_clock::time_point userTime_{};
};

} // namespace daw
