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
//   Samples tab:    .wav files under resources/samples, grouped by folder; click = load into the selected channel.
class BrowserPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;
    void RescanFiles();
    void SetTab(const std::string& tab); // presets | files | samples

private:
    void render();
    void updateInfo();

    Rml::ElementDocument* doc_ = nullptr;
    Rml::Element* tree_ = nullptr;
    std::string tab_ = "presets";
    std::string query_;
    std::set<int> openBanks_;
    std::vector<std::string> files_;
    struct SampleFile { std::string path, dir, name; };
    std::vector<SampleFile> samples_;   // sorted by folder, then name
    std::set<std::string> openDirs_;
    int selectedRow_ = -1;

    int lastSfRev_ = -1, lastChannel_ = -1;
    std::string lastInstrument_;
};

} // namespace daw
