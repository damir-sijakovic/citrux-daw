#pragma once
#include <RmlUi/Core/EventListener.h>
#include <string>
#include <vector>

namespace Rml { class ElementDocument; }

namespace daw {

// Settings window (DS-DAW 2 menu > Settings...): audio output and buffer (Apply restarts the
// audio), MIDI routing, interface scale, ask before exit, the tempo of new songs, metronome volume.
// The values live in the engine / AppState and are saved with the session.
class SettingsPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;

private:
    void fillDevices();
    void refresh(bool all);

    Rml::ElementDocument* doc_ = nullptr;
    std::vector<std::string> devices_;
    std::string sig_;
    bool syncing_ = false, wasShown_ = false;
};

} // namespace daw
