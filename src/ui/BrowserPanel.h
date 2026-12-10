#pragma once
#include <RmlUi/Core/EventListener.h>
#include <set>
#include <string>
#include <vector>

namespace Rml { class Element; class ElementDocument; }

namespace daw {

// Left sidebar.
//   Presets tab:    resources/presets (instrument, effect, midi); drag a file onto the Instrument
//                   window, the Effects window or the piano roll.
//   Samples tab:    .wav files under resources/samples, grouped by folder; click = load into the selected channel.
class BrowserPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;
    void RescanFiles();
    void SetTab(const std::string& tab); // presets | samples

private:
    void render();
    void updateInfo();
    void scanPresets();
    void drop(Rml::Element* target);
    void endDrag();
    void pick(const std::string& path); // select a sample (its length / format read for the info)
    void togglePreview();

    Rml::ElementDocument* doc_ = nullptr;
    Rml::Element* tree_ = nullptr;
    std::string tab_ = "presets";
    std::string query_;
    struct SampleFile { std::string path, dir, name; };
    std::vector<SampleFile> samples_;   // sorted by folder, then name
    std::set<std::string> openDirs_;
    struct PresetFile { std::string path, rel, name; bool dir; int depth; };
    std::vector<PresetFile> presets_;    // resources/presets, in tree order
    std::set<std::string> openPresetDirs_;
    std::string dragPath_, dragKind_;    // the preset being dragged (from the mouse press)
    float dragX_ = 0, dragY_ = 0;
    bool dragging_ = false;
    int lastPresetRev_ = 0;
    int selectedRow_ = -1;
    std::string lastSamplePress_; // double-click detection on sample rows
    std::string pendingPick_;     // a sample row pressed: selected on release unless it was dragged
    std::string picked_;          // the selected sample (shown below, the play button plays it; loading: drag it)
    int pickedFrames_ = 0, pickedRate_ = 0, pickedChannels_ = 0;
    bool shownPreview_ = false;
    int shownPlayTab_ = -1; // the play button shown (Samples tab) or not
    double lastPressTime_ = 0;

    int lastSfRev_ = -1, lastChannel_ = -1;
    std::string lastInstrument_;
};

} // namespace daw
