#pragma once
#include <RmlUi/Core/EventListener.h>
#include <string>

namespace Rml { class Element; class ElementDocument; }

namespace daw {

// Instrument window, always for the selected channel: its type (SoundFont or Sample) and the
// settings of that type: the preset, or the sample file, its waveform and the sampler options.
class InstrumentPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;

private:
    void fillPresets();
    void stepParam(const std::string& name, int dir, bool fine);

    Rml::ElementDocument* doc_ = nullptr;
    int lastSfRev_ = -1;
    std::string sig_, presetValue_;
    bool syncing_ = false;
};

} // namespace daw
