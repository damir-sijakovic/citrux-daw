#pragma once
#include <RmlUi/Core/EventListener.h>
#include <string>

namespace Rml { class ElementDocument; }

namespace daw {

// The Automation window's bar: the lane shown (all lanes of the song), on / off, delete, and
// "Add lane" with everything automatable on the selected channel (or the master / a bus).
class AutomationPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;

private:
    Rml::ElementDocument* doc_ = nullptr;
    std::string laneSig_, addSig_;
    bool syncing_ = false;
};

} // namespace daw
