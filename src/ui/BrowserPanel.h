#pragma once
#include <RmlUi/Core/EventListener.h>
#include <set>
#include <string>
#include <vector>

namespace Rml { class Element; class ElementDocument; }

namespace daw {

// Left sidebar.
//   Presets tab:    presets of the main SoundFont grouped by bank; click = assign to the selected channel.
//   SoundFonts tab: .sf2 files under resources/soundfonts; click = make it the main SoundFont.
class BrowserPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;
    void RescanFiles();

private:
    void render();
    void updateInfo();

    Rml::ElementDocument* doc_ = nullptr;
    Rml::Element* tree_ = nullptr;
    std::string tab_ = "presets";
    std::string query_;
    std::set<int> openBanks_;
    std::vector<std::string> files_;
    int selectedRow_ = -1;

    int lastSfRev_ = -1, lastChannel_ = -1, lastPreset_ = -1;
};

} // namespace daw
