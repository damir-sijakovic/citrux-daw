#pragma once
#include "audio/Engine.h"
#include <RmlUi/Core/EventListener.h>
#include <string>

namespace Rml { class Element; class ElementDocument; }

namespace daw {

// Channel rack window: 16 rows (select, instrument, program step, mute/solo)
// and an instrument drop-down for the selected channel.
class RackPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(double dt);
    void ProcessEvent(Rml::Event& event) override;

    static void StepProgram(int ch, int delta); // next/previous preset in the SoundFont
    static void ResetGM();

private:
    struct Row {
        Rml::Element *el = nullptr, *led = nullptr, *name = nullptr, *bp = nullptr, *mute = nullptr, *solo = nullptr, *vol = nullptr;
        std::string name_, bp_, vol_;
        unsigned notes = 0;
        double flash = 0;
    };
    void fillPresetSelect();

    Rml::ElementDocument* doc_ = nullptr;
    Row rows_[kChannels];
    int lastSfRev_ = -1;
    std::string selValue_;
    bool syncing_ = false;
};

} // namespace daw
