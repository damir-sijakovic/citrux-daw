#pragma once
#include "audio/Engine.h"
#include <RmlUi/Core/EventListener.h>
#include <string>

namespace Rml { class Element; class ElementDocument; }

namespace daw {

// Channel rack window: one row per channel in use (select, instrument, step, mute/solo, remove)
// and the "Add instrument" drop-down. Instrument settings live in the Instrument window.
class RackPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(double dt);
    void ProcessEvent(Rml::Event& event) override;

    static void StepProgram(int ch, int delta); // next/previous preset (sampler: next/previous WAV in the folder)
    static void StepSample(int ch, int delta);

private:
    struct Row {
        Rml::Element *el = nullptr, *led = nullptr, *name = nullptr, *bp = nullptr, *mute = nullptr, *solo = nullptr, *vol = nullptr,
                     *del = nullptr;
        std::string name_, bp_, vol_;
        unsigned notes = 0;
        double flash = 0;
        bool shown = true;
    };

    Rml::ElementDocument* doc_ = nullptr;
    Row rows_[kChannels];
    bool resetAdd_ = false; // show the "Add instrument..." label again
    int confirmDel_ = -1; // channel whose remove button was clicked once
    double confirmTime_ = 0;
};

} // namespace daw
